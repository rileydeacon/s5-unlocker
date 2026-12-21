/* ARIA Log. Fixed V-Log slot, no SD settings or custom styles. */
#include "colour.h"
#include <stdint.h>

/* Stage 2 passes through the firmware LUT, or reads LUT Select during False Colour cycling. */
#define ARIA_FOLLOW_UI_LUT 0xFEu

/* Preset 1: ARRI LogC3 EI 800 re-fit (optimized tone knots + flat 12-band sat-vs-luma + fitted chroma) */
static const uint32_t k_curve_arri_logc3[30] = {
    0x777789ABu, 0x88887777u, 0xAAAA9999u, 0xCCCCBBBBu, 0xCCCCCCCCu, 0xEDDDDDDCu,
    0x00000000u, 0x00000000u, 0x00BE00BEu, 0x00D1013Fu, 0x006A0089u, 0x00490055u,
    0x005A0074u, 0x0041004Cu, 0x0054006Bu, 0x003E0047u, 0x00520067u, 0x003D0045u,
    0x00510064u, 0x003C0044u, 0x004F0064u, 0x003A0045u, 0x002F0034u, 0x0026002Au,
    0x00210023u, 0x001D001Eu, 0x0031001Bu, 0x0028002Cu, 0x00210025u, 0x00390020u,
};

static void aria_settings(s5p_cinelook_t *cfg)
{
    const uint32_t *src = k_curve_arri_logc3;
    cfg->enable         = 1u;
    cfg->target_style   = 30u; /* My Photo Style 1 (guarded on V-Log base 0x08CC1864 == 10) */
    cfg->apply_curve    = 1u;
    cfg->apply_chroma   = 1u;
    cfg->mon_lut        = ARIA_FOLLOW_UI_LUT;
    cfg->apply_sat_luma = 1u;
    cfg->slot_idx       = 0u;
    cfg->nr_off         = 0u;

    /* ARIA v2 recording fit. Keep the release View Assist policy. */
    cfg->chroma_mat[0] = -26; cfg->chroma_mat[1] = 44;
    cfg->chroma_mat[2] = 3;   cfg->chroma_mat[3] = 27;
    cfg->chroma_sat[0] = 71; cfg->chroma_sat[1] = 82;
    cfg->chroma_sat[2] = 118; cfg->chroma_sat[3] = 134;
    cfg->sat_vs_luma[0] = cfg->sat_vs_luma[1] = 0xCCCCCCCCu;
    static const uint8_t sat[16] = { 64, 64, 67, 66, 64, 62, 60, 61, 67, 64, 61, 62, 71, 62, 63, 64 };
    static const int8_t hue[16] = { -2, 3, 6, 3, 1, -1, -3, -1, 2, 0, -2, 1, 4, 4, 1, -1 };
    for (uint32_t i = 0u; i < 30u; ++i) {
        cfg->curve_words[i] = src[i];
    }
    cfg->apply_16axis = 1u;
    cfg->apply_luma16 = 0u;
    cfg->pad_16axis[0] = 0u;
    cfg->pad_16axis[1] = 0u;
    for (uint32_t i = 0u; i < 16u; ++i) {
        cfg->sat16[i] = sat[i];
        cfg->hue16[i] = hue[i];
        cfg->luma16_lo[i] = 0;
        cfg->luma16_hi[i] = 0;
    }
}

int s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *hooks)
{
    if (!api || !hooks || api->abi_ver != S5P_ABI_VER ||
        api->api_minor != COLOUR_MINOR || api->camera_id != S5P_CAM_DC_S5_FW29 || !api->set_cinelook)
        return S5P_ERR_BAD_ABI;
    static s5p_cinelook_t settings;
    aria_settings(&settings);
    return api->set_cinelook(&settings) ? S5P_ERR_INIT_FAIL : S5P_OK;
}
