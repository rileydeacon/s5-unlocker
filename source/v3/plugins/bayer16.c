/* Independent, immutable grades. The core supplies all camera I/O. */
#include "colour.h"

static int valid_grade(const grade_t *g, uint8_t style)
{
    const s5p_cinelook_t *c = &g->look;
    int wide = g->magic == 0x34473642u;
    int single = g->magic == 0x35473642u;
    int density = single || wide || g->magic == 0x33473642u;
    int relative = density || g->magic == 0x32473642u;
    unsigned mode = relative ? 2u : 1u;
    if ((!relative && g->magic != B16_MAGIC) || style == 11 ||
        c->target_style != style || c->enable != 1 || c->slot_idx ||
        c->mon_lut != 255 || c->nr_off > 1 || c->apply_luma16 != (single ? 4u : wide ? 3u : density ? 2u : 0u) ||
        c->pad_16axis[1] > 1 || c->pad_16axis[0] > 1 ||
        (c->pad_16axis[1] && !c->pad_16axis[0]) ||
        c->apply_curve > 1 || (c->apply_chroma && c->apply_chroma != mode) ||
        c->apply_sat_luma > 1 || (c->apply_16axis && c->apply_16axis != mode)) return 0;
    if (!(c->pad_16axis[0] || c->apply_curve || c->apply_chroma ||
          c->apply_sat_luma || c->apply_16axis || density || c->nr_off)) return 0;
    for (unsigned i=0; i<16; ++i)
        if (((!relative || i >= (wide ? 12u : 4u)) && c->luma16_lo[i]) || (!density && c->luma16_hi[i])) return 0;
    if (single) {
        int any = 0;
        for (unsigned i=0;i<16;++i) {
            int value = c->luma16_hi[i];
            if (value < -64 || value > 64) return 0;
            if (value) any = 1;
        }
        if (!any) return 0;
    } else if (wide) {
        int extended = 0;
        for (unsigned i=0;i<16;++i) {
            int high = c->luma16_hi[i];
            uint8_t pair = (uint8_t)c->luma16_lo[4+i/2];
            if ((pair&15)==8 || (pair>>4)==8 || high < -64 || high > 64) return 0;
            if (high < -7 || high > 7) extended = 1;
        }
        if (!extended) return 0;
    } else if (density) {
        unsigned any=0;
        for (unsigned i=0;i<16;++i) {
            uint8_t a=(uint8_t)c->luma16_hi[i];
            if ((a&15)==8 || (a>>4)==8) return 0;
            any|=a;
        }
        if (!any) return 0;
    }
    for (unsigned i=0; i<4; ++i)
        if (c->chroma_mat[i] < -512 || c->chroma_mat[i] > 512) return 0;
    if (relative) for (unsigned i=0; i<4; ++i)
        if (c->chroma_sat[i] + 256u*(uint8_t)c->luma16_lo[i] > 30000u) return 0;
    if (c->apply_curve) {
        static const uint32_t grid[] = {
            0x777789ab,0x88887777,0xaaaa9999,0xccccbbbb,0xcccccccc,0xeddddddc
        };
        const uint32_t *w = c->curve_words;
        for (unsigned i=0; i<6; ++i) if (w[i]!=grid[i]) return 0;
        unsigned lo=w[8]&65535, hi=w[8]>>16;
        if (w[6] || w[7] || hi<lo || hi>lo+1 || lo+hi>2047) return 0;
        unsigned sum=lo+hi;
        for (unsigned i=9; i<30; ++i) sum+=(w[i]&65535)+(w[i]>>16);
        if (sum<=lo+hi || sum>4095) return 0;
    }
    if (c->pad_16axis[0]) {
        int is14 = g->rises[0][0] == 0x00800080u;
        unsigned ob_word = is14 ? 0x00800080u : 0x00200020u;
        unsigned ob = is14 ? 512u : 128u;
        for (unsigned ch=0; ch<3; ++ch) {
            const uint32_t *r=g->rises[ch];
            unsigned end=0;
            for (unsigned i=0; i<23; ++i) {
                if (i<2 && r[i]!=ob_word) return 0;
                if (!(r[i]&65535) || !(r[i]>>16)) return 0;
                end+=(r[i]&65535)+(r[i]>>16);
            }
            /* Nearest representable continuation from the OB-relative endpoint. */
            unsigned tail=(2*(end-ob)+15)/31;
            if (end+2*tail>65535 || r[23]!=(tail | (tail<<16))) return 0;
        }
    }
    return 1;
}

int s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *hooks)
{
    if (!api || !hooks || api->abi_ver!=S5P_ABI_VER ||
        api->api_minor!=COLOUR_MINOR+4u || api->camera_id!=S5P_CAM_DC_S5_FW29)
        return S5P_ERR_BAD_ABI;
    static style_bank_t bank;
    colour_init_t *out=(colour_init_t *)hooks;
    out->bank=&bank;
    out->valid=valid_grade;
    return S5P_OK;
}
