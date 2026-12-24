#include "paired.h"
#include <stddef.h>
#include "s5u_abi.h"
#include "../plugins/s5p_host.h"

/* 4 KiB mutable memory layout at 0x07F06000..0x07F06FFF.
 * Preserves bytes 0x00..0xCF of the shared Temporary Mailbox ABI untouched;
 * places v3 plugin-host telemetry strictly in 0xD0..0xFF. */
struct s5u_v3_deploy_hdr {
    uint32_t v3_magic;
    uint32_t v3_schema_id;
    uint32_t loaded_slot;
    uint32_t boot_count;
    uint32_t plugin_count;
    uint32_t active_drive;
    uint32_t arena_used;
    uint32_t rejected_count;
    int32_t  last_error;
    uint32_t reserved[3]; /* [0]=worker_tid, [1]=worker_ticks, [2]=sidecar_seq */
};

struct s5u_mailbox_region {
    uint8_t shared_temp_abi[0xD0];  /* 0x0000..0x00CF: preserved untouched */
    struct s5u_v3_deploy_hdr v3;    /* 0x00D0..0x00FF (48 B) */
};

struct s5u_cfg_scratch {
    char    path[64];
    uint8_t buf[448];
};

/* Compact runtime state for passive 500 Hz IMU FIFO reader, CFS sidecar writer,
 * per-clip Bank-0 DRAM buffer, and 50 Hz low-priority RTOS recording worker task. */
struct s5u_rt_state {
    uint32_t imu_last_idx;
    uint32_t sidecar_fd;
    uint32_t sidecar_len;
    uint32_t sidecar_cap;
    uint32_t sidecar_buf;
    uint32_t dram_handle;
    uint32_t rec_frame_idx;
    uint32_t worker_ticks;
    int32_t  worker_tid;
    volatile uint32_t worker_stop;
    uint16_t sidecar_seq;
    uint8_t  imu_primed;
    uint8_t  sidecar_open;
    uint8_t  rec_active;
    uint8_t  auto_match;
    uint8_t  falseclr_enabled;
    uint8_t  falseclr_lut_slot;
    uint8_t  synchro_enabled;
    uint8_t  osd_has_painters;
    uint8_t  osd_hook_installed;
    volatile uint8_t osd_in_hook;
    volatile uint8_t osd_force_refresh;
    uint8_t  va_cycle;        /* 0=Monitoring LUT, 1=False Color (SET4), 2=Raw Log (OFF) */
    uint8_t  va_last_ui_lcd;  /* 0xFF=uninit, else last FW29_UI_VA_LCD_ADDR (0/1) */
    uint8_t  relative_angle;
    uint32_t synchro_target_dhz; /* 0 = off, else 0.1 Hz (e.g. 603 = 60.3 Hz) */
    char     last_clip_path[64]; /* prevents clobbering prior clip .gcsv if new .MOV lags */
};

struct s5u_host_bundle {
    s5p_host_t          host;
    struct s5u_rt_state rt;
};

union s5u_host_region {
    struct s5u_host_bundle b;
#ifdef S5U_CAMERA
    uint8_t    raw[768u];           /* 0x0100..0x03FF (ARM32 host + rt ~ 524 B) */
#else
    uint8_t    raw[1536u];          /* 64-bit host test build (8B pointers) */
#endif
};

struct s5u_mutable_region {
    struct s5u_mailbox_region mailbox;       /* 0x0000..0x00FF (256 B) */
    union s5u_host_region     plugin_host;   /* 0x0100..0x03FF (768 B on ARM32) */
    struct s5u_cfg_scratch    cfg_scratch;   /* 0x0400..0x05FF (512 B off-stack .TXT/path buffer) */
    uint32_t                  stack_canary;  /* 0x0600..0x0603 (planted by stage.s) */
    uint8_t                   startup_stack[S5U_STACK_BYTES - 4u]; /* 0x0604..0x0FFF (2556 B) */
};

_Static_assert(sizeof(struct s5u_v3_deploy_hdr) == 48u, "v3 deploy header must be 48 B");
_Static_assert(sizeof(struct s5u_mailbox_region) == 256u, "mailbox must be 256 B");
_Static_assert(sizeof(struct s5u_cfg_scratch) == 512u, "cfg scratch must be 512 B");
_Static_assert(offsetof(struct s5u_mailbox_region, v3) == 0xD0u, "v3 header after shared ABI");
_Static_assert(offsetof(struct s5u_mutable_region, mailbox) == S5U_OFF_MAILBOX, "mailbox offset");
_Static_assert(offsetof(struct s5u_mutable_region, plugin_host) == S5U_OFF_PLUGIN_HOST, "host offset");
#ifdef S5U_CAMERA
/* Keep offline diagnostics aligned with the compiled ARM layout. */
_Static_assert(offsetof(struct s5u_mutable_region, plugin_host.b.host.plugins) == 0x174, "diagnostics plugins");
_Static_assert(sizeof(s5p_loaded_plugin_t) == 52, "diagnostics plugin stride");
_Static_assert(offsetof(struct s5u_mutable_region, plugin_host.b.rt) == 0x314, "diagnostics runtime");
_Static_assert(sizeof(struct s5u_host_bundle) <= 768u, "s5p_host_t + rt must fit in 768 B ARM32 host region");
_Static_assert(offsetof(struct s5u_mutable_region, cfg_scratch) == S5U_OFF_CFG_SCRATCH, "cfg scratch offset");
_Static_assert(offsetof(struct s5u_mutable_region, stack_canary) == S5U_OFF_STACK, "stack offset");
_Static_assert(sizeof(struct s5u_mutable_region) == S5U_MUTABLE_SIZE, "mutable region must be 4 KiB");
_Static_assert((S5U_OFF_STACK % 8u) == 0u, "startup stack must be 8-byte aligned");
#endif

/* Host-side testable core bootstrap (shared by camera entry and offline test suite). */
S5U_CODE uint32_t s5u_boot_plugin_host(
    struct s5u_mutable_region *mem,
    uint32_t loaded_slot,
    uint8_t *arena,
    uint32_t arena_size,
    uint32_t arena_vaddr_base,
    uint8_t *scratch_buf,
    uint32_t scratch_cap,
    const s5p_host_api_t *api,
    const s5p_platform_t *plat)
{
    mem->mailbox.v3.v3_magic = S5U_BIN_MAGIC;
    mem->mailbox.v3.v3_schema_id = S5U_SCHEMA_ID;
    mem->mailbox.v3.loaded_slot = loaded_slot;
    mem->mailbox.v3.boot_count = 1u;

    uint8_t *rtp = (uint8_t *)&mem->plugin_host.b.rt;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(mem->plugin_host.b.rt); ++i)
        rtp[i] = 0u;

    s5p_host_t *host = &mem->plugin_host.b.host;
    s5p_host_init(host, arena, arena_size, arena_vaddr_base, api);

    if (plat != NULL && plat->read_file != NULL && scratch_buf != NULL && scratch_cap > 0u) {
        (void)s5p_host_probe_sd(host, scratch_buf, scratch_cap, plat);
    }

    mem->mailbox.v3.plugin_count = (uint32_t)host->plugin_count;
    mem->mailbox.v3.active_drive = (uint32_t)host->active_drive;
    mem->mailbox.v3.arena_used = host->arena_cursor;
    mem->mailbox.v3.rejected_count = host->rejected_count;
    mem->mailbox.v3.last_error = (int32_t)host->last_error;
    mem->mailbox.v3.reserved[0] = 0u;
    mem->mailbox.v3.reserved[1] = 0u;
    mem->mailbox.v3.reserved[2] = 0u;
    return 0u;
}

/* Pure-C helper: convert a 96-byte FW 2.9 IMU FIFO sample into aligned right-handed
 * ENU (X=Right, Y=Forward, Z=Up) int16_t gyro (uDeg/s >> 15) and accel (16384 LSB/g). */
static S5U_CODE int16_t s5u_clamp_i16(int32_t v)
{
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

S5U_CODE void s5u_decode_imu_slot(const int32_t *slot_words, int16_t gyro[3], int16_t accel[3])
{
    /* Live-calibrated FW 2.9 FIFO1 96-byte slot:
     *   +0x00 vec0[0..2]: gyro [Yaw(+Right), Pitch(+Up), Roll(+CCW from behind)] in udeg/s
     *   +0x24 vec2[0..2]: accel [Ax(+Forward), Ay(+Left), Az(+Up)] at 16384 LSB/g
     * Align both into right-handed ENU (X=Right, Y=Forward, Z=Up) for Gyroflow XYZ:
     *   gx = +vec0[1] (Pitch Up)           ax = -vec2[1] (Right)
     *   gy = -vec0[2] (Roll CW from rear)  ay = +vec2[0] (Forward)
     *   gz = -vec0[0] (Yaw Left / CCW)     az = +vec2[2] (Up)
     */
    int32_t g_yaw   = slot_words[0];
    int32_t g_pitch = slot_words[1];
    int32_t g_roll  = slot_words[2];

    int32_t a_fwd  = slot_words[9];   /* +0x24 */
    int32_t a_left = slot_words[10];  /* +0x28 */
    int32_t a_up   = slot_words[11];  /* +0x2C */

    gyro[0] = s5u_clamp_i16(g_pitch >> 15);
    gyro[1] = s5u_clamp_i16((-g_roll) >> 15);
    gyro[2] = s5u_clamp_i16((-g_yaw) >> 15);

    accel[0] = s5u_clamp_i16(-a_left);
    accel[1] = s5u_clamp_i16(a_fwd);
    accel[2] = s5u_clamp_i16(a_up);
}

/* Pure-C helper: build sidecar path in dst (cap >= 64) from clip_path + ext, or
 * sequential fallback "<drive>:\S5PLUG\GYRO_NNNN.<ext>" if clip_path is NULL/empty. */
S5U_CODE uint32_t s5u_build_sidecar_path(
    char *dst, uint32_t cap, const char *clip_path, const char *ext,
    uint8_t fallback_drive, uint16_t seq)
{
    if (dst == NULL || cap < 24u || ext == NULL || ext[0] == '\0')
        return 0u;

    uint32_t p = 0u;
    if (clip_path != NULL && clip_path[0] != '\0') {
        int32_t dot = -1;
        for (uint32_t i = 0u; clip_path[i] != '\0' && p + 1u < cap; ++i) {
            char c = clip_path[i];
            if (c == '.') dot = (int32_t)p;
            else if (c == '\\' || c == '/') dot = -1;
            dst[p++] = c;
        }
        if (dot >= 0) {
            p = (uint32_t)dot;
        }
    } else {
        uint8_t drv = (fallback_drive == (uint8_t)'A') ? (uint8_t)'A' : (uint8_t)'B';
        dst[p++] = (char)drv;
        const char *mid = ":\\S5PLUG\\GYRO_";
        for (uint32_t i = 0u; mid[i] != '\0' && p + 1u < cap; ++i)
            dst[p++] = mid[i];
        /* Division-free 4-digit zero-padded decimal (0001..9999) */
        static const S5U_CONST uint16_t p10[4] = { 1000u, 100u, 10u, 1u };
        uint16_t v = seq;
        for (uint32_t i = 0u; i < 4u && p + 1u < cap; ++i) {
            uint16_t d = 0u;
            while (v >= p10[i]) { v = (uint16_t)(v - p10[i]); d++; }
            dst[p++] = (char)('0' + d);
        }
    }

    if (p + 1u < cap) dst[p++] = '.';
    for (uint32_t i = 0u; ext[i] != '\0' && p + 1u < cap; ++i)
        dst[p++] = ext[i];
    dst[p] = '\0';
    return p;
}

/* Pure-C helper: parse a DCF folder name like "100_PANA" -> 100 (0..999), else -1. */
S5U_CODE int32_t s5u_parse_dcim_dir_num(const char *name)
{
    if (name == NULL) return -1;
    if (name[0] < '0' || name[0] > '9' ||
        name[1] < '0' || name[1] > '9' ||
        name[2] < '0' || name[2] > '9' ||
        name[3] == '\0') {
        return -1;
    }
    return (int32_t)((name[0] - '0') * 100 + (name[1] - '0') * 10 + (name[2] - '0'));
}

/* Pure-C helper: return 1 if filename ends with .MOV or .MP4 (case-insensitive). */
S5U_CODE int s5u_is_video_filename(const char *name)
{
    if (name == NULL) return 0;
    uint32_t len = 0u;
    while (name[len] != '\0') len++;
    if (len < 5u || name[len - 4u] != '.') return 0;
    char c1 = name[len - 3u];
    char c2 = name[len - 2u];
    char c3 = name[len - 1u];
    if (c1 >= 'a' && c1 <= 'z') c1 = (char)(c1 - 'a' + 'A');
    if (c2 >= 'a' && c2 <= 'z') c2 = (char)(c2 - 'a' + 'A');
    if (c3 >= 'a' && c3 <= 'z') c3 = (char)(c3 - 'a' + 'A');
    if (c1 == 'M' && c2 == 'O' && c3 == 'V') return 1;
    if (c1 == 'M' && c2 == 'P' && c3 == '4') return 1;
    return 0;
}

/* Pure-C helper: return >0 if clip A is newer than clip B (timestamp, then name tie-break). */
S5U_CODE int s5u_cmp_clip_candidate(
    uint32_t hi_a, uint32_t lo_a, const char *name_a,
    uint32_t hi_b, uint32_t lo_b, const char *name_b)
{
    if (hi_a != hi_b) return (hi_a > hi_b) ? 1 : -1;
    if (lo_a != lo_b) return (lo_a > lo_b) ? 1 : -1;
    if (name_a == NULL || name_b == NULL) return 0;
    for (uint32_t i = 0u; ; ++i) {
        char a = name_a[i];
        char b = name_b[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return ((uint8_t)a > (uint8_t)b) ? 1 : -1;
        if (a == '\0') return 0;
    }
}

/* Pure-C runtime state machine (shared by 50 Hz camera worker & offline tests):
 *   Idle (0) -> Recording (1): on_rec_start + initial on_rec_frame drain
 *   Recording (1) -> (1):      on_rec_frame drain every 20 ms (~10 samples @ 500 Hz)
 *   Recording (1) -> Idle (0): final on_rec_frame drain + on_rec_stop (clean close)
 *   Idle (0) -> Idle (0):      on_standby_tick
 */
S5U_CODE void s5u_worker_step(struct s5u_mutable_region *mem, uint8_t is_recording)
{
    s5p_host_t *host = &mem->plugin_host.b.host;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;

    rt->worker_ticks++;
    mem->mailbox.v3.reserved[1] = rt->worker_ticks;

    s5p_clip_info_t info;
    if (host->api.get_clip_info != NULL) {
        host->api.get_clip_info(&info);
    } else {
        uint8_t *p = (uint8_t *)&info;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(info); ++i)
            p[i] = 0u;
    }
    info.is_recording = is_recording ? 1u : 0u;

    if (is_recording) {
        if (!rt->rec_active) {
            rt->rec_active = 1u;
            rt->rec_frame_idx = 0u;
            s5p_dispatch_rec_start(host, &info);
            mem->mailbox.v3.reserved[2] = (uint32_t)rt->sidecar_seq;
        }
        s5p_dispatch_rec_frame(host, rt->rec_frame_idx++);
    } else {
        if (rt->rec_active) {
            s5p_dispatch_rec_frame(host, rt->rec_frame_idx++);
            s5p_dispatch_rec_stop(host, &info);
            rt->rec_active = 0u;
        } else {
            s5p_dispatch_standby_tick(host, &info);
        }
    }
}

#if !defined(S5U_CAMERA) || defined(S5U_STAGE2)
static S5U_CODE uint32_t s5u_udiv32(uint32_t n, uint32_t d)
{
    if (d == 0u) return 0u;
    uint32_t q = 0u, r = 0u;
    for (int i = 31; i >= 0; --i) {
        r = (r << 1) | ((n >> (uint32_t)i) & 1u);
        if (r >= d) {
            r -= d;
            q |= (1u << (uint32_t)i);
        }
    }
    return q;
}

/* Pure-C Synchro Scan (IMX410 SHS1) line calculator (shared by Stage-2 hook & host tests).
 * Computes clamped, step-quantized integration lines from target_dhz (0.1 Hz units, e.g. 603 = 60.3 Hz)
 * and the active IMX410 TG parameters. Never touches VMAX or breaks frame cadence. */
S5U_CODE uint32_t s5u_compute_synchro_lines(
    uint32_t target_dhz,
    uint16_t hmax,
    uint16_t vmax,
    uint16_t guard,
    uint16_t max_shs1,
    uint16_t step,
    uint32_t clk_khz,
    uint8_t  allow_ext)
{
    if (target_dhz == 0u || hmax == 0u || vmax == 0u ||
        clk_khz < 10000u || clk_khz > 200000u)
        return 0u;
    if (step == 0u)
        step = 1u;

    /* 32-bit-safe numerator/denominator: clk_khz=81000 -> num=810,000,000 (< 2^32). */
    uint32_t num = clk_khz * 10000u;
    uint32_t den = (uint32_t)hmax * target_dhz;
    if (den == 0u)
        return 0u;
    uint32_t lines = s5u_udiv32(num + (den >> 1), den);

    if (step > 1u) {
        lines = s5u_udiv32(lines + (step >> 1), (uint32_t)step) * (uint32_t)step;
    }

    uint32_t min_lines = (vmax > max_shs1) ? (uint32_t)(vmax - max_shs1) : (uint32_t)step;
    if (min_lines < (uint32_t)step)
        min_lines = (uint32_t)step;
    /* Gate extended 2-frame exposure (2*VMAX - guard) strictly to Live View standby
     * (allow_ext != 0); during active recording (allow_ext == 0), enforce single-frame
     * lines <= (VMAX - guard) so ext_frames stays 0 and frame cadence / A/V sync hold. */
    uint32_t max_single = (vmax > guard) ? (uint32_t)(vmax - guard) : min_lines;
    uint32_t max_lines = (allow_ext != 0u && lines > max_single && (uint32_t)vmax * 2u > guard)
        ? ((uint32_t)vmax * 2u - (uint32_t)guard)
        : max_single;

    if (lines < min_lines) lines = min_lines;
    if (lines > max_lines) lines = max_lines;
    if (step > 1u) {
        lines = s5u_udiv32(lines, (uint32_t)step) * (uint32_t)step;
        if (lines < min_lines) lines = min_lines;
    }
    return lines;
}

/* Pure-C ISP_BACK Stage 5 (16-axis Sat/Hue) + Stage 5b (Bit-1 16-axis Hue-vs-Luma)
 * overlay helper (shared by camera hook & host unit tests). Temporarily overlays
 * active fields onto the 800-byte descriptor, invokes orig_fn(tbl), and restores
 * every touched byte immediately on return so Panasonic's pool stays 100% stock. */
S5U_CODE uint32_t s5u_isp_back_16axis_apply(
    uint8_t *tbl,
    const volatile s5p_cinelook_t *cl,
    uint32_t (*orig_fn)(uint8_t *))
{
    if (cl == NULL || tbl == NULL || (cl->apply_16axis == 0u && cl->apply_luma16 == 0u))
        return orig_fn(tbl);

    uint8_t saved_sh[64];
    uint8_t saved_luma[32];
    uint8_t saved_enum[64];
    uint8_t saved_bit1[4];
    uint8_t do_sh = (cl->apply_16axis != 0u) ? 1u : 0u;
    uint8_t do_lm = (cl->apply_luma16 != 0u) ? 1u : 0u;

    /* Old split looks may contain only High. Treat them as density off. */
    if (do_lm && (cl->apply_luma16==2u || cl->apply_luma16==3u)) {
        do_lm=0;
        for (unsigned i=0;i<16;i++) {
            uint8_t low = cl->apply_luma16==2u ?
                ((uint8_t)cl->luma16_hi[i]&15u) :
                (uint8_t)cl->luma16_lo[4+i/2];
            if (low) { do_lm=1; break; }
        }
    }
    if (do_sh) {
        for (uint32_t i = 0u; i < 64u; ++i)
            saved_sh[i] = tbl[0x38u + i];
        for (uint32_t i = 0u; i < 16u; ++i) {
            if (cl->apply_16axis == 2u) {
                /* Two native banks, potentially different even within the same frame. */
                for (unsigned j=i; j<32; j+=16) {
                    unsigned sat = (saved_sh[j]*cl->sat16[i]+50u)/100u;
                    int hue = (int8_t)saved_sh[32+j] + cl->hue16[i];
                    tbl[0x38u+j] = (uint8_t)(sat > 255u ? 255u : sat);
                    tbl[0x58u+j] = (uint8_t)(hue < -128 ? -128 : hue > 127 ? 127 : hue);
                }
                continue;
            }
            uint8_t s = cl->sat16[i];
            uint8_t h = (uint8_t)cl->hue16[i];
            tbl[0x38u + i] = s;
            tbl[0x48u + i] = s;
            tbl[0x58u + i] = h;
            tbl[0x68u + i] = h;
        }
    }
    if (do_lm) {
        for (uint32_t i = 0u; i < 32u; ++i)
            saved_luma[i] = tbl[0x1CCu + i];
        for (uint32_t i = 0u; i < 64u; ++i)
            saved_enum[i] = tbl[0x20Cu + i];
        for (uint32_t i = 0u; i < 4u; ++i)
            saved_bit1[i] = tbl[0x304u + i];

        for (uint32_t i = 0u; i < 16u; ++i) {
            /* B6G5 stores signed Low commands at 492..507. Retain only
             * Low from B6G3/B6G4, leaving the crossover fields stock. */
            if (cl->apply_luma16==4u) {
                tbl[0x1CCu+i]=(uint8_t)cl->luma16_hi[i];
            } else if (cl->apply_luma16==3u || cl->apply_luma16==2u) {
                uint8_t pair = cl->apply_luma16==3u ?
                    (uint8_t)cl->luma16_lo[4+i/2] : (uint8_t)cl->luma16_hi[i];
                uint8_t low = (cl->apply_luma16==3u && (i&1u)) ? (pair>>4) : (pair&15u);
                tbl[0x1CCu+i]=(uint8_t)((low^8)-8);
            } else {
                tbl[0x1CCu+i]=(uint8_t)cl->luma16_lo[i];
            }
            tbl[0x1DCu+i]=0u;
            /* p3_enum = 1u (LE u32): halves neutral bleed while keeping ~85% hue gain */
            tbl[0x20Cu + i * 4u + 0u] = 1u;
            tbl[0x20Cu + i * 4u + 1u] = 0u;
            tbl[0x20Cu + i * 4u + 2u] = 0u;
            tbl[0x20Cu + i * 4u + 3u] = 0u;
        }
        /* Enable ISP_BACK Bit-1 Hue-vs-Luma engine (+0x304 = 1u LE u32) */
        tbl[0x304u] = 1u;
        tbl[0x305u] = 0u;
        tbl[0x306u] = 0u;
        tbl[0x307u] = 0u;
    }

    uint32_t rc = orig_fn(tbl);

    if (do_lm) {
        for (uint32_t i = 0u; i < 4u; ++i)
            tbl[0x304u + i] = saved_bit1[i];
        for (uint32_t i = 0u; i < 64u; ++i)
            tbl[0x20Cu + i] = saved_enum[i];
        for (uint32_t i = 0u; i < 32u; ++i)
            tbl[0x1CCu + i] = saved_luma[i];
    }
    if (do_sh) {
        for (uint32_t i = 0u; i < 64u; ++i)
            tbl[0x38u + i] = saved_sh[i];
    }
    return rc;
}
#endif

#ifdef S5U_CAMERA

/* Verified MC801 FW 2.9 RTOS CFS, IMU, DRAM, ITRON task & cache entry points. */
typedef uint32_t (*fn_parse_path_t)(const char *path, uint32_t *out_mount, const char **out_rel, uint16_t *opt);
typedef uint32_t (*fn_sd_open_t)(uint32_t mount, uint32_t *out_fd, const char *rel, uint32_t mode, uint32_t flags, uint32_t opt);
typedef uint32_t (*fn_sd_read_t)(uint32_t fd, void *dst, uint32_t len, uint32_t *io_count, uint32_t a4, const uint8_t *a5);
typedef uint32_t (*fn_sd_size_t)(uint32_t fd, uint64_t *out_size);
typedef uint32_t (*fn_sd_close_t)(uint32_t fd, uint32_t arg1);
typedef uint32_t (*fn_fs_parse_path_t)(const char *path, uint32_t *out_drv, const char **out_rel, uint16_t *out_flag);
typedef uint32_t (*fn_fs_open_t)(uint32_t drv, uint32_t *out_fd, const char *rel, uint32_t mode);
typedef uint32_t (*fn_fs_seek_t)(uint32_t fd, uint32_t offset, uint32_t whence);
typedef uint32_t (*fn_fs_write_t)(uint32_t fd, const void *buf, uint32_t flags, uint32_t len, uint32_t z, uint32_t *out_stat);
typedef uint32_t (*fn_fs_close_t)(uint32_t fd, uint32_t flags);
typedef uint32_t (*fn_fs_find_first_t)(uint32_t drv, void *spec_20b, uint32_t *out_hnd, void *out_ent, uint32_t *out_cnt, void *res0, uint32_t *out_extra);
typedef uint32_t (*fn_fs_find_close_t)(uint32_t hnd, uint32_t extra);
typedef uint32_t (*fn_dram_alloc_t)(uint32_t size, uint32_t tag, uint32_t flags);
typedef int32_t  (*fn_dram_free_t)(uint32_t handle);
typedef uint32_t (*fn_dram_get_u32_t)(uint32_t handle);
typedef void (*fn_void_t)(void);

typedef struct {
    const char *pattern;
    uint16_t    flags;
    uint16_t    max_count;
    uint32_t    reserved;
    void       *cb;
    void       *cb_ctx;
} fw29_find_spec_t;

typedef struct {
    uint32_t tskatr;
    uint32_t exinf;
    void    *task;
    uint32_t itskpri;
    uint32_t stksz;
    void    *stk;
} fw29_ctsk_t;

typedef int32_t (*fn_cre_tsk_t)(int32_t tid, const fw29_ctsk_t *ctsk);
typedef int32_t (*fn_sta_tsk_t)(int32_t tid, uint32_t stacd);
typedef int32_t (*fn_dly_tsk_t)(uint32_t ms);

#define FW29_PARSE_PATH     ((fn_parse_path_t)(uintptr_t)0x873113B5u)
#define FW29_SD_OPEN        ((fn_sd_open_t)(uintptr_t)0x865D36AFu)
#define FW29_SD_READ        ((fn_sd_read_t)(uintptr_t)0x865D376Du)
#define FW29_SD_SIZE        ((fn_sd_size_t)(uintptr_t)0x865D3D8Fu)
#define FW29_SD_CLOSE       ((fn_sd_close_t)(uintptr_t)0x865D3723u)
/* Real-HW verified FAT32/exFAT streaming write & directory enumeration API (FW 2.9). */
#define FW29_FS_PARSE_PATH  ((fn_fs_parse_path_t)(uintptr_t)0x06426DA7u)
#define FW29_FS_OPEN        ((fn_fs_open_t)(uintptr_t)0x067DC0D5u)
#define FW29_FS_SEEK        ((fn_fs_seek_t)(uintptr_t)0x067ADAC9u)
#define FW29_FS_WRITE       ((fn_fs_write_t)(uintptr_t)0x067302D5u)
#define FW29_FS_CLOSE       ((fn_fs_close_t)(uintptr_t)0x067DA161u)
#define FW29_FS_FIND_FIRST  ((fn_fs_find_first_t)(uintptr_t)0x065D3C73u)
#define FW29_FS_FIND_CLOSE  ((fn_fs_find_close_t)(uintptr_t)0x065D3D63u)
#define FW29_FS_MODE_CREATE_NEW 0x0402u /* write + exclusive creation */
#define FW29_FS_EXISTS 0xA406u
/* Real-HW verified Panasonic 1.75 GiB unified Bank-0 DRAM allocator (FW 2.9). */
#define FW29_DRAM_INIT_FLAG 0x08AB0F98u
#define FW29_DRAM_BANK0_LO  0x0FC00000u
#define FW29_DRAM_BANK0_HI  0x40000000u
#define FW29_DRAM_TAG_BANK0 1u
#define FW29_DRAM_ALLOC     ((fn_dram_alloc_t)(uintptr_t)0x067E2E81u)
#define FW29_DRAM_FREE      ((fn_dram_free_t)(uintptr_t)0x067E2F41u)
#define FW29_DRAM_GET_ADDR  ((fn_dram_get_u32_t)(uintptr_t)0x067E30C9u)
#define FW29_DRAM_GET_SIZE  ((fn_dram_get_u32_t)(uintptr_t)0x067E310Du)
#define FW29_DCACHE_CLEAN   ((fn_void_t)(uintptr_t)0x0640FF77u) /* DCCSW: clean-only (safe with IRQs enabled) */
#define FW29_ICACHE_INVAL   ((fn_void_t)(uintptr_t)0x06410027u)

#define FW29_CRE_TSK        ((fn_cre_tsk_t)(uintptr_t)0x063BF4ADu)
#define FW29_STA_TSK        ((fn_sta_tsk_t)(uintptr_t)0x0647ED1Du)
#define FW29_DLY_TSK        ((fn_dly_tsk_t)(uintptr_t)0x066C23E9u)
#define FW29_RTOS_MAX_TID   0x08AA7FD4u
#define FW29_RTOS_TCB_TBL   0x08E15798u
#define FW29_WORKER_PRI     222u /* 100% unused band below all stock tasks (2..218); proven 8,928 ticks @ 50 Hz */
#define FW29_WORKER_POLL_MS 20u  /* 50 Hz (~10 IMU samples per tick; >6x 128ms FIFO margin) */

#define FW29_IMU_CTRL_ADDR  0x08A9DB90u
#define FW29_IMU_FIFO1_OFF  0x64u
#define FW29_IMU_WIDX_OFF   0x1800u
#define FW29_IMU_SLOT_SIZE  0x60u
#define FW29_VCL_STATE_ADDR 0x0B3C9510u

static S5U_CODE int cam_cfs_read_file(
    const char *path, uint8_t *dst, uint32_t cap, uint32_t *out_len, void *ctx)
{
    (void)ctx;
    uint32_t mount = 0u;
    uint32_t fd = 0u;
    const char *relative = NULL;
    uint64_t fsize = 0u;

    if (FW29_PARSE_PATH(path, &mount, &relative, NULL) != 0u || mount == 0u)
        return S5P_ERR_NO_FILE;
    uint32_t status = FW29_SD_OPEN(mount, &fd, relative, 0u, 2u, 0u);
    if (status != 0u)
        return (status == 0xA406u || status == 0xA405u) ? S5P_ERR_NO_FILE : S5P_ERR_BAD_HDR;

    if (FW29_SD_SIZE(fd, &fsize) != 0u || fsize == 0u || fsize > (uint64_t)cap) {
        (void)FW29_SD_CLOSE(fd, 0u);
        return (fsize > (uint64_t)cap) ? S5P_ERR_BAD_SIZE : S5P_ERR_NO_FILE;
    }

    uint32_t want = (uint32_t)fsize;
    uint32_t got = want;
    status = FW29_SD_READ(fd, dst, want, &got, 0u, NULL);
    (void)FW29_SD_CLOSE(fd, 0u);
    if (status != 0u || got != want)
        return S5P_ERR_BAD_SIZE;

    *out_len = got;
    return S5P_OK;
}

static S5U_CODE void cam_cache_sync(void *addr, uint32_t len, void *ctx)
{
    (void)addr;
    (void)len;
    (void)ctx;
    FW29_DCACHE_CLEAN();
    FW29_ICACHE_INVAL();
}

#define S5U_STAGE2_CFG_BUF_CAP  3072u
#define S5U_STAGE2_CFG_BUF_ADDR ((S5U_SD_SCRATCH_ADDR | 0x80000000u) + S5U_SD_SCRATCH_CAP - S5U_STAGE2_CFG_BUF_CAP)

static S5U_CODE int cam_api_cfg_read_int(const char *cfg_name, const char *key, int32_t *out)
{
    if (cfg_name == NULL || key == NULL || out == NULL)
        return -1;
    /* Use uncached alias so FW29_SD_READ DMA writes are immediately visible to CPU. */
    struct s5u_mutable_region *mem_nc =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_UNCACHED;
    char *path = mem_nc->cfg_scratch.path;
#ifdef S5U_STAGE2
    uint8_t *buf = (uint8_t *)(uintptr_t)S5U_STAGE2_CFG_BUF_ADDR;
    uint32_t cap = 1024u;
#else
    uint8_t *buf = mem_nc->cfg_scratch.buf;
    uint32_t cap = (uint32_t)sizeof(mem_nc->cfg_scratch.buf);
#endif

    const char *prefix = "B:\\S5PLUG\\";
    uint32_t p = 0u;
    while (prefix[p] != '\0') {
        path[p] = prefix[p];
        p++;
    }
    uint32_t i = 0u;
    while (cfg_name[i] != '\0' && p + 1u < sizeof(mem_nc->cfg_scratch.path)) {
        path[p++] = cfg_name[i++];
    }
    path[p] = '\0';

    uint32_t got = 0u;
    if (cam_cfs_read_file(path, buf, cap, &got, NULL) != S5P_OK) {
        path[0] = 'A';
        if (cam_cfs_read_file(path, buf, cap, &got, NULL) != S5P_OK)
            return -1;
    }
    return s5p_parse_cfg_int((const char *)buf, got, key, out);
}

static S5U_CODE void s5u_dcache_clean_range(uint32_t addr, uint32_t bytes)
{
    uint32_t p = addr & ~31u;
    uint32_t end = (addr + bytes + 31u) & ~31u;
    __asm__ volatile("dsb sy" ::: "memory");
    for (; p < end; p += 32u)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(p) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

/* Allocate a per-clip Bank-0 Cached DRAM buffer (32 MiB -> 16 MiB -> 8 MiB,
 * holding ~31 min of 500 Hz .gcsv with zero SD contention while recording),
 * falling back transparently to the 84 KiB free arena tail if unavailable. */
static S5U_CODE void cam_sidecar_alloc_buf(struct s5u_mutable_region *mem, struct s5u_rt_state *rt)
{
    if (rt->dram_handle != 0u) {
        (void)FW29_DRAM_FREE(rt->dram_handle);
    }
    rt->dram_handle = 0u;
    rt->sidecar_buf = 0u;
    rt->sidecar_cap = 0u;

    if (*(const volatile uint32_t *)(uintptr_t)FW29_DRAM_INIT_FLAG == 1u) {
        static const S5U_CONST uint32_t try_sz[3] = {
            32u * 1024u * 1024u,
            16u * 1024u * 1024u,
             8u * 1024u * 1024u,
        };
        for (uint32_t i = 0u; i < 3u; ++i) {
            uint32_t want = try_sz[i];
            uint32_t h = FW29_DRAM_ALLOC(want, FW29_DRAM_TAG_BANK0, 0u);
            if (h == 0u || (h & 0xFFFF0000u) == 0xFFFF0000u)
                continue;
            uint32_t pa = FW29_DRAM_GET_ADDR(h);
            uint32_t sz = FW29_DRAM_GET_SIZE(h);
            if (pa >= FW29_DRAM_BANK0_LO && pa < FW29_DRAM_BANK0_HI &&
                want <= (FW29_DRAM_BANK0_HI - pa) && sz >= want) {
                uint32_t aligned = (pa + 63u) & ~63u;
                uint32_t lost = aligned - pa;
                rt->dram_handle = h;
                rt->sidecar_buf = aligned;
                rt->sidecar_cap = want - lost;
                return;
            }
            (void)FW29_DRAM_FREE(h);
        }
    }

    /* Fallback: 64B-aligned free tail of the v3 plugin arena. */
    uint32_t used = (mem->mailbox.v3.arena_used + 63u) & ~63u;
#ifdef S5U_STAGE2
    uint32_t base = S5U_STAGE2_ARENA_BASE + used;
#else
    uint32_t base = S5P_ARENA_BASE_ADDR + used;
#endif
    if (base < S5U_WORKER_STACK_ADDR) {
        rt->sidecar_buf = base;
        rt->sidecar_cap = S5U_WORKER_STACK_ADDR - base;
    }
}

static S5U_CODE void cam_sidecar_free_buf(struct s5u_rt_state *rt)
{
    if (rt->dram_handle != 0u) {
        (void)FW29_DRAM_FREE(rt->dram_handle);
        rt->dram_handle = 0u;
    }
    rt->sidecar_buf = 0u;
    rt->sidecar_cap = 0u;
}

/* Scratch struct stored inside mem->cfg_scratch.buf (448 B) during DCIM scan. */
struct cam_dcim_scan {
    uint8_t  mode;       /* 0 = highest NNN_* folder under DCIM, 1 = newest .MOV/.MP4 */
    uint8_t  found_dir;
    uint8_t  found_clip;
    uint8_t  pad;
    int32_t  best_dir_num;
    uint32_t best_hi;
    uint32_t best_lo;
    char     best_dir[24];
    char     best_clip[32];
};

static S5U_CODE uint16_t cam_rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static S5U_CODE uint32_t cam_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static S5U_CODE void cam_copy_str(char *dst, uint32_t cap, const char *src)
{
    uint32_t n = 0u;
    while (n + 1u < cap && src[n] != '\0') {
        dst[n] = src[n];
        n++;
    }
    dst[n] = '\0';
}

/* Match only camera-style 8.3 video stems ending in a DCF counter. */
static S5U_CODE uint32_t cam_counter(const char *name)
{
    uint32_t n = 0u;
    for (unsigned i = 0; i < 8; ++i) {
        if (!name[i]) return 0;
        if (i < 4) continue;
        if (name[i] < '0' || name[i] > '9') return 0;
        n = n * 10u + (uint32_t)(name[i] - '0');
    }
    return name[8] == '.' && s5u_is_video_filename(name) ? n : 0;
}

/* Same read-only open as config loading. Unknown errors are never free names. */
static S5U_CODE int cam_exists(const char *path)
{
    uint32_t mount = 0, fd = 0;
    const char *rel = NULL;
    if (FW29_PARSE_PATH(path, &mount, &rel, NULL) || !mount) return -1;
    uint32_t rc = FW29_SD_OPEN(mount, &fd, rel, 0u, 2u, 0u);
    if (rc) return (rc == 0xA406u || rc == 0xA405u) ? 0 : -1;
    (void)FW29_SD_CLOSE(fd, 0u);
    return 1;
}

/* Check the contiguous tail even if FIND gave us only part of the folder.
 * Stop on a gap. Never return an intermediate name on error or budget exhaustion. */
static S5U_CODE int cam_follow_tail(char *full, unsigned stem)
{
    for (unsigned probe = 0; probe < 64; ++probe) {
        char *digits = full + stem + 4;
        int k = 3;
        while (k >= 0 && digits[k] == '9') --k;
        if (k < 0) return 1;
        ++digits[k];
        for (int j = k+1; j < 4; ++j) digits[j] = '0';
        int exists = cam_exists(full);
        if (exists < 0) return 0;
        if (!exists) {
            --digits[k];
            for (int j = k+1; j < 4; ++j) digits[j] = '9';
            return 1;
        }
    }
    return 0;
}

static S5U_CODE int cam_dcim_find_cb(const uint8_t *raw128, const uintptr_t *info)
{
    if (raw128 == NULL || info == NULL || info[1] == 0u)
        return 0;
    struct cam_dcim_scan *sc = (struct cam_dcim_scan *)(uintptr_t)info[1];

    /* Extract basename from full path @ +0x0D (fallback +0x00). */
    const char *src = (const char *)(raw128 + 0x0Du);
    const char *base = src;
    for (uint32_t i = 0u; i < 63u && src[i] != '\0'; ++i) {
        if (src[i] == '\\' || src[i] == '/')
            base = src + i + 1u;
    }
    if (base[0] == '\0')
        base = (const char *)raw128;

    char name[32];
    cam_copy_str(name, (uint32_t)sizeof(name), base);
    if (name[0] == '\0' ||
        (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0')))) {
        return 1;
    }

    uint32_t attr = cam_rd32(raw128 + 0x58u);
    if (sc->mode == 0u) {
        if ((attr & 0x10u) != 0u) {
            int32_t dnum = s5u_parse_dcim_dir_num(name);
            if (dnum >= 0 && (!sc->found_dir || dnum > sc->best_dir_num)) {
                sc->best_dir_num = dnum;
                sc->found_dir = 1u;
                cam_copy_str(sc->best_dir, (uint32_t)sizeof(sc->best_dir), name);
            }
        }
    } else {
        uint32_t number = cam_counter(name);
        if ((attr & 0x10u) == 0u && number) {
            uint32_t hi = ((uint32_t)cam_rd16(raw128 + 0x5Cu) << 16) |
                          ((uint32_t)(cam_rd16(raw128 + 0x5Eu) & 0xFFu) << 8) |
                          ((uint32_t)(cam_rd16(raw128 + 0x60u) & 0xFFu));
            uint32_t lo = ((uint32_t)(cam_rd16(raw128 + 0x62u) & 0xFFu) << 16) |
                          ((uint32_t)(cam_rd16(raw128 + 0x64u) & 0xFFu) << 8) |
                          ((uint32_t)(cam_rd16(raw128 + 0x66u) & 0xFFu));
            uint32_t best = cam_counter(sc->best_clip);
            if (number > best || (number == best &&
                s5u_cmp_clip_candidate(hi, lo, name, sc->best_hi, sc->best_lo, sc->best_clip) > 0)) {
                sc->best_hi = hi;
                sc->best_lo = lo;
                sc->found_clip = 1u;
                cam_copy_str(sc->best_clip, (uint32_t)sizeof(sc->best_clip), name);
            }
        }
    }
    return 1;
}

static S5U_CODE void cam_run_find(const char *pat, struct cam_dcim_scan *sc)
{
    uint32_t drv = 0u, hnd = 0u, found = 0u, extra = 0u;
    const char *rel = NULL;
    uint16_t flag = 0u;
    if (FW29_FS_PARSE_PATH(pat, &drv, &rel, &flag) != 0u)
        return;

    fw29_find_spec_t spec;
    spec.pattern   = rel;
    spec.flags     = 3u;
    spec.max_count = 0u;
    spec.reserved  = 0u;
    spec.cb        = (void *)(uintptr_t)&cam_dcim_find_cb;
    spec.cb_ctx    = sc;

    (void)FW29_FS_FIND_FIRST(drv, &spec, &hnd, NULL, &found, NULL, &extra);
    if (hnd != 0u)
        (void)FW29_FS_FIND_CLOSE(hnd, extra);
}

/* Scan primary_drv (and alternate slot for single-slot/relay setups) to locate the
 * newest finalized .MOV/.MP4 under <drv>:\DCIM\NNN_* and build "<stem>.gcsv". */
static S5U_CODE int cam_find_latest_clip_sidecar(
    struct s5u_mutable_region *mem, uint8_t primary_drv, char *out_path, uint32_t out_cap)
{
    struct cam_dcim_scan *sc = (struct cam_dcim_scan *)(void *)mem->cfg_scratch.buf;
    uint8_t drives[2];
    drives[0] = (primary_drv == (uint8_t)'A') ? (uint8_t)'A' : (uint8_t)'B';
    drives[1] = (drives[0] == (uint8_t)'A') ? (uint8_t)'B' : (uint8_t)'A';

    uint8_t  win_found = 0u;
    uint8_t  win_drv   = drives[0];
    uint32_t win_hi    = 0u;
    uint32_t win_lo    = 0u;
    char     win_dir[24];
    char     win_clip[32];
    win_dir[0] = '\0';
    win_clip[0] = '\0';

    for (uint32_t d = 0u; d < 2u; ++d) {
        uint8_t *z = (uint8_t *)sc;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(*sc); ++i) z[i] = 0u;

        char pat[48];
        pat[0] = (char)drives[d];
        cam_copy_str(pat + 1u, (uint32_t)(sizeof(pat) - 1u), ":\\DCIM\\*");
        sc->mode = 0u;
        cam_run_find(pat, sc);
        if (!sc->found_dir)
            continue;

        /* Build "<drv>:\DCIM\<best_dir>\*" */
        uint32_t p = 0u;
        pat[p++] = (char)drives[d];
        const char *mid = ":\\DCIM\\";
        for (uint32_t i = 0u; mid[i] != '\0'; ++i) pat[p++] = mid[i];
        for (uint32_t i = 0u; sc->best_dir[i] != '\0' && p + 3u < sizeof(pat); ++i)
            pat[p++] = sc->best_dir[i];
        pat[p++] = '\\';
        pat[p++] = '*';
        pat[p] = '\0';

        sc->mode = 1u;
        sc->found_clip = 0u;
        cam_run_find(pat, sc);
        if (!sc->found_clip)
            continue;

        /* On dual-slot backup, both cards have the same timestamp -> keep primary_drv on ties. */
        if (!win_found ||
            sc->best_hi > win_hi ||
            (sc->best_hi == win_hi && sc->best_lo > win_lo)) {
            win_found = 1u;
            win_drv = drives[d];
            win_hi = sc->best_hi;
            win_lo = sc->best_lo;
            cam_copy_str(win_dir, (uint32_t)sizeof(win_dir), sc->best_dir);
            cam_copy_str(win_clip, (uint32_t)sizeof(win_clip), sc->best_clip);
        }
    }

    if (!win_found)
        return 0;

    char full[64];
    uint32_t p = 0u;
    full[p++] = (char)win_drv;
    const char *mid = ":\\DCIM\\";
    for (uint32_t i = 0u; mid[i] != '\0' && p + 1u < sizeof(full); ++i) full[p++] = mid[i];
    for (uint32_t i = 0u; win_dir[i] != '\0' && p + 1u < sizeof(full); ++i) full[p++] = win_dir[i];
    if (p + 1u < sizeof(full)) full[p++] = '\\';
    unsigned stem = p;
    for (uint32_t i = 0u; win_clip[i] != '\0' && p + 1u < sizeof(full); ++i) full[p++] = win_clip[i];
    full[p] = '\0';

    if (!cam_follow_tail(full, stem)) return 0;
    return (s5u_build_sidecar_path(out_path, out_cap, full, "gcsv", win_drv, 1u) > 0u) ? 1 : 0;
}

static S5U_CODE int cam_api_sidecar_open(const char *clip_path, const char *ext)
{
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_mutable_region *mem_nc =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_UNCACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;

    uint8_t drv = (mem->mailbox.v3.active_drive == (uint32_t)'A') ? (uint8_t)'A' : (uint8_t)'B';
    uint16_t seq = (uint16_t)(rt->sidecar_seq + 1u);
    if (seq == 0u || seq > 9999u) seq = 1u;

    if (s5u_build_sidecar_path(mem->cfg_scratch.path, (uint32_t)sizeof(mem->cfg_scratch.path),
                               clip_path, ext, drv, seq) == 0u) {
        mem_nc->mailbox.v3.last_error = (int32_t)0xE0000001u;
        return -1;
    }

    cam_sidecar_alloc_buf(mem, rt);
    rt->sidecar_seq = seq;
    rt->sidecar_fd = 0u;
    rt->sidecar_len = 0u;
    rt->sidecar_open = 1u;
    rt->auto_match = (clip_path == NULL || clip_path[0] == '\0') ? 1u : 0u;
    /* Re-prime passive IMU cursor at clip start so first frame starts cleanly. */
    rt->imu_primed = 0u;
    mem_nc->mailbox.v3.last_error = (int32_t)(0xC0000000u | (uint32_t)seq);
    return 1;
}

static S5U_CODE int cam_api_sidecar_write(int handle, const void *buf, uint32_t len)
{
    if (handle != 1 || buf == NULL || len == 0u)
        return -1;
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;
    if (!rt->sidecar_open)
        return -1;

    if (rt->sidecar_buf == 0u || rt->sidecar_len >= rt->sidecar_cap)
        return 0;

    uint8_t *dst = (uint8_t *)(uintptr_t)rt->sidecar_buf;
    uint32_t avail = rt->sidecar_cap - rt->sidecar_len;
    uint32_t take = (len < avail) ? len : avail;
    const uint8_t *src = (const uint8_t *)buf;
    for (uint32_t i = 0u; i < take; ++i)
        dst[rt->sidecar_len + i] = src[i];
    rt->sidecar_len += take;
    return 0;
}

/* FW 2.9 native write mode 1, disposition 0. Never reopen an existing log. */
static S5U_CODE uint32_t cam_create_new(const char *path, uint32_t *fd)
{
    uint32_t drv = 0u;
    const char *rel = NULL;
    uint16_t flag = 0u;
    uint32_t rc = FW29_FS_PARSE_PATH(path, &drv, &rel, &flag);
    if (rc) return rc;
    for (unsigned i = 0; i < 4; ++i) {
        *fd = 0u;
        rc = FW29_FS_OPEN(drv, fd, rel, FW29_FS_MODE_CREATE_NEW);
        if (!rc || rc == FW29_FS_EXISTS) break;
        if (i < 3) (void)FW29_DLY_TSK(250u);
    }
    return rc;
}

static S5U_CODE void cam_api_sidecar_close(int handle)
{
    if (handle != 1)
        return;
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_mutable_region *mem_nc =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_UNCACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;
    if (!rt->sidecar_open)
        return;
    rt->sidecar_open = 0u;

    uint8_t *ram = (uint8_t *)(uintptr_t)rt->sidecar_buf;
    uint32_t cap = rt->sidecar_cap;
    uint32_t total = rt->sidecar_len;
    uint8_t used_dram = (rt->dram_handle != 0u) ? 1u : 0u;
    if (ram == NULL || total == 0u || total > cap) {
        cam_sidecar_free_buf(rt);
        mem_nc->mailbox.v3.last_error = (int32_t)0xE0000002u;
        return;
    }

    /* Wait for video recorder to finish closing .MOV (both r8==0 and vcl==0) + 500 ms settle. */
    for (uint32_t w = 0u; w < 60u; ++w) {
        uint32_t vcl = *(const volatile uint32_t *)(uintptr_t)FW29_VCL_STATE_ADDR;
        uint32_t r8  = *(const volatile uint8_t  *)(uintptr_t)0x08A9D78Fu;
        if (r8 == 0u && vcl == 0u)
            break;
        (void)FW29_DLY_TSK(50u);
    }
    (void)FW29_DLY_TSK(500u);

    char fallback_path[64];
    cam_copy_str(fallback_path, (uint32_t)sizeof(fallback_path), mem->cfg_scratch.path);

    uint8_t matched_clip = 0u;
    if (rt->auto_match) {
        uint8_t drv = (mem->mailbox.v3.active_drive == (uint32_t)'A') ? (uint8_t)'A' : (uint8_t)'B';
        for (uint32_t scan = 0u; scan < 7u; ++scan) {
            char cand[64];
            cand[0] = '\0';
            if (cam_find_latest_clip_sidecar(mem, drv, cand, (uint32_t)sizeof(cand))) {
                int same = 1;
                for (uint32_t k = 0u; k < sizeof(cand); ++k) {
                    if (cand[k] != rt->last_clip_path[k]) { same = 0; break; }
                    if (cand[k] == '\0') break;
                }
                if (!same) {
                    cam_copy_str(mem->cfg_scratch.path, (uint32_t)sizeof(mem->cfg_scratch.path), cand);
                    matched_clip = 1u;
                    break;
                }
            }
            if (scan < 6u) (void)FW29_DLY_TSK(500u);
        }
        if (!matched_clip) {
            cam_copy_str(mem->cfg_scratch.path, (uint32_t)sizeof(mem->cfg_scratch.path), fallback_path);
        }
    }

    uint32_t fd = 0u;
    uint32_t orc = cam_create_new(mem->cfg_scratch.path, &fd);
    if (orc && matched_clip) {
        matched_clip = 0u;
        cam_copy_str(mem->cfg_scratch.path, sizeof(mem->cfg_scratch.path), fallback_path);
        orc = cam_create_new(mem->cfg_scratch.path, &fd);
    }
    if (rt->auto_match && !matched_clip) {
        uint16_t seq = rt->sidecar_seq;
        for (unsigned j = 0; orc == FW29_FS_EXISTS && j < 64; ++j) {
            if (++seq > 9999u) seq = 1u;
            s5u_build_sidecar_path(mem->cfg_scratch.path, sizeof(mem->cfg_scratch.path),
                                   NULL, "gcsv", (uint8_t)fallback_path[0], seq);
            orc = cam_create_new(mem->cfg_scratch.path, &fd);
        }
    }
    if (orc != 0u) {
        cam_sidecar_free_buf(rt);
        mem_nc->mailbox.v3.last_error = (int32_t)(0xE2000000u | (orc & 0x00FFFFFFu));
        return;
    }
    (void)FW29_FS_SEEK(fd, 0u, 1u);

    /* Fast 16 KiB DMA chunks directly from 64B-aligned Bank-0 Cached DRAM (or arena fallback). */
    uint32_t off = 0u;
    while (off < total) {
        uint32_t chunk = total - off;
        if (chunk > 16384u)
            chunk = 16384u;
        s5u_dcache_clean_range((uint32_t)(uintptr_t)(ram + off), chunk);
        uint32_t stat[2] = { 0u, 0u };
        uint32_t wrc = FW29_FS_WRITE(fd, ram + off, 0u, chunk, 0u, stat);
        if (wrc != 0u && stat[1] == 0u) {
            (void)FW29_DLY_TSK(100u);
            stat[0] = 0u; stat[1] = 0u;
            wrc = FW29_FS_WRITE(fd, ram + off, 0u, chunk, 0u, stat);
        }
        if (wrc != 0u || stat[1] != chunk) {
            (void)FW29_FS_CLOSE(fd, 0u);
            cam_sidecar_free_buf(rt);
            mem_nc->mailbox.v3.last_error = (wrc != 0u)
                ? (int32_t)(0xE3000000u | (wrc & 0x00FFFFFFu))
                : (int32_t)(0xE4000000u | (stat[1] & 0x00FFFFFFu));
            return;
        }
        off += chunk;
    }
    (void)FW29_FS_CLOSE(fd, 0u);
    if (matched_clip) {
        cam_copy_str(rt->last_clip_path, (uint32_t)sizeof(rt->last_clip_path), mem->cfg_scratch.path);
    }
    cam_sidecar_free_buf(rt);

    /* Status tag: 0xC1=arena+fallback, 0xC2=DRAM+fallback, 0xC3=arena+DCIM, 0xC4=DRAM+DCIM. */
    uint32_t tag = 0xC1000000u + (used_dram ? 0x01000000u : 0u) + (matched_clip ? 0x02000000u : 0u);
    uint32_t reported = (total > 0x00FFFFFFu) ? 0x00FFFFFFu : total;
    mem_nc->mailbox.v3.last_error = (int32_t)(tag | reported);
}

static S5U_CODE void cam_api_get_clip_info(s5p_clip_info_t *out)
{
    if (out == NULL)
        return;
    uint8_t *p = (uint8_t *)out;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*out); ++i)
        p[i] = 0u;
    out->photo_style = *(const volatile uint8_t *)(uintptr_t)0x08CC1864u;
#ifdef S5U_STAGE2
    uint16_t raw_qid = *(const volatile uint16_t *)(uintptr_t)0x08CC2038u;
    out->qid = raw_qid;
    uint32_t qidx = (uint32_t)(raw_qid & 0x01FFu);
    if (qidx > 0u && qidx < 0x01C0u) {
        /* Live DRAM MQT (base 0x08AA4040, stride 0x28, +0x00=qid, +0x0C=fps_code).
         * MQT has a 2-row offset shift between QID 0x8F (diff 0) and QID 0x9D+ (diff +2),
         * so verify entry[0] == qidx before reading fps_code (+0x0C). */
        static const S5U_CONST uint32_t fps_num_tbl[8] = {
            24000u, 24u, 25u, 30000u, 48000u, 48u, 50u, 60000u
        };
        static const S5U_CONST uint32_t fps_den_tbl[8] = {
            1001u, 1u, 1u, 1001u, 1001u, 1u, 1u, 1001u
        };
        uint32_t entry = 0u;
        uint32_t cand2 = 0x08AA4090u + qidx * 0x28u;
        uint32_t cand0 = 0x08AA4040u + qidx * 0x28u;
        if (*(const volatile uint32_t *)(uintptr_t)cand2 == qidx) {
            entry = cand2;
        } else if (*(const volatile uint32_t *)(uintptr_t)cand0 == qidx) {
            entry = cand0;
        } else {
            for (uint32_t i = 0u; i < 0x108u; ++i) {
                uint32_t row = 0x08AA4040u + i * 0x28u;
                if (*(const volatile uint32_t *)(uintptr_t)row == qidx) {
                    entry = row;
                    break;
                }
            }
        }
        if (entry != 0u) {
            uint32_t fcode = *(const volatile uint32_t *)(uintptr_t)(entry + 0x0Cu);
            if (fcode < 8u) {
                out->fps_num = fps_num_tbl[fcode];
                out->fps_den = fps_den_tbl[fcode];
            }
        }
    }
#endif
    uint32_t vcl = *(const volatile uint32_t *)(uintptr_t)FW29_VCL_STATE_ADDR;
    uint32_t r8  = *(const volatile uint8_t  *)(uintptr_t)0x08A9D78Fu;
    out->is_recording = (r8 != 0u || vcl == 3u) ? 1u : 0u;
}

/* 100% passive shadow reader of FW 2.9 IMU FIFO1 (500.0 Hz, 64 x 96-byte slots).
 * Never writes to stock read_idx (+0x1804) -> zero interference with IBIS/OIS. */
static S5U_CODE int cam_api_get_imu_sample(int16_t gyro[3], int16_t accel[3], uint32_t *ts_us)
{
    if (gyro == NULL || accel == NULL || ts_us == NULL)
        return -1;

    uint32_t fifo1 = *(const volatile uint32_t *)(uintptr_t)(FW29_IMU_CTRL_ADDR + FW29_IMU_FIFO1_OFF);
    if (fifo1 < 0x01000000u || fifo1 >= 0xF0000000u || (fifo1 & 3u) != 0u)
        return -1;

    uint32_t widx = *(const volatile uint32_t *)(uintptr_t)(fifo1 + FW29_IMU_WIDX_OFF);
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;

    if (!rt->imu_primed) {
        rt->imu_last_idx = widx - 1u;
        rt->imu_primed = 1u;
    } else if ((uint32_t)(widx - rt->imu_last_idx) > 64u) {
        /* Overrun guard: clamp to oldest live slot in 64-entry ring. */
        rt->imu_last_idx = widx - 64u;
    }

    if (rt->imu_last_idx == widx)
        return -1;

    uint32_t slot_addr = fifo1 + ((rt->imu_last_idx & 0x3Fu) * FW29_IMU_SLOT_SIZE);
    const volatile int32_t *w = (const volatile int32_t *)(uintptr_t)slot_addr;
    int32_t snap[12];
    snap[0]  = w[0];
    snap[1]  = w[1];
    snap[2]  = w[2];
    snap[9]  = w[9];
    snap[10] = w[10];
    snap[11] = w[11];

    s5u_decode_imu_slot(snap, gyro, accel);
    *ts_us = rt->imu_last_idx * 2000u;
    rt->imu_last_idx++;
    return 0;
}

#ifndef S5U_STAGE2
static S5U_CODE int cam_api_get_lens_unwired(uint16_t *focal_mm10, uint16_t *fnum10, uint32_t *focus_pos)
{
    (void)focal_mm10; (void)fnum10; (void)focus_pos;
    return -1;
}
#endif

static S5U_CODE void cam_api_hw_wfm_unwired(uint32_t mode, uint16_t x, uint16_t y)
{
    (void)mode; (void)x; (void)y;
}

typedef uint32_t (*fn_avio_read_lut_t)(uint32_t lut_id, const void *buf, uint32_t size);
#define FW29_AVIO_READ_LUT  ((fn_avio_read_lut_t)(uintptr_t)0x067BE1BFu) /* AVIO_ReadLUTFile(1..4, buf, len) */

static S5U_CODE int cam_api_hw_lut_load(const char *vlt_path)
{
    if (vlt_path == NULL || vlt_path[0] == '\0')
        return -1;

    uint32_t slot = 1u;
    const char *path = vlt_path;
    if (vlt_path[0] >= '1' && vlt_path[0] <= '4' && vlt_path[1] == ':') {
        slot = (uint32_t)(vlt_path[0] - '0');
        path = vlt_path + 2;
    }

    if (*(const volatile uint32_t *)(uintptr_t)FW29_DRAM_INIT_FLAG == 0u)
        return -2;

    uint32_t handle = FW29_DRAM_ALLOC(0x20000u, FW29_DRAM_TAG_BANK0, 0u);
    if (handle == 0u || (handle & 0xFFFF0000u) == 0xFFFF0000u)
        return -3;

    uint32_t va = FW29_DRAM_GET_ADDR(handle);
    uint32_t sz = FW29_DRAM_GET_SIZE(handle);
    int rc = -4;
    if (va >= FW29_DRAM_BANK0_LO && va < FW29_DRAM_BANK0_HI && sz >= 0x20000u) {
        uint8_t *buf_nc = (uint8_t *)(uintptr_t)(va | 0x80000000u);
        uint32_t file_len = 0u;
        if (cam_cfs_read_file(path, buf_nc, 0x20000u, &file_len, NULL) == S5P_OK && file_len > 0u) {
            uint32_t ok = FW29_AVIO_READ_LUT(slot, (const void *)buf_nc, file_len);
            rc = (ok != 0u) ? 0 : -5;
        }
    }
    (void)FW29_DRAM_FREE(handle);
    return rc;
}

static S5U_CODE int cam_api_focus_step_unwired(int8_t dir_speed)
{
    (void)dir_speed;
    return -1;
}

/* Verified FW 2.9 LCD View Assist hook & UI state (V3_OFFLINE_STATIC_SPECS_2026-12-09.md §1). */
typedef void (*fn_set_lcd_va_t)(uint32_t lcd_on, uint32_t lut_id);
#define FW29_SET_LCD_VA        ((fn_set_lcd_va_t)(uintptr_t)0x066AE541u)
#define FW29_VA_HOOK_ADDR      0x066AE6D6u /* BL 0x066AE540 inside ApplyViewAssist */
#define FW29_VA_HOOK_STOCK     0xFF33F7FFu /* ff f7 33 ff */
#define FW29_VA_HOOK_PATCH     0xDD83F22Eu /* bl 0x070DD1E0 */
#define FW29_VA_CAVE_ADDR      0x070DD1E0u /* 8 B trampoline inside 0x070DD000..0x070DD1FF 0xFF cave */
#define FW29_VA_CAVE_LDR_PC    0xF000F8DFu
#define FW29_VA_MODE_ADDR      0x08AA0CA7u /* va_state+0x17: 2 == Playback (S5 FW 2.9 proven live) */
#define FW29_UI_VA_LUT_ADDR    0x08CC576Au /* UI LUT Select slot (0..4) */
#define FW29_UI_VA_LCD_ADDR    0x08CC576Bu /* UI LCD View Assist enable (0/1) */
#define S5P_VA_CMD_ARM_FC      0x80u       /* Enable 1-tap LCD False Color hook on lut_slot */
#define S5P_VA_CMD_DISARM_FC   0x81u       /* Disable 1-tap LCD False Color hook */

#ifdef S5U_STAGE2
static S5U_CODE const volatile s5p_cinelook_t *cam_v12_find_cinelook(uint8_t style);
#endif
static S5U_CODE void cam_lcd_va_hook(uint32_t lcd_on, uint32_t lut_id)
{
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;
    uint8_t va_mode = *(const volatile uint8_t *)(uintptr_t)FW29_VA_MODE_ADDR;

    if (va_mode != 2u) {
#ifdef S5U_STAGE2
        uint8_t film_mode = *(const volatile uint8_t *)(uintptr_t)0x08CC185Au;
        const volatile s5p_cinelook_t *cl = cam_v12_find_cinelook(film_mode);
        uint8_t is_cl = (cl != NULL) ? 1u : 0u;

        /* 3-state False Color cycle on V-Log View Assist Fn button (works in V-Log AND CINELOOK target_style):
         *   0 = Monitoring LUT -> 1 = False Color (SET4) -> 2 = Raw Log / OFF -> 0
         * Advances ONLY when Panasonic's UI_VA_LCD toggle (0x08CC576B) flips! */
        if (rt->falseclr_enabled != 0u) {
            uint8_t ui_lcd = *(const volatile uint8_t *)(uintptr_t)FW29_UI_VA_LCD_ADDR;
            if (rt->va_last_ui_lcd == 0xFFu) {
                rt->va_cycle = (ui_lcd != 0u) ? 0u : 2u;
                rt->va_last_ui_lcd = ui_lcd;
            } else if (ui_lcd != rt->va_last_ui_lcd) {
                rt->va_last_ui_lcd = ui_lcd;
                rt->va_cycle = (uint8_t)((rt->va_cycle + 1u) % 3u);
            }
            if (rt->va_cycle == 0u) {
                if (is_cl && cl->mon_lut <= 4u) {
                    lcd_on = 1u;
                    lut_id = (uint32_t)cl->mon_lut;
                } else if (is_cl && cl->mon_lut == 0xFFu) {
                    /* Non-log baked look with no monitoring LUT: skip straight to Raw OFF */
                    lcd_on = 0u;
                } else {
                    lcd_on = 1u;
                    uint8_t ui_lut = *(const volatile uint8_t *)(uintptr_t)FW29_UI_VA_LUT_ADDR;
                    if (ui_lut <= 4u) lut_id = (uint32_t)ui_lut;
                }
            } else if (rt->va_cycle == 1u) {
                lcd_on = 1u;
                lut_id = (uint32_t)rt->falseclr_lut_slot;
            } else {
                lcd_on = 0u;
            }
        } else if (is_cl) {
            if (cl->mon_lut <= 4u && lcd_on != 0u) {
                lut_id = (uint32_t)cl->mon_lut;
            } else if (cl->mon_lut == 0xFFu) {
                lcd_on = 0u;
            }
        }
#else
        if (rt->falseclr_enabled != 0u && lcd_on == 0u && lut_id != (uint32_t)rt->falseclr_lut_slot) {
            lcd_on = 1u;
            lut_id = (uint32_t)rt->falseclr_lut_slot;
        }
#endif
    }
    FW29_SET_LCD_VA(lcd_on, lut_id);
}

static S5U_CODE int cam_api_get_view_assist(uint8_t *lcd_on, uint8_t *lut_slot)
{
    if (lcd_on != NULL)
        *lcd_on = *(const volatile uint8_t *)(uintptr_t)FW29_UI_VA_LCD_ADDR;
    if (lut_slot != NULL)
        *lut_slot = *(const volatile uint8_t *)(uintptr_t)FW29_UI_VA_LUT_ADDR;
    return 0;
}

static S5U_CODE int cam_api_set_view_assist(uint8_t lcd_on, uint8_t lut_slot)
{
    if (lut_slot > 4u)
        return -1;

    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;

    if (lcd_on == S5P_VA_CMD_ARM_FC) {
        volatile uint16_t *hook = (volatile uint16_t *)(uintptr_t)FW29_VA_HOOK_ADDR;
        uint32_t cur = (uint32_t)hook[0] | ((uint32_t)hook[1] << 16);
        volatile uint32_t *cave = (volatile uint32_t *)(uintptr_t)FW29_VA_CAVE_ADDR;
        if (cur != FW29_VA_HOOK_STOCK && cur != FW29_VA_HOOK_PATCH)
            return -2;
        if (cave[0] != 0xFFFFFFFFu && cave[0] != FW29_VA_CAVE_LDR_PC)
            return -3;

        rt->falseclr_lut_slot = lut_slot;
#ifdef S5U_STAGE2
        uint8_t initial = *(const volatile uint8_t *)(uintptr_t)FW29_UI_VA_LCD_ADDR;
        uint8_t playback = *(const volatile uint8_t *)(uintptr_t)FW29_VA_MODE_ADDR == 2u;
        rt->va_last_ui_lcd = !playback && initial <= 1u ? initial : 0xFFu;
        rt->va_cycle = initial == 0u ? 2u : 0u;
#endif
        rt->falseclr_enabled = 1u;

        uint32_t cpsr;
        __asm__ volatile (
            "mrs %0, cpsr\n"
            "cpsid i\n"
            : "=r"(cpsr) :: "memory"
        );
        cave[0] = FW29_VA_CAVE_LDR_PC;
        cave[1] = (uint32_t)(uintptr_t)&cam_lcd_va_hook | 1u;
        hook[0] = (uint16_t)(FW29_VA_HOOK_PATCH & 0xFFFFu);
        hook[1] = (uint16_t)(FW29_VA_HOOK_PATCH >> 16);
        FW29_DCACHE_CLEAN();
        FW29_ICACHE_INVAL();
        __asm__ volatile ("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
        return 0;
    }

    if (lcd_on == S5P_VA_CMD_DISARM_FC) {
        rt->falseclr_enabled = 0u;
        return 0;
    }

    if (lcd_on <= 1u) {
        FW29_SET_LCD_VA((uint32_t)lcd_on, (uint32_t)lut_slot);
        return 0;
    }
    return -1;
}

#ifdef S5U_STAGE2
/* ============================================================================
 * API v1.1 Stage-2 Host Primitives (S5UCORE.BIN @ 0x07EE7840, 26 KiB budget)
 * All addresses [PROVEN STATIC] + [PROVEN LIVE] (s5_api_v2_candidates.py +
 * FLICKR_SHS1_STATIC_MAP.md).
 * ============================================================================ */

static S5U_CODE int cam_api_get_lens_v11(uint16_t *focal_mm10, uint16_t *fnum10, uint32_t *focus_pos)
{
    if (focal_mm10 != NULL)
        *focal_mm10 = *(const volatile uint16_t *)(uintptr_t)0x08CA80F0u;
    if (fnum10 != NULL)
        *fnum10 = *(const volatile uint16_t *)(uintptr_t)0x08CC1930u; /* Q8.8 APEX Av */
    if (focus_pos != NULL)
        *focus_pos = *(const volatile uint32_t *)(uintptr_t)0x08CC1974u; /* focus distance mm */
    return 0;
}

static S5U_CODE int cam_api_set_dual_iso(uint8_t rec_mode, uint8_t lv_mode)
{
    if (rec_mode > 2u || lv_mode > 2u)
        return -1;
    volatile uint32_t *reg = (volatile uint32_t *)(uintptr_t)0x063029D0u;
    uint32_t cpsr;
    __asm__ volatile (
        "mrs %0, cpsr\n"
        "cpsid i\n"
        : "=r"(cpsr) :: "memory"
    );
    uint32_t v = *reg;
    v = (v & ~0x0000F0F0u)
      | (((uint32_t)rec_mode & 0xFu) << 4)
      | (((uint32_t)lv_mode  & 0xFu) << 12);
    *reg = v;
    __asm__ volatile ("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    FW29_DCACHE_CLEAN();
    return 0;
}

static S5U_CODE int cam_api_get_dual_iso(uint8_t *rec_circuit, uint8_t *lv_circuit, uint16_t *analog_gain)
{
    if (rec_circuit != NULL)
        *rec_circuit = *(const volatile uint8_t *)(uintptr_t)0x08B442E6u;
    if (lv_circuit != NULL)
        *lv_circuit = *(const volatile uint8_t *)(uintptr_t)0x08B442BAu;
    if (analog_gain != NULL)
        *analog_gain = *(const volatile uint16_t *)(uintptr_t)0x08B442B2u;
    return 0;
}

static S5U_CODE int16_t cam_decode_ntc_b_c10(uint16_t adc)
{
    const volatile uint16_t *tbl = (const volatile uint16_t *)(uintptr_t)0x06F48D84u;
    for (uint32_t i = 0u; i < 8u; ++i) {
        uint16_t lo = tbl[i * 4u + 0u];
        uint16_t hi = tbl[i * 4u + 1u];
        if (adc > lo && adc <= hi) {
            int16_t slope = (int16_t)tbl[i * 4u + 2u];
            int16_t bias  = (int16_t)tbl[i * 4u + 3u];
            int32_t prod = (int32_t)adc * (int32_t)slope;
            int32_t q = (prod < 0) ? -(int32_t)s5u_udiv32((uint32_t)(-prod), 100u)
                                   :  (int32_t)s5u_udiv32((uint32_t)prod, 100u);
            int32_t dk = q + ((int32_t)bias * 10);
            return (int16_t)(dk - 2730);
        }
    }
    return -999;
}

static S5U_CODE int cam_api_get_system_health(s5p_health_t *out)
{
    if (out == NULL)
        return -1;
    out->cmos_temp_c10  = cam_decode_ntc_b_c10(*(const volatile uint16_t *)(uintptr_t)0x08C9A3FCu);
    out->body1_temp_c10 = cam_decode_ntc_b_c10(*(const volatile uint16_t *)(uintptr_t)0x08C9A42Cu);
    out->body2_temp_c10 = cam_decode_ntc_b_c10(*(const volatile uint16_t *)(uintptr_t)0x08C9A42Au);
    out->batt_mv        = (uint16_t)(*(const volatile uint16_t *)(uintptr_t)0x062A9200u * 10u);
    out->tick_ms        = *(const volatile uint32_t *)(uintptr_t)0x08AB6394u;
    return 0;
}

static S5U_CODE int cam_api_get_audio_levels(s5p_audio_t *out)
{
    if (out == NULL)
        return -1;
    out->l_dbfs      = *(const volatile int32_t *)(uintptr_t)0x08A94F94u;
    out->r_dbfs      = *(const volatile int32_t *)(uintptr_t)0x08A94F98u;
    out->peak_l_dbfs = *(const volatile int32_t *)(uintptr_t)0x08A94FB4u;
    out->peak_r_dbfs = *(const volatile int32_t *)(uintptr_t)0x08A94FB8u;
    return 0;
}

static S5U_CODE uint32_t cam_live_iso(void)
{
    uint32_t v = *(const volatile uint32_t *)(uintptr_t)0x08CC1944u;
    return (v >= 10u && v <= 204800u) ? v : 0u;
}

static S5U_CODE int cam_api_get_exposure_info(s5p_exposure_t *out)
{
    if (out == NULL)
        return -1;
    uint32_t iso = cam_live_iso();
    out->iso = iso <= 65535u ? (uint16_t)iso : 0u; /* preserve legacy layout */
    out->shutter_tv_q88    = *(const volatile uint16_t *)(uintptr_t)0x08CC1936u; /* live actual Tv (works in ANGLE & SEC) */
    out->aperture_av_q88   = *(const volatile uint16_t *)(uintptr_t)0x08CC1930u;
    out->qid               = *(const volatile uint16_t *)(uintptr_t)0x08CC2038u;
    out->tg_hmax           = *(const volatile uint16_t *)(uintptr_t)0x08B44218u;
    out->tg_vmax           = *(const volatile uint16_t *)(uintptr_t)0x08B4421Cu;
    out->tg_shs1           = *(const volatile uint16_t *)(uintptr_t)0x08B44298u;
    out->mode_dial         = *(const volatile uint8_t  *)(uintptr_t)0x08CC1820u;
    out->ss_gain_mode      = *(const volatile uint8_t  *)(uintptr_t)0x08CC561Fu; /* 0=SEC/ISO, 1=ANGLE/ISO, 2=SEC/dB */
    out->shutter_ui_tv_q88 = *(const volatile uint16_t *)(uintptr_t)0x08CC57BEu; /* crisp UI SEC dial */
    uint16_t angle = *(const volatile uint16_t *)(uintptr_t)0x08CC5EEEu; /* [PROVEN LIVE] UI ANGLE dial in 0.01 deg (18000=180.0, 9000=90.0) */
    const struct s5u_mutable_region *mem =
        (const struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    if (mem->plugin_host.b.rt.synchro_enabled && !mem->plugin_host.b.rt.relative_angle && out->ss_gain_mode == 1u) {
        uint16_t uist = *(const volatile uint16_t *)(uintptr_t)0x08A9288Cu; /* FW29_UIST_ADDR */
        if (uist != 0x1001u) {
            /* Outside clean Live View (Menu / Q.Menu / Photo Style / Playback):
             * keep 0x08CC5EEE recentered at 180.00 deg so menu dial spins or
             * Photo Style/SAT/HUE edits never shift Synchro Scan Hz. */
            *(volatile uint16_t *)(uintptr_t)0x08CC5EEEu = 18000u;
            angle = 18000u;
        }
    }
    out->shutter_angle_q88 = angle;
    return 0;
}

/* Universal IMX410 SHS1 / Synchro Scan hook @ 0x066F4CA2 (FLICKR_SHS1_STATIC_MAP.md). */
#define FW29_SHS1_HOOK_ADDR    0x066F4CA2u
#define FW29_SHS1_HOOK_STOCK   0x43F0E92Du /* push.w {r4, r5, r6, r7, r8, sb, lr} */
#define FW29_SHS1_HOOK_PATCH   0x9A8DF1E8u /* b.w 0x070DD1C0 */
#define FW29_SHS1_CAVE_ADDR    0x070DD1C0u /* 8 B trampoline inside 0x070DD000..0x070DD1FF 0xFF cave */

extern void cam_shs1_hook_asm(void) __attribute__((visibility("hidden")));

S5U_CODE uint32_t cam_shs1_override_lines(uint32_t lines, const void *r1, const volatile uint16_t *tg)
{
    (void)r1;
    const struct s5u_mutable_region *mem =
        (const struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    const struct s5u_rt_state *rt = &mem->plugin_host.b.rt;
    if (!rt->synchro_enabled || rt->synchro_target_dhz == 0u || tg == NULL)
        return lines;

    uint16_t hmax     = tg[0];  /* +0x00 */
    uint16_t vmax     = tg[2];  /* +0x04 */
    uint16_t guard    = tg[6];  /* +0x0C */
    uint16_t max_shs1 = tg[7];  /* +0x0E */
    uint16_t step     = tg[9];  /* +0x12 */
    uint32_t clk_khz  = *(const volatile uint32_t *)(const volatile void *)&tg[16]; /* +0x20 */
    uint8_t  rec_now  = (rt->rec_active != 0u ||
                         *(const volatile uint8_t  *)(uintptr_t)0x08A9D78Fu != 0u ||
                         *(const volatile uint32_t *)(uintptr_t)FW29_VCL_STATE_ADDR == 3u) ? 1u : 0u;

    uint32_t out = s5u_compute_synchro_lines(
        rt->synchro_target_dhz, hmax, vmax, guard, max_shs1, step, clk_khz, rec_now ? 0u : 1u);
    return (out != 0u) ? out : lines;
}

static S5U_CODE int cam_v11_install_shs1_hook(void)
{
    volatile uint16_t *hook = (volatile uint16_t *)(uintptr_t)FW29_SHS1_HOOK_ADDR;
    uint32_t cur = (uint32_t)hook[0] | ((uint32_t)hook[1] << 16);
    volatile uint32_t *cave = (volatile uint32_t *)(uintptr_t)FW29_SHS1_CAVE_ADDR;
    if (cur != FW29_SHS1_HOOK_STOCK && cur != FW29_SHS1_HOOK_PATCH)
        return -2;
    if (cave[0] != 0xFFFFFFFFu && cave[0] != FW29_VA_CAVE_LDR_PC)
        return -3;

    uint32_t want_target = (uint32_t)(uintptr_t)&cam_shs1_hook_asm | 1u;
    if (cur == FW29_SHS1_HOOK_PATCH &&
        cave[0] == FW29_VA_CAVE_LDR_PC &&
        cave[1] == want_target) {
        return 0;
    }

    uint32_t cpsr;
    __asm__ volatile (
        "mrs %0, cpsr\n"
        "cpsid i\n"
        : "=r"(cpsr) :: "memory"
    );
    cave[0] = FW29_VA_CAVE_LDR_PC;
    cave[1] = want_target;
    hook[0] = (uint16_t)(FW29_SHS1_HOOK_PATCH & 0xFFFFu);
    hook[1] = (uint16_t)(FW29_SHS1_HOOK_PATCH >> 16);
    FW29_DCACHE_CLEAN();
    FW29_ICACHE_INVAL();
    __asm__ volatile ("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    return 0;
}

static S5U_CODE int cam_api_set_shutter_synchro(uint32_t target_dhz)
{
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;

    uint8_t paired = (target_dhz & RELATIVE_FLAG) != 0u;
    uint16_t restore = 18000u;
    if (paired) {
        restore = RELATIVE_ANGLE(target_dhz);
        target_dhz &= RELATIVE_HZ_MASK;
        if (target_dhz < 240u || target_dhz > 25000u || restore > 36000u ||
            *(const volatile uint8_t *)(uintptr_t)0x08CC561Fu != 1u ||
            *(const volatile uint16_t *)(uintptr_t)0x08A9288Cu != 0x1001u ||
            rt->rec_active || *(const volatile uint8_t *)(uintptr_t)0x08A9D78Fu ||
            *(const volatile uint32_t *)(uintptr_t)FW29_VCL_STATE_ADDR == 3u)
            return -1;
    }
    if (target_dhz == 0u) {
        rt->synchro_enabled = 0u;
        __asm__ volatile ("" ::: "memory");
        rt->synchro_target_dhz = 0u;
        rt->osd_force_refresh = 1u;
        return 0;
    }
    if (target_dhz < 240u || target_dhz > 80000u)
        return -1; /* 24.0 Hz .. 8000.0 Hz safe range */

    int rc = cam_v11_install_shs1_hook();
    if (rc != 0)
        return rc;

    rt->synchro_target_dhz = target_dhz;
    __asm__ volatile ("" ::: "memory");
    rt->relative_angle = paired;
    rt->synchro_enabled = 1u;
    rt->osd_force_refresh = 1u;
    /* Paired calls only restore a sampled pre-edit angle on an Fn2 turn.
     * Legacy callers keep the original 180-degree recenter behaviour. */
    if (restore && *(const volatile uint8_t *)(uintptr_t)0x08CC561Fu == 1u)
        *(volatile uint16_t *)(uintptr_t)0x08CC5EEEu = restore;
    return 0;
}

/* --- API v1.2 CINELOOK Hardware Tone-Curve (ISP_FRONT 0x06595E24) + Chroma/Color (ISP_YC 0x06554816) --- */
#define FW29_FILM_MODE_ADDR       0x08CC185Au /* live Photo Style byte (0x09=Like709, 0x0A=V-Log, 0x0F=Cinelike D2) */
#define FW29_MODE_DIAL_ADDR       0x08CC1820u /* live shooting mode dial (0x12 = Creative Video) */
#define FW29_ISP_COMMIT_FLAG_ADDR 0x08C4F94Cu /* u16 pending Path-B commit pulse (ISP_FRONT) */
#define FW29_YC_DISPATCH_ADDR     0x08AA02A0u /* u32 pending Path-A full ISP_YC commit (2 = full YC) */
#define FW29_LOG_GAMMA_SHADOW     0x08AB3370u /* 30 u32 words -> MMIO 0x7B198170..0x7B1981E4 */
#define FW29_YC_CHROMA_SHADOW     0x08AB3898u /* 3 u32 words -> MMIO 0x7B19E028..0x7B19E030 (mat0, mat1, sat4) */
#define FW29_YC_SAT_LUMA_SHADOW   0x08AB3A4Cu /* 3 u32 words -> 16x4-bit sat-vs-luma + enable (0x08AB3A54) */

#define FW29_VA_FN_HOOK_ADDR      0x066BA2F2u /* BL 0x066B943C inside IS_FN_ACTION_ALLOWED(0xB2 = LCD VA) */
#define FW29_VA_FN_HOOK_STOCK     0xF8A3F7FFu /* ff f7 a3 f8 */
#define FW29_VA_FN_HOOK_PATCH     0xDF05F222u /* bl 0x070DD100 */
#define FW29_VA_FN_CAVE_ADDR      0x070DD100u
typedef uint32_t (*fn_va_fn_orig_t)(uint32_t r0, uint32_t style);
#define FW29_VA_FN_ORIG           ((fn_va_fn_orig_t)(uintptr_t)0x066B943Du)

#define FW29_VA_STYLE_HOOK_ADDR   0x066AE7C4u /* BL 0x066A07F4 inside View Assist applier (0x066AE6EC) */
#define FW29_VA_STYLE_HOOK_STOCK  0xF816F7F2u /* f2 f7 16 f8 */
#define FW29_VA_STYLE_HOOK_PATCH  0xDCACF22Eu /* bl 0x070DD120 */
#define FW29_VA_STYLE_CAVE_ADDR   0x070DD120u

#define FW29_ISP_FRONT_HOOK_ADDR  0x86595E24u
#define FW29_ISP_FRONT_HOOK_STOCK 0x4FF0E92Du /* push.w {r4, r5, r6, r7, r8, sb, sl, fp, lr} */
#define FW29_ISP_FRONT_HOOK_PATCH 0x998CF347u /* b.w 0x070DD140 */
#define FW29_ISP_FRONT_CAVE_ADDR  0x070DD140u

#define FW29_ISP_YC_HOOK_ADDR     0x86554816u
#define FW29_ISP_YC_HOOK_STOCK    0x011CF103u /* add.w r1, r3, #0x1c */
#define FW29_ISP_YC_HOOK_PATCH    0x9CA3F388u /* b.w 0x070DD160 */
#define FW29_ISP_YC_CAVE_ADDR     0x070DD160u

#define FW29_YC_BUILD_HOOK_ADDR   0x86514F72u /* right after 0x86514F20 stock matrix/sat/sat-luma builders */
#define FW29_YC_BUILD_HOOK_STOCK  0x7010F504u /* add.w r0, r4, #0x240 */
#define FW29_YC_BUILD_HOOK_PATCH  0x985DF3C8u /* b.w 0x070DD030 */
#define FW29_YC_BUILD_CAVE_ADDR   0x070DD030u

/* Stage 5: ISP_BACK 16-axis hardware colour engine hook @ 0x865147C0 (cave 0x070DD040).
 * Stock: bl 0x8650B5BC -> 0x86533AA4(r0 = slot_back + 0xE04) -> 0x7C194268..0x7C1943F8.
 * Proven live on both Live View (Port 1) and 10-bit 4:2:2 recorded MOV (Port 0). */
#define FW29_ISP_BACK_16AXIS_HOOK_ADDR  0x865147C0u
#define FW29_ISP_BACK_16AXIS_HOOK_STOCK 0xFEFCF7F6u /* bl 0x0650B5BC */
#define FW29_ISP_BACK_16AXIS_HOOK_PATCH 0xDC3EF3C8u /* bl 0x070DD040 */
#define FW29_ISP_BACK_16AXIS_CAVE_ADDR  0x070DD040u
typedef uint32_t (*fn_isp_back_16axis_t)(uint8_t *tbl);
#define FW29_ISP_BACK_16AXIS_ORIG       ((fn_isp_back_16axis_t)(uintptr_t)0x0650B5BDu)

/* Per-look nr=0 convergence hooks (3D-TDNR + 2x Sharpening + 3x 2D Spatial NR) */
#define FW29_NR_TDNR_HOOK_ADDR    0x86514FB4u
#define FW29_NR_TDNR_HOOK_STOCK   0x114CF8B4u
#define FW29_NR_TDNR_HOOK_PATCH   0x9824F3C8u /* b.w 0x070DD000 */
#define FW29_NR_TDNR_CAVE_ADDR    0x070DD000u

#define FW29_NR_SHARP1_HOOK_ADDR  0x8652DC02u
#define FW29_NR_SHARP1_HOOK_STOCK 0x000BF898u
#define FW29_NR_SHARP1_HOOK_PATCH 0x9A01F3AFu /* b.w 0x070DD008 */
#define FW29_NR_SHARP1_CAVE_ADDR  0x070DD008u

#define FW29_NR_SHARP2_HOOK_ADDR  0x867CD312u
#define FW29_NR_SHARP2_HOOK_STOCK 0x000BF899u
#define FW29_NR_SHARP2_HOOK_PATCH 0x9E7DF10Fu /* b.w 0x070DD010 */
#define FW29_NR_SHARP2_CAVE_ADDR  0x070DD010u

#define FW29_NR_2D1_HOOK_ADDR     0x86525850u
#define FW29_NR_2D1_HOOK_STOCK    0x0A250A18u
#define FW29_NR_2D1_HOOK_PATCH    0x9BE2F3B7u /* b.w 0x070DD018 */
#define FW29_NR_2D1_CAVE_ADDR     0x070DD018u

#define FW29_NR_2D2_HOOK_ADDR     0x867C94DAu
#define FW29_NR_2D2_HOOK_STOCK    0x800B0A03u
#define FW29_NR_2D2_HOOK_PATCH    0x9DA1F113u /* b.w 0x070DD020 */
#define FW29_NR_2D2_CAVE_ADDR     0x070DD020u

#define FW29_NR_2D3_HOOK_ADDR     0x86524ABAu
#define FW29_NR_2D3_HOOK_STOCK    0x0FFFF010u
#define FW29_NR_2D3_HOOK_PATCH    0x9AB5F3B8u /* b.w 0x070DD028 */
#define FW29_NR_2D3_CAVE_ADDR     0x070DD028u

#define S5U_V12_CINELOOK_ADDR     0x07EEDF00u /* Slot 0 @ 0x07EEDF00, Slots 1..3 @ -0x100..-0x300 (1 KiB total) */
#define S5U_V12_CINELOOK_SLOTS    4u
#define S5U_V12_CINELOOK_SLOT(s)  ((volatile s5p_cinelook_t *)(uintptr_t)(S5U_V12_CINELOOK_ADDR - (((uint32_t)(s) & 3u) << 8)))
_Static_assert(sizeof(s5p_cinelook_t) <= 256u, "s5p_cinelook_t must fit inside 256 B CineLook slot");

extern void cam_isp_front_hook_asm(void) __attribute__((visibility("hidden")));
extern void cam_isp_yc_hook_asm(void)    __attribute__((visibility("hidden")));
extern void cam_yc_build_hook_asm(void)  __attribute__((visibility("hidden")));
extern void cam_nr_tdnr_hook_asm(void)   __attribute__((visibility("hidden")));
extern void cam_nr_sharp1_hook_asm(void) __attribute__((visibility("hidden")));
extern void cam_nr_sharp2_hook_asm(void) __attribute__((visibility("hidden")));
extern void cam_nr_2d1_hook_asm(void)    __attribute__((visibility("hidden")));
extern void cam_nr_2d2_hook_asm(void)    __attribute__((visibility("hidden")));
extern void cam_nr_2d3_hook_asm(void)    __attribute__((visibility("hidden")));

static S5U_CODE int prepare_look_stages(int nr_off);
static S5U_CODE void commit_looks(void);
/* Unused aligned tail of the 256-byte ARIA page, outside the 216-byte look. */
#define COLOUR_STATE ((volatile colour_state_t *)(S5U_V12_CINELOOK_SLOT(0)+1))
#include "colour_engine.h"

S5U_CODE void cam_v12_isp_front_hook(void)
{
    uint8_t style = *(const volatile uint8_t *)(uintptr_t)FW29_FILM_MODE_ADDR;
    const grade_t *grade=grade_for(style);
    const volatile s5p_cinelook_t *cl = (style==10 || style==30) ? cam_v12_find_cinelook(style) :
                                        (grade ? &grade->look : NULL);
    apply_raw(grade, (volatile uint32_t *)0x08AB321Cu,
              (volatile uint32_t *)0x08AB33E8u, (const volatile uint16_t *)0x08AB3350u,
              (const volatile uint16_t *)0x08B443B8u);
    if (cl == NULL || !cl->apply_curve)
        return;
    volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)FW29_LOG_GAMMA_SHADOW;
    for (uint32_t i = 0u; i < 30u; ++i) {
        dst[i] = cl->curve_words[i];
    }
}

static S5U_CODE uint32_t cam_v12_va_fn_check(uint32_t r0, uint32_t style)
{
    if (cam_v12_find_cinelook((uint8_t)style) != NULL)
        return 1u;
    return FW29_VA_FN_ORIG(r0, style);
}

static S5U_CODE uint32_t cam_v12_va_style_check(uint32_t style)
{
    if (style == 0x0Au || style == 0x0Bu)
        return 1u;
    if (cam_v12_find_cinelook((uint8_t)style) != NULL)
        return 1u;
    return 0u;
}

#include "relative.h"
static S5U_CODE void apply_yc(int built)
{
    uint8_t style = *(const volatile uint8_t *)(uintptr_t)FW29_FILM_MODE_ADDR;
    const volatile s5p_cinelook_t *cl = cam_v12_find_cinelook(style);
    if (cl == NULL)
        return;
    if (built && cl->apply_chroma == 2u)
        relative_yc(cl, (volatile uint32_t *)(uintptr_t)FW29_YC_CHROMA_SHADOW);
    if (cl->apply_chroma == 1u) {
        volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)FW29_YC_CHROMA_SHADOW;
        uint32_t m0 = ((uint32_t)(uint16_t)cl->chroma_mat[0]) |
                      (((uint32_t)(uint16_t)cl->chroma_mat[1]) << 16);
        uint32_t m1 = ((uint32_t)(uint16_t)cl->chroma_mat[2]) |
                      (((uint32_t)(uint16_t)cl->chroma_mat[3]) << 16);
        uint32_t s4 = ((uint32_t)cl->chroma_sat[0]) |
                      (((uint32_t)cl->chroma_sat[1]) << 8) |
                      (((uint32_t)cl->chroma_sat[2]) << 16) |
                      (((uint32_t)cl->chroma_sat[3]) << 24);
        dst[0] = m0;
        dst[1] = m1;
        dst[2] = s4;
    }
    if (cl->apply_sat_luma) {
        volatile uint32_t *sl = (volatile uint32_t *)(uintptr_t)FW29_YC_SAT_LUMA_SHADOW;
        sl[0] = cl->sat_vs_luma[0];
        sl[1] = cl->sat_vs_luma[1];
        sl[2] = 1u;
    }
}

S5U_CODE void cam_v12_yc_built(void) { apply_yc(1); }
S5U_CODE void cam_v12_isp_yc_hook(void) { apply_yc(0); }

static S5U_CODE uint32_t cam_v12_isp_back_16axis_hook(uint8_t *tbl)
{
    uint8_t style = *(const volatile uint8_t *)(uintptr_t)FW29_FILM_MODE_ADDR;
    const volatile s5p_cinelook_t *cl = cam_v12_find_cinelook(style);
    return s5u_isp_back_16axis_apply(tbl, cl, FW29_ISP_BACK_16AXIS_ORIG);
}

static S5U_CODE int cam_v12_install_one_hook(
    int check_only, uint32_t hook_addr, uint32_t stock_u32, uint32_t patch_u32,
    uint32_t cave_addr, uint32_t target_thumb)
{
    volatile uint16_t *hook = (volatile uint16_t *)(uintptr_t)hook_addr;
    uint32_t cur = (uint32_t)hook[0] | ((uint32_t)hook[1] << 16);
    volatile uint32_t *cave = (volatile uint32_t *)(uintptr_t)cave_addr;
    if (cur != stock_u32 && cur != patch_u32)
        return -2;
    if (cave[0] != 0xFFFFFFFFu && cave[0] != FW29_VA_CAVE_LDR_PC)
        return -3;
    if (check_only) return 0;
    if (cur == patch_u32 && cave[0] == FW29_VA_CAVE_LDR_PC && cave[1] == target_thumb)
        return 0;

    uint32_t cpsr;
    __asm__ volatile ("mrs %0, cpsr\ncpsid i\n" : "=r"(cpsr) :: "memory");
    cave[0] = FW29_VA_CAVE_LDR_PC;
    cave[1] = target_thumb;
    hook[0] = (uint16_t)(patch_u32 & 0xFFFFu);
    hook[1] = (uint16_t)(patch_u32 >> 16);
    FW29_DCACHE_CLEAN();
    FW29_ICACHE_INVAL();
    __asm__ volatile ("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    return 0;
}

S5U_CODE uint32_t cam_v12_cinelook_nr_off(void)
{
    if (*(const volatile uint8_t *)(uintptr_t)FW29_MODE_DIAL_ADDR != 0x12u)
        return 0u;
    uint8_t style = *(const volatile uint8_t *)(uintptr_t)FW29_FILM_MODE_ADDR;
    const volatile s5p_cinelook_t *cl = cam_v12_find_cinelook(style);
    return (cl != NULL && cl->nr_off != 0u) ? 1u : 0u;
}

#include "look_stages.h"

static S5U_CODE void commit_looks(void)
{
    __asm__ volatile ("" ::: "memory");
    *(volatile uint16_t *)(uintptr_t)FW29_ISP_COMMIT_FLAG_ADDR = 0x0101u;
    *(volatile uint32_t *)(uintptr_t)0x08AA02A4u = 1u;
    *(volatile uint32_t *)(uintptr_t)FW29_YC_DISPATCH_ADDR = 2u;
}

#include "look_bank.h"
#define LIVE_PAGE ((volatile live_page_t *)(uintptr_t)0x07EEDC00u)
static S5U_CODE int live_standby(uint8_t style)
{
    return *(volatile uint8_t *)FW29_FILM_MODE_ADDR==style &&
           *(volatile uint8_t *)FW29_MODE_DIAL_ADDR==0x12u &&
           *(volatile uint8_t *)FW29_VA_MODE_ADDR!=2u &&
           *(volatile uint8_t *)0x08A9D78Fu==0 &&
           *(volatile uint32_t *)FW29_VCL_STATE_ADDR!=3u;
}
#define LIVE_STILL_READY(s) live_standby(s)
#include "live.h"

static S5U_CODE uint8_t cam_api_get_photo_style(void)
{
    return *(const volatile uint8_t *)(uintptr_t)FW29_FILM_MODE_ADDR;
}

struct fw29_osd_surface {
    uint32_t _pad0[2];
    uint8_t *fb;     /* +0x08: 8-bit CLUT framebuffer */
    uint32_t _pad1[2];
    uint16_t width;  /* +0x14 */
    uint16_t height; /* +0x16 */
    uint32_t pitch;  /* +0x18 */
};

typedef void (*fn_osd_get_pp_t)(uint32_t display_idx, uint32_t pp_idx, struct fw29_osd_surface **out);
typedef void (*fn_osd_dirty_t)(uint32_t dirty, uint32_t plane);
#define FW29_OSD_GET_PP    ((fn_osd_get_pp_t)(uintptr_t)0x0728A365u)
#define FW29_OSD_DIRTY     ((fn_osd_dirty_t)(uintptr_t)0x07289993u)
#define FW29_OSD_POOL_BASE     0x8D280800u
#define FW29_OSD_POOL_END      0x8D400800u
#define FW29_OSD_SLOT_SIZE     0x00030000u
#define FW29_UIST_ADDR         0x08A9288Cu /* 0x1001 == Live View */

/* Synchronous s5_osd_mark_dirty tail hook @ 0x072899A6 -> 0x070DD1A0 cave.
 * Paints plugins synchronously right before Panasonic commits the dirty byte,
 * eliminating all flicker even during 60 fps focus-bar / live-view redraws. */
#define FW29_OSD_HOOK_ADDR     0x072899A6u
#define FW29_OSD_HOOK_STOCK    0x47705450u /* strb r0, [r2, r1]; bx lr */
#define FW29_OSD_HOOK_PATCH    0xBBFBF653u /* b.w 0x070DD1A0 */
#define FW29_OSD_CAVE_ADDR     0x070DD1A0u /* 8 B trampoline inside 0x070DD000..0x070DD1FF 0xFF cave */

extern void cam_osd_dirty_hook_asm(void) __attribute__((visibility("hidden")));

static S5U_CODE int cam_osd_surface_ok(const struct fw29_osd_surface *s)
{
    if (s == NULL || s->fb == NULL)
        return 0;
    uint32_t fba = (uint32_t)(uintptr_t)s->fb;
    if (fba < FW29_OSD_POOL_BASE || fba > FW29_OSD_POOL_END)
        return 0;
    uint32_t off = fba - FW29_OSD_POOL_BASE;
    uint32_t q = s5u_udiv32(off, FW29_OSD_SLOT_SIZE);
    if (q * FW29_OSD_SLOT_SIZE != off)
        return 0;
    return (s->width == 512u && s->height == 384u && s->pitch == 512u) ? 1 : 0;
}

static S5U_CODE void cam_v11_paint_osd_now(struct s5u_mutable_region *mem, uint8_t is_recording)
{
    s5p_host_t *host = &mem->plugin_host.b.host;
    uint16_t uist = *(const volatile uint16_t *)(uintptr_t)FW29_UIST_ADDR;
    uint8_t va_mode = *(const volatile uint8_t *)(uintptr_t)FW29_VA_MODE_ADDR;
    if (uist != 0x1001u || va_mode == 2u)
        return;
    struct fw29_osd_surface *s0 = NULL;
    struct fw29_osd_surface *s1 = NULL;
    FW29_OSD_GET_PP(0u, 0u, &s0);
    FW29_OSD_GET_PP(0u, 1u, &s1);
    if (!cam_osd_surface_ok(s0) || !cam_osd_surface_ok(s1) || s0->fb == s1->fb)
        return;
    s5p_clip_info_t info;
    cam_api_get_clip_info(&info);
    info.is_recording = is_recording ? 1u : 0u;
    /* One snapshot for both ping-pong surfaces. Unknown outputs use LCD layout. */
    /* Match the native OSD predicate at 0x872899C2, including mode 12. */
    uint32_t mode = *(const volatile uint32_t *)(uintptr_t)0x0B14BFC8u;
    uint8_t flags = (mode == 1u || mode == 12u) ? S5P_OSD_EVF : 0u;
    if (*(const volatile uint8_t *)(uintptr_t)FW29_MODE_DIAL_ADDR == 0x12u)
        flags |= S5P_OSD_METRICS;
    uint32_t lines = *(const volatile uint32_t *)(uintptr_t)0x08B442FCu;
    uint32_t h = *(const volatile uint16_t *)(uintptr_t)0x08B44218u;
    uint32_t khz = *(const volatile uint32_t *)(uintptr_t)0x08B44238u;
    uint32_t us = 0u;
    if (lines && lines <= 65535u && h && khz >= 10000u && khz <= 200000u) {
        uint32_t ticks = lines * h;
        uint32_t ms = s5u_udiv32(ticks, khz);
        if (ms < 1000u)
            us = ms * 1000u + s5u_udiv32((ticks - ms * khz) * 1000u + khz/2u, khz);
    }
    s5p_osd_metrics_t frame = {
        {s0->fb, 512u, 384u, 512u, 1u, flags}, cam_live_iso(), us
    };
    s5p_dispatch_osd_paint(host, &frame.surface, &info);
    frame.surface.fb = s1->fb;
    frame.surface.reserved |= S5P_OSD_SECOND;
    s5p_dispatch_osd_paint(host, &frame.surface, &info);
}

static S5U_CODE void s5u_start_worker_task(struct s5u_mutable_region *mem);

S5U_CODE void cam_v11_osd_dirty_hook(uint32_t dirty, uint32_t plane)
{
    if (dirty == 0u || plane != 0u)
        return;
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;
    int needs_worker = (rt->worker_tid > 0);
    if ((!rt->osd_has_painters && !needs_worker) || rt->osd_in_hook)
        return;
    rt->osd_in_hook = 1u;
    /* Self-healing worker watchdog: if stock Panasonic deleted our dynamic TID
     * during a video-mode or USB transition, recreate s5u_worker_task cleanly in standby. */
    if (!rt->rec_active && !rt->sidecar_open && rt->worker_tid > 0) {
        void *const volatile *tcb_tbl = (void *const volatile *)(uintptr_t)FW29_RTOS_TCB_TBL;
        if (tcb_tbl[rt->worker_tid - 1] == NULL) {
            if (COLOUR_STATE->bank) {
                ++LIVE_PAGE->epoch;
                LIVE_PAGE->ready = 0u;
            }
            s5u_start_worker_task(mem);
        }
    }
    if (rt->osd_has_painters) {
        cam_v11_paint_osd_now(mem, rt->rec_active);
    }
    rt->osd_in_hook = 0u;
}

static S5U_CODE void cam_v11_install_osd_hook(struct s5u_rt_state *rt)
{
    if (rt->osd_hook_installed)
        return;
    volatile uint16_t *hook = (volatile uint16_t *)(uintptr_t)FW29_OSD_HOOK_ADDR;
    uint32_t cur = (uint32_t)hook[0] | ((uint32_t)hook[1] << 16);
    volatile uint32_t *cave = (volatile uint32_t *)(uintptr_t)FW29_OSD_CAVE_ADDR;
    if (cur != FW29_OSD_HOOK_STOCK && cur != FW29_OSD_HOOK_PATCH)
        return;
    if (cave[0] != 0xFFFFFFFFu && cave[0] != FW29_VA_CAVE_LDR_PC)
        return;

    uint32_t want_target = (uint32_t)(uintptr_t)&cam_osd_dirty_hook_asm | 1u;
    if (cur == FW29_OSD_HOOK_PATCH &&
        cave[0] == FW29_VA_CAVE_LDR_PC &&
        cave[1] == want_target) {
        rt->osd_hook_installed = 1u;
        return;
    }

    uint32_t cpsr;
    __asm__ volatile (
        "mrs %0, cpsr\n"
        "cpsid i\n"
        : "=r"(cpsr) :: "memory"
    );
    cave[0] = FW29_VA_CAVE_LDR_PC;
    cave[1] = want_target;
    hook[0] = (uint16_t)(FW29_OSD_HOOK_PATCH & 0xFFFFu);
    hook[1] = (uint16_t)(FW29_OSD_HOOK_PATCH >> 16);
    FW29_DCACHE_CLEAN();
    FW29_ICACHE_INVAL();
    __asm__ volatile ("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    rt->osd_hook_installed = 1u;
}

static S5U_CODE void cam_v11_maybe_paint_osd(struct s5u_mutable_region *mem, uint8_t is_recording)
{
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;
    if (!rt->osd_has_painters)
        return;
    if (!rt->osd_hook_installed) {
        cam_v11_install_osd_hook(rt);
    }
    if (rt->osd_hook_installed) {
        /* Hook synchronously paints on every Panasonic GUI redraw; worker only
         * nudges FW29_OSD_DIRTY when a plugin changed state or at 2 Hz keepalive. */
        if (rt->osd_force_refresh != 0u || (rt->worker_ticks & 31u) == 0u) {
            rt->osd_force_refresh = 0u;
            uint16_t uist = *(const volatile uint16_t *)(uintptr_t)0x08A9288Cu; /* FW29_UIST_ADDR */
            uint8_t va_mode = *(const volatile uint8_t *)(uintptr_t)FW29_VA_MODE_ADDR;
            if (uist == 0x1001u && va_mode != 2u) {
                FW29_OSD_DIRTY(1u, 0u);
            }
        }
        return;
    }
    cam_v11_paint_osd_now(mem, is_recording);
    FW29_OSD_DIRTY(1u, 0u);
}
#endif /* S5U_STAGE2 */

/* Dedicated low-priority (pri=222) 50 Hz RTOS worker task.
 * Runs in genuine RTOS task context (safe for CFS IPC, zero stock-code patching,
 * never preempts video encoding/IBIS/UI). Exits cleanly if rt->worker_stop != 0. */
static S5U_CODE void s5u_worker_task(uint32_t arg)
{
    (void)arg;
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;
    struct s5u_mutable_region *mem_nc =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_UNCACHED;
    struct s5u_rt_state *rt = &mem->plugin_host.b.rt;

    uint32_t max_vcl = 0u;
    uint32_t max_r8  = 0u;
    uint32_t max_rf  = 0u;
    while (!rt->worker_stop) {
        uint32_t vcl = *(const volatile uint32_t *)(uintptr_t)FW29_VCL_STATE_ADDR;
        uint32_t r8  = *(const volatile uint8_t  *)(uintptr_t)0x08A9D78Fu;
        uint32_t rf  = *(const volatile uint16_t *)(uintptr_t)0x08AF70D8u;
        if (vcl > max_vcl && vcl < 256u) max_vcl = vcl;
        if (r8  > max_r8)  max_r8  = r8;
        if (rf  > max_rf)  max_rf  = rf;
        uint8_t rec = (r8 != 0u || vcl == 3u) ? 1u : 0u;
        if (rec && (mem_nc->mailbox.v3.last_error == 0 ||
                    (((uint32_t)mem_nc->mailbox.v3.last_error & 0xF0000000u) == 0xA0000000u))) {
            mem_nc->mailbox.v3.last_error = (int32_t)0xB0000001u;
        }
        /* Snapshot once in standby, so the first delayed close after reboot
         * cannot claim the previous shoot's last clip. No per-frame card I/O. */
        if (!rec && rt->worker_ticks == 50u && !rt->sidecar_seq) {
            (void)cam_find_latest_clip_sidecar(mem, (uint8_t)mem->mailbox.v3.active_drive,
                                               rt->last_clip_path, sizeof(rt->last_clip_path));
        }
        s5u_worker_step(mem, rec);
#ifdef S5U_STAGE2
        if (COLOUR_STATE->bank) {
            uint8_t style=cam_api_get_photo_style();
            live_tick(LIVE_PAGE,style,!rec && live_standby(style));
        }
        cam_v11_maybe_paint_osd(mem, rec);
#endif
        if (mem_nc->mailbox.v3.last_error == 0 ||
            (((uint32_t)mem_nc->mailbox.v3.last_error & 0xF0000000u) == 0xA0000000u)) {
            mem_nc->mailbox.v3.last_error = (int32_t)(
                0xA0000000u | ((max_vcl & 0xFFu) << 16) | ((max_r8 & 0xFFu) << 8) | (max_rf & 0xFFu));
        }
        mem_nc->mailbox.v3.reserved[1] = rt->worker_ticks;
        mem_nc->mailbox.v3.reserved[2] = (uint32_t)rt->sidecar_seq;
        (void)FW29_DLY_TSK(FW29_WORKER_POLL_MS);
    }

    if (rt->rec_active) {
        s5u_worker_step(mem, 0u);
        mem_nc->mailbox.v3.reserved[1] = rt->worker_ticks;
        mem_nc->mailbox.v3.reserved[2] = (uint32_t)rt->sidecar_seq;
    }
}

static S5U_CODE int s5u_host_needs_worker(const s5p_host_t *host)
{
#ifdef S5U_STAGE2
    if (COLOUR_STATE->bank) return 1;
#endif
    for (uint8_t i = 0u; i < host->plugin_count; ++i) {
        const s5p_hooks_t *h = &host->plugins[i].hooks;
        if (h->on_rec_start != NULL || h->on_rec_frame != NULL ||
            h->on_rec_stop != NULL || h->on_standby_tick != NULL ||
            h->on_osd_paint != NULL) {
            return 1;
        }
    }
    return 0;
}

static S5U_CODE void s5u_start_worker_task(struct s5u_mutable_region *mem)
{
    const s5p_host_t *host = &mem->plugin_host.b.host;
    if (!s5u_host_needs_worker(host))
        return;

    uint32_t max_tid = *(const volatile uint32_t *)(uintptr_t)FW29_RTOS_MAX_TID;
    if (max_tid < 16u || max_tid > 2048u)
        return;

    void *const volatile *tcb_tbl = (void *const volatile *)(uintptr_t)FW29_RTOS_TCB_TBL;
    uint32_t my_entry = (uint32_t)(uintptr_t)&s5u_worker_task;
    int32_t tid = 0;
    uint32_t free_tids = 0u;

    /* Scan upward (1..max_tid) for free dynamic TIDs (288..290).
     * Prefer the middle free TID (289) when >= 2 free slots exist, leaving both
     * 288 (stock mode-switch dynamic task) and 290 (stock teardown task) untouched. */
    int32_t second_tid = 0;
    for (int32_t cand = 1; cand <= (int32_t)max_tid; ++cand) {
        uint32_t tva = (uint32_t)(uintptr_t)tcb_tbl[cand - 1];
        if (tva == 0u) {
            free_tids++;
            if (tid == 0) tid = cand;
            else if (second_tid == 0) second_tid = cand;
            continue;
        }
        if (tva >= 0x06000000u && tva < 0x40000000u && (tva & 3u) == 0u) {
            const volatile uint32_t *tcb = (const volatile uint32_t *)(uintptr_t)tva;
            if (tcb[0xD8u / 4u] == my_entry) {
                /* Already created: if dormant (tskstat == 0x10), restart it; else already running. */
                if (tcb[0xECu / 4u] == 0x10u) {
                    if (FW29_STA_TSK(cand, 0u) == 0) {
                        mem->plugin_host.b.rt.worker_tid = cand;
                        mem->mailbox.v3.reserved[0] = (uint32_t)cand;
                    }
                } else {
                    mem->plugin_host.b.rt.worker_tid = cand;
                    mem->mailbox.v3.reserved[0] = (uint32_t)cand;
                }
                return;
            }
        }
    }

    /* Preserve at least 1 spare stock TID; pick middle slot (289) when 3 are free. */
    if (tid == 0 || free_tids < 2u)
        return;
    if (free_tids >= 3u && second_tid != 0)
        tid = second_tid;

    fw29_ctsk_t ctsk;
    ctsk.tskatr  = 0u; /* TA_HLNG (dormant until sta_tsk) */
    ctsk.exinf   = 0u;
    ctsk.task    = (void *)(uintptr_t)my_entry;
    ctsk.itskpri = FW29_WORKER_PRI;
    ctsk.stksz   = S5U_WORKER_STACK_SIZE;
    ctsk.stk     = (void *)(uintptr_t)S5U_WORKER_STACK_ADDR;

    if (FW29_CRE_TSK(tid, &ctsk) != 0)
        return;
    if (FW29_STA_TSK(tid, 0u) != 0)
        return;

    mem->plugin_host.b.rt.worker_tid = tid;
    mem->mailbox.v3.reserved[0] = (uint32_t)tid;
}

S5U_CODE uint32_t s5u_entry(uint32_t loaded_slot)
{
    struct s5u_mutable_region *mem =
        (struct s5u_mutable_region *)(uintptr_t)S5U_MUTABLE_CACHED;

    s5p_host_api_t api = {
        .abi_ver             = S5P_ABI_VER,
        .camera_id           = S5P_CAM_DC_S5_FW29,
        .slot_drive          = (loaded_slot == 2u) ? (uint8_t)'B' : (uint8_t)'A',
#ifdef S5U_STAGE2
        .api_minor           = COLOUR_MINOR,
#else
        .api_minor           = S5P_API_MINOR_V10,
#endif
        .cfg_read_int        = cam_api_cfg_read_int,
        .sidecar_open        = cam_api_sidecar_open,
        .sidecar_write_async = cam_api_sidecar_write,
        .sidecar_close       = cam_api_sidecar_close,
        .get_clip_info       = cam_api_get_clip_info,
        .get_imu_sample      = cam_api_get_imu_sample,
#ifdef S5U_STAGE2
        .get_lens_info       = cam_api_get_lens_v11,
#else
        .get_lens_info       = cam_api_get_lens_unwired,
#endif
        .hw_wfm_set          = cam_api_hw_wfm_unwired,
        .hw_lut_load         = cam_api_hw_lut_load,
        .focus_step          = cam_api_focus_step_unwired,
        .get_view_assist     = cam_api_get_view_assist,
        .set_view_assist     = cam_api_set_view_assist,
#ifdef S5U_STAGE2
        .set_dual_iso        = cam_api_set_dual_iso,
        .get_dual_iso        = cam_api_get_dual_iso,
        .get_system_health   = cam_api_get_system_health,
        .get_audio_levels    = cam_api_get_audio_levels,
        .set_shutter_synchro = cam_api_set_shutter_synchro,
        .get_exposure_info   = cam_api_get_exposure_info,
        .set_cinelook        = NULL, /* granted only during ARIA init */
        .get_photo_style     = cam_api_get_photo_style,
#else
        .set_dual_iso        = NULL,
        .get_dual_iso        = NULL,
        .get_system_health   = NULL,
        .get_audio_levels    = NULL,
        .set_shutter_synchro = NULL,
        .get_exposure_info   = NULL,
        .set_cinelook        = NULL,
        .get_photo_style     = NULL,
#endif
    };

    s5p_platform_t plat = {
        .read_file   = cam_cfs_read_file,
        .cache_sync  = cam_cache_sync,
        .invoke_init = NULL,
        .ctx         = NULL,
    };

#ifdef S5U_STAGE2
    COLOUR_STATE->preview = NULL;
    COLOUR_STATE->validate = NULL;
    COLOUR_STATE->bank = NULL;
    for (unsigned i=0;i<sizeof(live_page_t);++i)
        ((volatile uint8_t *)LIVE_PAGE)[i]=0;
    COLOUR_STATE->raw_active = 0;
    /* Zero CINELOOK state slot before plugin init so hooks always start pass-through. */
    for (uint32_t s = 0u; s < S5U_V12_CINELOOK_SLOTS; ++s) {
        S5U_V12_CINELOOK_SLOT(s)->enable = 0u;
        S5U_V12_CINELOOK_SLOT(s)->pad_16axis[0] = 0u;
        S5U_V12_CINELOOK_SLOT(s)->apply_16axis = 0u;
        S5U_V12_CINELOOK_SLOT(s)->apply_luma16 = 0u;
    }
    uint32_t arena_base = S5U_STAGE2_ARENA_BASE;
    uint32_t arena_size = S5U_STAGE2_ARENA_SIZE;
    uint32_t sd_scratch_cap = S5U_SD_SCRATCH_CAP - S5U_STAGE2_CFG_BUF_CAP;
#else
    uint32_t arena_base = S5P_ARENA_BASE_ADDR;
    uint32_t arena_size = S5U_USABLE_ARENA_SIZE;
    uint32_t sd_scratch_cap = S5U_SD_SCRATCH_CAP;
#endif

    /* Pass uncached alias (0x87F00000) for SD DMA scratch so FW29_SD_READ bytes
     * are immediately visible to s5p_host_load_image without stale D-cache lines. */
    uint32_t rc = s5u_boot_plugin_host(
        mem,
        loaded_slot,
        (uint8_t *)(uintptr_t)arena_base,
        arena_size,
        arena_base,
        (uint8_t *)(uintptr_t)(S5U_SD_SCRATCH_ADDR | 0x80000000u),
        sd_scratch_cap,
        &api,
        &plat);

#ifdef S5U_STAGE2
    mem->mailbox.v3.v3_schema_id = S5U_SCHEMA_ID_V11;
    for (uint8_t i = 0u; i < mem->plugin_host.b.host.plugin_count; ++i) {
        if (mem->plugin_host.b.host.plugins[i].hooks.on_osd_paint != NULL) {
            mem->plugin_host.b.rt.osd_has_painters = 1u;
            break;
        }
    }
    /* Pre-install synchronous OSD dirty hook and SHS1 hook right at boot (with
     * synchro_enabled == 0 pass-through) so runtime dial/GUI callbacks never execute
     * code patches or cache flushes from inside the GUI task hook. */
    if (mem->plugin_host.b.rt.osd_has_painters ||
        s5u_host_needs_worker(&mem->plugin_host.b.host)) {
        cam_v11_install_osd_hook(&mem->plugin_host.b.rt);
    }
    if ((mem->plugin_host.b.host.claimed_caps & S5P_CAP_SHUTTER_TG) != 0u) {
        (void)cam_v11_install_shs1_hook();
    }
    // Look installation is checked by the setter. A second unconditional
    // pass here could modify stock slots or hide a failed initialization.
#endif

    if (rc == 0u) {
        s5u_start_worker_task(mem);
    }
    FW29_DCACHE_CLEAN();
    return rc;
}

#endif
