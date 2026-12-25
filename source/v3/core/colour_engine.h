/* Included by the camera core and by the offline harness with synthetic shadow RAM. */
#include "../plugins/colour.h"
typedef struct {
    style_bank_t *bank;
    const grade_t *preview;
    int (*validate)(const grade_t *, uint8_t);
    uint32_t raw_active;
    uint32_t saved_styles;
    uint8_t drive, save_uncertain;
} colour_state_t;
_Static_assert(sizeof(s5p_cinelook_t)+sizeof(colour_state_t)<=256, "slot 0 tail");

/* Native IDs: 15 standard styles (incl. V-Log 10) + My Photo Style 1..4 (30..33). HLG (11) excluded. */
static const S5U_CONST uint8_t style_ids[STYLE_COUNT]={0,1,2,3,4,13,9,5,6,14,15,16,29,28,10,30,31,32,33};

static S5U_CODE int aria_owns(uint8_t style)
{
    const volatile s5p_cinelook_t *aria=S5U_V12_CINELOOK_SLOT(0);
    return __atomic_load_n(&aria->enable,__ATOMIC_ACQUIRE) && aria->target_style==style;
}

static S5U_CODE const grade_t *grade_for(uint8_t style)
{
    const style_bank_t *bank=__atomic_load_n(&COLOUR_STATE->bank,__ATOMIC_ACQUIRE);
    if (bank && !aria_owns(style)) {
        const grade_t *live=__atomic_load_n(&COLOUR_STATE->preview,__ATOMIC_ACQUIRE);
        if (live && live->look.target_style==style) return live->look.enable ? live : NULL;
        for (unsigned i=0; i<STYLE_COUNT; ++i)
            if (style_ids[i]==style && (bank->valid & (1u<<i)))
                return &bank->grade[i];
    }
    return NULL;
}

static S5U_CODE const volatile s5p_cinelook_t *cam_v12_find_cinelook(uint8_t style)
{
    if (aria_owns(style)) {
        const volatile s5p_cinelook_t *aria=S5U_V12_CINELOOK_SLOT(0);
        if (style==10) return aria;
#ifdef S5U_CAMERA
        if (style==30 && *(const volatile uint8_t *)(uintptr_t)0x08CC1864u==10u) return aria;
#else
        if (style==30) return aria;
#endif
        return NULL;
    }
    const grade_t *g=grade_for(style);
    return g ? &g->look : NULL;
}

#include "look_save.h"

/* One synchronous import during plugin initialization. Nothing becomes
 * visible to a running hook until all files and hook preflight have finished. */
S5U_CODE int s5u_register_bank(colour_init_t *init, uint8_t drive)
{
    style_bank_t *bank=init->bank;
    if (!bank || !init->valid || COLOUR_STATE->bank ||
        (drive!='A' && drive!='B')) return S5P_ERR_INIT_FAIL;
    bank->valid=bank->rejected=0;
    uint8_t *buf=(uint8_t *)(uintptr_t)S5U_STAGE2_CFG_BUF_ADDR;
    char path[]="A:\\S5PLUG\\BAYER00.BIN";
    path[0]=(char)drive;
    for (unsigned i=0; i<STYLE_COUNT; ++i) {
        uint8_t id=style_ids[i];
        path[15]=(char)('0'+id/10);
        path[16]=(char)('0'+id%10);
        uint32_t len=0;
        int rc=cam_cfs_read_file(path,buf,sizeof(grade_t),&len,NULL);
        if (rc==S5P_ERR_NO_FILE) continue;
        if (rc && rc!=S5P_ERR_BAD_SIZE) return rc;
        grade_t *g=&bank->grade[i];
        if (!rc && len==sizeof(*g)) {
            uint8_t *dst=(uint8_t *)g;
            for (unsigned j=0; j<sizeof(*g); ++j) dst[j]=buf[j];
            if (g->crc==s5p_crc32(dst,offsetof(grade_t,crc)) && init->valid(g,id)) {
                bank->valid|=1u<<i;
                continue;
            }
        }
        bank->rejected|=1u<<i;
    }

    COLOUR_STATE->drive=drive;
    COLOUR_STATE->saved_styles=0;
    COLOUR_STATE->save_uncertain=0;
    COLOUR_STATE->validate=init->valid;
    for (unsigned i=0;i<STYLE_COUNT;++i) {
        save_head_t head;
        scan_saves(style_ids[i],&bank->grade[i],&head);
        if (head.generation) {
            COLOUR_STATE->saved_styles|=1u<<i;
            bank->valid|=1u<<i;
            bank->rejected&=~(1u<<i);
        }
    }
    if (prepare_look_stages(1)) return S5P_ERR_INIT_FAIL;
    __atomic_store_n(&COLOUR_STATE->bank,bank,__ATOMIC_RELEASE);
    commit_looks();
    return S5P_OK;
}

/* Match WB1 to the reference triple. Ambiguous colour gains cannot
 * distinguish red from blue. In that case only a shared curve is safe. */
static S5U_CODE int phase_roles(const volatile uint16_t *wb,
                                const volatile uint16_t *ref, uint8_t role[4])
{
    uint16_t r=ref[0],g=ref[1],b=ref[2];
    if (!r || !g || !b || r==b || r==g || g==b) return 0;
    for (unsigned i=0; i<4; ++i) {
        uint16_t v=wb[i];
        if (v!=r && v!=g && v!=b) return 0;
        role[i]=v==r ? 0 : v==g ? 1 : 2;
    }
    return role[0]+role[3]==2 && role[1]+role[2]==2 &&
           ((role[0]==1)!=(role[1]==1));
}

/* Pure integer unsigned division (zero libgcc dependency on bare-metal ARMv7). */
static S5U_CODE uint32_t raw_udiv32(uint32_t num, uint32_t den)
{
    if (!den) return 0u;
    uint32_t q = 0u, r = 0u;
    for (int i = 31; i >= 0; --i) {
        r = (r << 1) | ((num >> i) & 1u);
        if (r >= den) { r -= den; q |= (1u << i); }
    }
    return q;
}

/* Re-evaluate a WB-normalized 48-seg Emulsion curve in pre-WB raw space:
 *   dy_raw(dx_raw) = (1 / w) * dy_norm(dx_raw * w),  where w = wb_c / wb_g.
 * Keeps neutral highlight shoulders and split-tone crossovers invariant across Kelvin.
 * Zero stack arrays: advances monotonically through src_words[24] and streams pairs to dst. */
static S5U_CODE void write_wb_scaled_rises(volatile uint32_t *dst,
        const uint32_t src_words[24], uint32_t wb_c, uint32_t wb_g, uint32_t last_seg)
{
    /* Keep wb_c, wb_g <= 4096 so intermediate products never overflow uint32_t. */
    while (wb_c > 4096u || wb_g > 4096u) { wb_c >>= 1; wb_g >>= 1; }
    if (!wb_c || !wb_g) {
        for (unsigned j = 0; j < 24; ++j) *dst++ = src_words[j];
        return;
    }

    uint32_t is14 = (src_words[0] == 0x00800080u) ? 1u : 0u;
    uint32_t ob = is14 ? 512u : 128u;
    uint32_t sh = is14 ? 2u : 0u;
    uint32_t x_raw = 0u, prev_y = 0u;
    uint32_t seg = 0u, seg_x = 0u, seg_y = 0u;
    uint16_t even_r = 0u;

    for (unsigned k = 0; k < 48; ++k) {
        uint32_t wk = ((k < 16u) ? 32u : (k < 32u) ? 64u : (k < 40u) ? 128u : 256u) << sh;
        x_raw += wk;
        uint32_t y_raw;
        if (x_raw <= ob) {
            y_raw = x_raw; /* Optical Black locked bit-exact 1:1 */
        } else {
            uint32_t dx_norm = raw_udiv32((x_raw - ob) * wb_c + (wb_g >> 1), wb_g);
            uint32_t x_norm = ob + dx_norm;

            /* Advance monotonic segment pointer until x_norm lies in [seg_x, seg_x + seg_w) */
            while (seg < last_seg) {
                uint32_t sw = ((seg < 16u) ? 32u : (seg < 32u) ? 64u : (seg < 40u) ? 128u : 256u) << sh;
                if (x_norm < seg_x + sw) break;
                uint32_t pw = src_words[seg >> 1];
                uint32_t sr = (seg & 1u) ? (pw >> 16) : (pw & 0xFFFFu);
                seg_x += sw;
                seg_y += sr;
                seg++;
            }
            uint32_t pw = src_words[seg >> 1];
            uint32_t sr = (seg & 1u) ? (pw >> 16) : (pw & 0xFFFFu);
            uint32_t se = ((seg < 16u) ? 5u : (seg < 32u) ? 6u : (seg < 40u) ? 7u : 8u) + sh;
            uint32_t rem = x_norm - seg_x;
            if (rem > 65535u) rem = 65535u;
            uint32_t y_norm = seg_y + ((rem * sr + (1u << (se - 1u))) >> se);
            if (y_norm > 65535u) y_norm = 65535u;

            if (y_norm <= ob) {
                y_raw = y_norm;
            } else {
                uint32_t dy_raw = raw_udiv32((y_norm - ob) * wb_g + (wb_c >> 1), wb_c);
                y_raw = ob + dy_raw;
            }
        }
        if (y_raw < prev_y) y_raw = prev_y;
        uint32_t diff = y_raw - prev_y;
        if (diff > 65535u) { diff = 65535u; y_raw = prev_y + 65535u; }
        prev_y = y_raw;
        if (!(k & 1u)) {
            even_r = (uint16_t)diff;
        } else {
            *dst++ = (uint32_t)even_r | (diff << 16);
        }
    }
}

static S5U_CODE void apply_raw(const grade_t *grade,
        volatile uint32_t *skip, volatile uint32_t *dst,
        const volatile uint16_t *wb, const volatile uint16_t *ref)
{
    uint8_t role[4];
    int has_phase;
    if (!grade || !grade->look.pad_16axis[0]) goto bypass;
    has_phase = phase_roles(wb,ref,role);
    if (!has_phase) {
        if (grade->look.pad_16axis[1]) goto bypass;
        for (unsigned j=0; j<24; ++j)
            if (grade->rises[0][j]!=grade->rises[1][j] ||
                grade->rises[2][j]!=grade->rises[1][j]) goto bypass;
        for (unsigned i=0;i<4;++i) role[i]=1;
    }
    uint8_t wb_lock = grade->look.pad_16axis[1];
    uint32_t wb_g = ref[1];
    int is14 = grade->rises[0][0] == 0x00800080u;
    /* E20: for compressed 14-bit shoulders, extend ALL FOUR Bayer planes
     * (R, Gr, Gb, B) symmetrically using each channel's own last real
     * shoulder slope (seg 45). Eliminates 3.1.1's green cast without
     * clamping non-clipped highlights above 16,384. */
    uint32_t last_seg = 47u;
    if (is14 && wb_lock) {
        last_seg = 45u;
        for (unsigned c=0; c<3; ++c) {
            if ((grade->rises[c][22] >> 16) + 1u >= (grade->rises[c][23] & 0xFFFFu)) {
                last_seg = 47u;
                break;
            }
        }
    }
    for (unsigned i=0;i<4;++i) {
        for (unsigned j=0;j<12;++j)
            *dst++ = is14
                ? (j<4 ? 0x07070707u : j<8 ? 0x08080808u : j<10 ? 0x09090909u : 0x0A0A0A0Au)
                : (j<4 ? 0x05050505u : j<8 ? 0x06060606u : j<10 ? 0x07070707u : 0x08080808u);
        uint8_t r = role[i];
        if (wb_lock && r != 1u && ref[r] != wb_g) {
            write_wb_scaled_rises(dst, grade->rises[r], ref[r], wb_g, last_seg);
            dst += 24;
        } else {
            for (unsigned j=0;j<23;++j) *dst++=grade->rises[r][j];
            if (last_seg == 45u) {
                uint32_t r45 = grade->rises[r][22] >> 16;
                *dst++ = r45 | (r45 << 16);
            } else {
                *dst++ = grade->rises[r][23];
            }
        }
    }
    COLOUR_STATE->raw_active=1;
    *skip &= ~8u;
    return;
bypass:
    if (COLOUR_STATE->raw_active) {
        *skip |= 8u;
        COLOUR_STATE->raw_active=0;
    }
}
