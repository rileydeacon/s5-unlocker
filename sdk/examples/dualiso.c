/* DUALISO.S5P - Manual Dual Native ISO Lock Example (S5 Unlocker API v1.1)
 *
 * Locks the Dual Native ISO gain circuit (Low/LCG vs. High/HCG) for both
 * Live View and Video Recording using the API v1.1 primitive.
 *
 * Optional SD config: S5PLUG/DUALISO.TXT
 *   mode=0       (0 = AUTO [stock], 1 = LOW/LCG [default], 2 = HIGH/HCG)
 *   lv_mode=1    (optional separate Live View circuit; defaults to mode)
 *
 * Zero raw firmware addresses inside this plugin.
 */
#include "s5p_abi.h"

int s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *out_hooks) {
    (void)out_hooks;
    if (api == NULL || api->abi_ver != S5P_ABI_VER || api->api_minor < S5P_API_MINOR_V11) {
        return S5P_ERR_BAD_ABI;
    }
    if (api->set_dual_iso == NULL) {
        return S5P_ERR_INIT_FAIL;
    }

    int32_t rec_mode = 1; /* LOW / LCG default when plugin is installed */
    int32_t lv_mode = -1;

    if (api->cfg_read_int != NULL) {
        int32_t v = 0;
        if (api->cfg_read_int("DUALISO.TXT", "mode", &v) == 0 && v >= 0 && v <= 2) {
            rec_mode = v;
        }
        if (api->cfg_read_int("DUALISO.TXT", "lv_mode", &v) == 0 && v >= 0 && v <= 2) {
            lv_mode = v;
        }
    }
    if (lv_mode < 0) {
        lv_mode = rec_mode;
    }

    return (api->set_dual_iso((uint8_t)rec_mode, (uint8_t)lv_mode) == 0)
        ? S5P_OK
        : S5P_ERR_INIT_FAIL;
}
