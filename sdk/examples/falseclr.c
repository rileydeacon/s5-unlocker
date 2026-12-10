/* FALSECLR.S5P — 1-Tap LCD False Color <-> Monitoring LUT Plugin (S5 Plugins API v1)
 *
 * Arms the host's LCD-only View Assist hook:
 *   - In Live View (Playback is untouched), toggling LCD View Assist OFF from
 *     any Monitoring LUT (Vlog_709, SET1..SET3) switches the LCD to False Color
 *     (SET4 by default) instead of turning View Assist off.
 *   - HDMI View Assist and Playback remain 100% untouched.
 *   - Selecting SET4 + View Assist OFF remains the stock escape hatch to raw V-Log.
 *   - Zero raw firmware addresses inside this plugin.
 *
 * Optional SD config: B:\S5PLUG\FALSECLR.TXT (or A:\S5PLUG\FALSECLR.TXT)
 *   enable=1      (1 = armed [default], 0 = disarmed)
 *   lut_slot=4    (False Color LUT slot 1..4, default 4 = SET4)
 */
#include "s5p_abi.h"

#define S5P_VA_CMD_ARM_FC    0x80u
#define S5P_VA_CMD_DISARM_FC 0x81u

int s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *out_hooks) {
    if (api == NULL || out_hooks == NULL || api->abi_ver != S5P_ABI_VER) {
        return S5P_ERR_BAD_ABI;
    }
    if (api->set_view_assist == NULL) {
        return S5P_ERR_INIT_FAIL;
    }

    int32_t enable = 1;
    uint8_t lut_slot = 4u; /* SET4 */

    if (api->cfg_read_int != NULL) {
        int32_t v = 0;
        if (api->cfg_read_int("FALSECLR.TXT", "enable", &v) == 0) {
            enable = (v != 0) ? 1 : 0;
        }
        if (api->cfg_read_int("FALSECLR.TXT", "lut_slot", &v) == 0 && v >= 1 && v <= 4) {
            lut_slot = (uint8_t)v;
        }
    }

    int rc = api->set_view_assist(enable ? S5P_VA_CMD_ARM_FC : S5P_VA_CMD_DISARM_FC, lut_slot);
    return (rc == 0) ? S5P_OK : S5P_ERR_INIT_FAIL;
}
