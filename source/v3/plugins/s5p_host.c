#include "s5p_host.h"
#include "colour.h"

#ifdef S5U_STAGE2
__attribute__((visibility("hidden"))) int s5u_register_bank(colour_init_t *, uint8_t);
// Private host/core coordination. The public SDK table keeps its layout.
__attribute__((visibility("hidden"))) int s5u_stage_look(const s5p_cinelook_t *cfg);
__attribute__((visibility("hidden"))) void s5u_finish_looks(int success);
#endif

#ifdef S5U_CAMERA
#define S5P_CODE  __attribute__((section("__S5U,__text,regular,pure_instructions")))
#define S5P_CONST __attribute__((section("__S5U,__const")))
#else
#define S5P_CODE
#define S5P_CONST
#endif

static S5P_CODE void s5p_zero(void *dst, uint32_t len) {
    uint8_t *p = (uint8_t *)dst;
    for (uint32_t i = 0u; i < len; ++i) p[i] = 0u;
}

static S5P_CODE void s5p_copy(void *dst, const void *src, uint32_t len) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0u; i < len; ++i) d[i] = s[i];
}

static S5P_CODE uint32_t s5p_strlen(const char *s) {
    uint32_t n = 0u;
    while (s[n] != '\0') n++;
    return n;
}

static S5P_CODE int s5p_memcmp(const void *a, const void *b, uint32_t len) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (uint32_t i = 0u; i < len; ++i) {
        if (pa[i] != pb[i]) return (int)pa[i] - (int)pb[i];
    }
    return 0;
}

S5P_CONST const char *const s5p_catalog_filenames[S5P_CATALOG_COUNT] = {
    "GYROFLOW.S5P",
    "FALSECLR.S5P",
    "FRAMLINE.S5P",
    "WFM.S5P",
    "LUTBANK.S5P",
    "SHUTTER.S5P",
    "RACKFOC.S5P",
    "ARIA.S5P",
    "SYNCHRO.S5P",
    "MARKERS.S5P",
    "CUSTOM1.S5P",
    "CUSTOM2.S5P",
    "CUSTOM3.S5P",
    "AREA14.S5P"
};

static S5P_CODE uint32_t align4(uint32_t v) {
    return (v + 3u) & ~3u;
}

static S5P_CODE uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static S5P_CODE uint32_t read_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static S5P_CODE void write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

S5P_CODE uint32_t s5p_crc32(const uint8_t *data, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (uint32_t b = 0; b < 8u; ++b) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

S5P_CODE void s5p_host_init(s5p_host_t *host,
                   uint8_t *arena,
                   uint32_t arena_size,
                   uint32_t arena_vaddr_base,
                   const s5p_host_api_t *api) {
    s5p_zero(host, (uint32_t)sizeof(*host));
    host->arena = arena;
    host->arena_size = arena_size;
    host->arena_vaddr_base = arena_vaddr_base;
    if (api != NULL) {
        s5p_copy(&host->api, api, (uint32_t)sizeof(host->api));
    }
    host->api.abi_ver = S5P_ABI_VER;
}

S5P_CODE int s5p_host_load_image(s5p_host_t *host,
                        const uint8_t *file_buf,
                        uint32_t file_len,
                        const s5p_platform_t *plat) {
    if (host == NULL || file_buf == NULL || file_len < sizeof(s5p_header_t)) {
        if (host != NULL) {
            host->rejected_count++;
            host->last_error = S5P_ERR_BAD_HDR;
        }
        return S5P_ERR_BAD_HDR;
    }
    if (host->plugin_count >= S5P_MAX_PLUGINS) {
        host->rejected_count++;
        host->last_error = S5P_ERR_MAX_PLUGINS;
        return S5P_ERR_MAX_PLUGINS;
    }

    s5p_header_t hdr;
    s5p_copy(&hdr, file_buf, (uint32_t)sizeof(hdr));

    if (hdr.magic != S5P_MAGIC) {
        host->rejected_count++;
        host->last_error = S5P_ERR_BAD_HDR;
        return S5P_ERR_BAD_HDR;
    }
    if (hdr.abi_ver != S5P_ABI_VER) {
        host->rejected_count++;
        host->last_error = S5P_ERR_BAD_ABI;
        return S5P_ERR_BAD_ABI;
    }
    if (hdr.payload_size == 0u ||
        hdr.payload_size > S5P_MAX_PLUGIN_SIZE ||
        (hdr.payload_size & 3u) != 0u ||
        hdr.entry_off >= hdr.payload_size ||
        (hdr.entry_off & 1u) != 0u ||
        hdr.reloc_count > (S5P_MAX_PLUGIN_SIZE / 4u)) {
        host->rejected_count++;
        host->last_error = S5P_ERR_BAD_SIZE;
        return S5P_ERR_BAD_SIZE;
    }

    uint32_t reloc_bytes = hdr.reloc_count * 2u;
    uint32_t body_bytes = reloc_bytes + hdr.payload_size;
    if (body_bytes < hdr.payload_size ||
        file_len != (uint32_t)sizeof(s5p_header_t) + body_bytes) {
        host->rejected_count++;
        host->last_error = S5P_ERR_BAD_SIZE;
        return S5P_ERR_BAD_SIZE;
    }

    /* Verify IEEE CRC-32 over [relocs || payload]. */
    const uint8_t *body_ptr = file_buf + sizeof(s5p_header_t);
    if (s5p_crc32(body_ptr, body_bytes) != hdr.crc32) {
        host->rejected_count++;
        host->last_error = S5P_ERR_BAD_CRC;
        return S5P_ERR_BAD_CRC;
    }

#ifdef S5U_STAGE2
    /* Private engine excludes legacy direct-hook BAYER16 and the old LOOK family. */
    if ((hdr.flags & (S5P_CAP_CINELOOK | 0x0c00u)) ||
        (!hdr.flags && (hdr.name[0]|32)=='b' && (hdr.name[1]|32)=='a' &&
         (hdr.name[2]|32)=='y' && (hdr.name[3]|32)=='e' && (hdr.name[4]|32)=='r' &&
         hdr.name[5]=='1' && hdr.name[6]=='6') ||
        ((hdr.flags & (S5P_CAP_ARIA2 | S5P_CAP_BAYER16)) &&
          hdr.flags!=S5P_CAP_ARIA2 && hdr.flags!=S5P_CAP_BAYER16)) {
        host->rejected_count++;
        host->last_error=S5P_ERR_CONFLICT;
        return S5P_ERR_CONFLICT;
    }
#endif
    /* Enforce exclusive hardware resource locks before mutating arena. */
    uint16_t excl_req = (uint16_t)(hdr.flags & S5P_CAP_EXCLUSIVE_MASK);
    if ((host->claimed_caps & excl_req) != 0u) {
        host->rejected_count++;
        host->last_error = S5P_ERR_CONFLICT;
        return S5P_ERR_CONFLICT;
    }

    /* Reject duplicate plugin IDs (guards duplicate LIST.TXT entries or copies). */
    for (uint8_t i = 0u; i < host->plugin_count; ++i) {
        int eq = 1;
        for (uint32_t j = 0u; j < S5P_NAME_MAX - 1u; ++j) {
            char a = host->plugins[i].name[j];
            char b = hdr.name[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) { eq = 0; break; }
            if (a == '\0') break;
        }
        if (eq) {
            host->rejected_count++;
            host->last_error = S5P_ERR_CONFLICT;
            return S5P_ERR_CONFLICT;
        }
    }

    /* Validate all relocation offsets before writing into arena. */
    const uint8_t *reloc_ptr = body_ptr;
    const uint8_t *payload_src = body_ptr + reloc_bytes;
    for (uint32_t i = 0; i < hdr.reloc_count; ++i) {
        uint32_t byte_off = (uint32_t)read_le16(reloc_ptr + i * 2u) * 4u;
        if (byte_off + 4u > hdr.payload_size) {
            host->rejected_count++;
            host->last_error = S5P_ERR_RELOC_OOB;
            return S5P_ERR_RELOC_OOB;
        }
    }

    uint32_t aligned_bss = align4(hdr.bss_size);
    if (aligned_bss < hdr.bss_size) {
        host->rejected_count++;
        host->last_error = S5P_ERR_OOM;
        return S5P_ERR_OOM;
    }
    uint32_t total_bytes = hdr.payload_size + aligned_bss;
    if (total_bytes < hdr.payload_size ||
        host->arena_cursor > host->arena_size ||
        total_bytes > host->arena_size - host->arena_cursor) {
        host->rejected_count++;
        host->last_error = S5P_ERR_OOM;
        return S5P_ERR_OOM;
    }

    uint32_t load_off = host->arena_cursor;
    uint8_t *dst = host->arena + load_off;
    uint32_t load_vaddr = host->arena_vaddr_base + load_off;

    s5p_copy(dst, payload_src, hdr.payload_size);
    if (aligned_bss > 0u) {
        s5p_zero(dst + hdr.payload_size, aligned_bss);
    }

    /* Apply 32-bit base-address relocations. */
    for (uint32_t i = 0; i < hdr.reloc_count; ++i) {
        uint32_t byte_off = (uint32_t)read_le16(reloc_ptr + i * 2u) * 4u;
        uint32_t orig = read_le32(dst + byte_off);
        write_le32(dst + byte_off, orig + load_vaddr);
    }

    if (plat != NULL && plat->cache_sync != NULL) {
        plat->cache_sync(dst, total_bytes, plat->ctx);
    }

    colour_init_t init;
    s5p_zero(&init, (uint32_t)sizeof(init));

#ifdef S5U_STAGE2
    int stage = hdr.flags == S5P_CAP_ARIA2;
    host->api.set_cinelook = stage ? s5u_stage_look : NULL;
#endif
    /* Only BAYER16 negotiates the new relative-table capability. */
#ifdef S5U_STAGE2
    uint8_t original_minor = host->api.api_minor;
    if (hdr.flags == S5P_CAP_BAYER16 && original_minor == COLOUR_MINOR)
        host->api.api_minor = COLOUR_MINOR + 4u;
#endif
    int init_rc = S5P_OK;
    if (plat != NULL && plat->invoke_init != NULL) {
        init_rc = plat->invoke_init(&hdr, dst, &host->api, &init.hooks, plat->ctx);
    } else {
#ifdef S5U_CAMERA
        s5p_init_fn fn = (s5p_init_fn)(uintptr_t)(load_vaddr + hdr.entry_off + 1u);
        init_rc = fn(&host->api, &init.hooks);
#else
        init_rc = S5P_OK;
#endif
    }

#ifdef S5U_STAGE2
    host->api.api_minor = original_minor;
    host->api.set_cinelook = NULL;
    if (init_rc==S5P_OK && hdr.flags==S5P_CAP_BAYER16) {
#ifdef S5U_CAMERA
        uintptr_t b=(uintptr_t)init.bank, v=(uintptr_t)init.valid & ~1u;
        if (!((uintptr_t)init.valid & 1u) || b<load_vaddr || (b&3u) || sizeof(style_bank_t)>total_bytes ||
            b-load_vaddr>total_bytes-sizeof(style_bank_t) ||
            v<load_vaddr || v-load_vaddr>=hdr.payload_size) init_rc=S5P_ERR_INIT_FAIL;
#endif
        if (!init_rc) init_rc=s5u_register_bank(&init,host->api.slot_drive);
    }
    if (stage) {
        s5u_finish_looks(init_rc == S5P_OK);
    }
#endif
    if (init_rc != S5P_OK) {
        /* Roll back arena bytes on failed plugin init. */
        s5p_zero(dst, total_bytes);
        host->rejected_count++;
        host->last_error = S5P_ERR_INIT_FAIL;
        return S5P_ERR_INIT_FAIL;
    }

    s5p_loaded_plugin_t *slot = &host->plugins[host->plugin_count++];
    s5p_zero(slot, (uint32_t)sizeof(*slot));
    s5p_copy(slot->name, hdr.name, S5P_NAME_MAX - 1u);
    slot->name[S5P_NAME_MAX - 1u] = '\0';
    slot->flags = hdr.flags;
    slot->load_offset = load_off;
    slot->total_bytes = total_bytes;
    slot->hooks = init.hooks;

    host->arena_cursor = load_off + total_bytes;
    host->claimed_caps |= hdr.flags;
    // Preserve initialization failures across later successful entries.
    if (!host->rejected_count) host->last_error = S5P_OK;
    return S5P_OK;
}

static S5P_CODE void build_plugin_path(char out[S5P_PATH_MAX], char drive, const char *filename) {
    /* Format: "<drive>:\S5PLUG\<filename>" */
    uint32_t pos = 0u;
    out[pos++] = drive;
    out[pos++] = ':';
    out[pos++] = '\\';
    out[pos++] = 'S';
    out[pos++] = '5';
    out[pos++] = 'P';
    out[pos++] = 'L';
    out[pos++] = 'U';
    out[pos++] = 'G';
    out[pos++] = '\\';
    for (uint32_t i = 0u; filename[i] != '\0' && pos + 1u < S5P_PATH_MAX; ++i) {
        out[pos++] = filename[i];
    }
    out[pos] = '\0';
}

static S5P_CODE int is_valid_list_char(char c) {
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '_' || c == '-' || c == '.';
}

static S5P_CODE int load_one_plugin(s5p_host_t *host,
                           char drive,
                           const char *filename,
                           uint8_t *scratch_buf,
                           uint32_t scratch_cap,
                           const s5p_platform_t *plat) {
    char path[S5P_PATH_MAX];
    build_plugin_path(path, drive, filename);
    uint32_t file_len = 0u;
    int rc = plat->read_file(path, scratch_buf, scratch_cap, &file_len, plat->ctx);
    if (rc == S5P_ERR_NO_FILE) {
        return 0; /* File absent => plugin disabled */
    }
    if (rc != S5P_OK) {
        host->rejected_count++;
        host->last_error = rc;
        return 0;
    }
    return (s5p_host_load_image(host, scratch_buf, file_len, plat) == S5P_OK) ? 1 : 0;
}

static S5P_CODE int probe_drive(s5p_host_t *host,
                       char drive,
                       uint8_t *scratch_buf,
                       uint32_t scratch_cap,
                       const s5p_platform_t *plat,
                       int *had_manifest) {
    int loaded_here = 0;
    if (had_manifest != NULL) {
        *had_manifest = 0;
    }
    host->api.slot_drive = (uint8_t)drive;

    /* Optional user-defined plugin manifest: <drive>:\S5PLUG\LIST.TXT.
     * Supports any filename (e.g. MYTOOL.S5P), blank lines, and #/; comments.
     * Uses the top 512 B of scratch_buf (zero extra boot stack). */
    if (scratch_cap > 512u + (uint32_t)sizeof(s5p_header_t)) {
        char list_path[S5P_PATH_MAX];
        build_plugin_path(list_path, drive, "LIST.TXT");
        uint32_t list_cap = 512u;
        uint32_t plugin_cap = scratch_cap - list_cap;
        uint8_t *list_buf = scratch_buf + plugin_cap;
        uint32_t list_len = 0u;
        if (plat->read_file(list_path, list_buf, list_cap, &list_len, plat->ctx) == S5P_OK) {
            if (had_manifest != NULL) {
                *had_manifest = 1;
            }
            if (list_len > list_cap) {
                list_len = list_cap;
            }
            uint32_t pos = 0u;
            if (list_len >= 3u && list_buf[0] == 0xEFu &&
                list_buf[1] == 0xBBu && list_buf[2] == 0xBFu) {
                pos = 3u;
            }
            while (pos < list_len && host->plugin_count < S5P_MAX_PLUGINS) {
                uint32_t line_start = pos;
                while (pos < list_len && list_buf[pos] != (uint8_t)'\n') {
                    pos++;
                }
                uint32_t line_end = pos;
                if (pos < list_len && list_buf[pos] == (uint8_t)'\n') {
                    pos++;
                }
                uint32_t p = line_start;
                while (p < line_end && (list_buf[p] == (uint8_t)' ' ||
                                        list_buf[p] == (uint8_t)'\t' ||
                                        list_buf[p] == (uint8_t)'\r')) {
                    p++;
                }
                if (p >= line_end || list_buf[p] == (uint8_t)'#' || list_buf[p] == (uint8_t)';') {
                    continue;
                }
                char name[32];
                uint32_t nlen = 0u;
                int bad = 0;
                while (p < line_end) {
                    char c = (char)list_buf[p++];
                    if (c == ' ' || c == '\t' || c == '\r' || c == '#' || c == ';') {
                        break;
                    }
                    if (!is_valid_list_char(c) || nlen + 1u >= (uint32_t)sizeof(name)) {
                        bad = 1;
                        break;
                    }
                    if (c == '.' && nlen > 0u && name[nlen - 1u] == '.') {
                        bad = 1;
                        break;
                    }
                    name[nlen++] = c;
                }
                if (bad || nlen == 0u || name[0] == '.') {
                    continue;
                }
                name[nlen] = '\0';
                loaded_here += load_one_plugin(host, drive, name, scratch_buf, plugin_cap, plat);
            }
            return loaded_here;
        }
    }

    /* Default zero-config fallback: probe built-in catalog filenames. */
    for (uint32_t i = 0u; i < S5P_CATALOG_COUNT; ++i) {
        if (host->plugin_count >= S5P_MAX_PLUGINS) {
            break;
        }
        loaded_here += load_one_plugin(
            host, drive, s5p_catalog_filenames[i], scratch_buf, scratch_cap, plat);
    }
    return loaded_here;
}

S5P_CODE int s5p_host_probe_sd(s5p_host_t *host,
                      uint8_t *scratch_buf,
                      uint32_t scratch_cap,
                      const s5p_platform_t *plat) {
    if (host == NULL || scratch_buf == NULL || scratch_cap < sizeof(s5p_header_t) ||
        plat == NULL || plat->read_file == NULL) {
        return S5P_ERR_BAD_HDR;
    }

    /* Probe Slot 2 (B:\S5PLUG\) first; fall back to Slot 1 (A:\S5PLUG\) unless
     * Slot 2 provided an explicit LIST.TXT manifest. */
    int had_b_manifest = 0;
    int n = probe_drive(host, 'B', scratch_buf, scratch_cap, plat, &had_b_manifest);
    if (n > 0) {
        host->active_drive = (uint8_t)'B';
        return n;
    }
    if (had_b_manifest) {
        host->active_drive = 0u;
        host->api.slot_drive = 0u;
        return 0;
    }

    n = probe_drive(host, 'A', scratch_buf, scratch_cap, plat, NULL);
    if (n > 0) {
        host->active_drive = (uint8_t)'A';
        return n;
    }

    host->active_drive = 0u;
    host->api.slot_drive = 0u;
    return 0;
}

S5P_CODE void s5p_dispatch_standby_tick(const s5p_host_t *host, const s5p_clip_info_t *info) {
    for (uint8_t i = 0u; i < host->plugin_count; ++i) {
        if (host->plugins[i].hooks.on_standby_tick != NULL) {
            host->plugins[i].hooks.on_standby_tick(info);
        }
    }
}

S5P_CODE void s5p_dispatch_rec_start(const s5p_host_t *host, const s5p_clip_info_t *info) {
    for (uint8_t i = 0u; i < host->plugin_count; ++i) {
        if (host->plugins[i].hooks.on_rec_start != NULL) {
            host->plugins[i].hooks.on_rec_start(info);
        }
    }
}

S5P_CODE void s5p_dispatch_rec_frame(const s5p_host_t *host, uint32_t frame_idx) {
    for (uint8_t i = 0u; i < host->plugin_count; ++i) {
        if (host->plugins[i].hooks.on_rec_frame != NULL) {
            host->plugins[i].hooks.on_rec_frame(frame_idx);
        }
    }
}

S5P_CODE void s5p_dispatch_rec_stop(const s5p_host_t *host, const s5p_clip_info_t *info) {
    for (uint8_t i = 0u; i < host->plugin_count; ++i) {
        if (host->plugins[i].hooks.on_rec_stop != NULL) {
            host->plugins[i].hooks.on_rec_stop(info);
        }
    }
}

S5P_CODE void s5p_dispatch_osd_paint(const s5p_host_t *host, const s5p_osd_t *osd, const s5p_clip_info_t *info) {
    /* Host-enforced menu-isolation gate: never let plugins paint over menus or playback. */
    if (host == NULL || osd == NULL || osd->fb == NULL || !osd->live_view_clean) return;
    for (uint8_t i = 0u; i < host->plugin_count; ++i) {
        if (host->plugins[i].hooks.on_osd_paint != NULL) {
            host->plugins[i].hooks.on_osd_paint(osd, info);
        }
    }
}

S5P_CODE void s5p_dispatch_chord(const s5p_host_t *host, uint32_t btn_mask, const s5p_clip_info_t *info) {
    for (uint8_t i = 0u; i < host->plugin_count; ++i) {
        if (host->plugins[i].hooks.on_chord != NULL) {
            host->plugins[i].hooks.on_chord(btn_mask, info);
        }
    }
}

static S5P_CODE int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

S5P_CODE int s5p_parse_cfg_int(const char *text, uint32_t text_len, const char *key, int32_t *out_val) {
    if (text == NULL || key == NULL || out_val == NULL || key[0] == '\0') {
        return -1;
    }
    uint32_t key_len = s5p_strlen(key);
    uint32_t pos = 0u;

    while (pos < text_len) {
        uint32_t line_start = pos;
        while (pos < text_len && text[pos] != '\n') {
            pos++;
        }
        uint32_t line_end = pos;
        if (pos < text_len && text[pos] == '\n') {
            pos++;
        }

        uint32_t p = line_start;
        while (p < line_end && is_space(text[p])) {
            p++;
        }
        if (p >= line_end || text[p] == '#' || text[p] == ';') {
            continue;
        }
        if (p + key_len >= line_end || s5p_memcmp(text + p, key, key_len) != 0) {
            continue;
        }
        p += key_len;
        while (p < line_end && is_space(text[p])) {
            p++;
        }
        if (p >= line_end || text[p] != '=') {
            continue;
        }
        p++;
        while (p < line_end && is_space(text[p])) {
            p++;
        }
        if (p >= line_end) {
            return -1;
        }

        int neg = 0;
        if (text[p] == '-') {
            neg = 1;
            p++;
        } else if (text[p] == '+') {
            p++;
        }
        if (p >= line_end || text[p] < '0' || text[p] > '9') {
            return -1;
        }

        uint32_t acc = 0u;
        while (p < line_end && text[p] >= '0' && text[p] <= '9') {
            uint32_t digit = (uint32_t)(text[p] - '0');
            if (acc > 214748364u || (acc == 214748364u && digit > (neg ? 8u : 7u))) {
                return -1; /* overflow */
            }
            acc = acc * 10u + digit;
            p++;
        }
        while (p < line_end && is_space(text[p])) {
            p++;
        }
        if (p < line_end && text[p] != '#' && text[p] != ';') {
            return -1;
        }

        if (neg) {
            *out_val = (acc == 2147483648u) ? (-2147483647 - 1) : -(int32_t)acc;
        } else {
            *out_val = (int32_t)acc;
        }
        return 0;
    }
    return -1;
}
