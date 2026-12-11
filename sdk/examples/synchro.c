/* SYNCHRO.S5P — Live In-Camera 0.1 Hz Synchro Scan Plugin (S5 Unlocker API v1.1)
 *
 * Zero SD-card editing, works in M / C1 / C2 / C3:
 *   - In SEC/ISO or SEC/dB: 100% stock shutter behavior (Synchro Scan dormant,
 *     zero OSD drawn).
 *   - Switch SS/Gain Operation -> ANGLE/ISO (via Menu or Fn button):
 *     Your normal rear shutter wheel becomes a live +/- 0.1 Hz Synchro Scan dial
 *     (while keeping normal ISO on screen), and a clean readout (e.g. "60.3Hz")
 *     appears in the top status bar. Automatically hides in Menus & Playback.
 *
 * Optional SD config: S5PLUG/SYNCHRO.TXT
 *   step_dhz=1   (step per wheel click in 0.1 Hz units; default 1 = 0.1 Hz)
 *   start_dhz=0  (0 = auto-seed from current shutter [default], else e.g. 600 = 60.0 Hz)
 *   osd_x=264    (top-bar X coordinate on 512x384 OSD; default 264)
 *   osd_y=7      (top-bar Y coordinate on 512x384 OSD; default 7)
 *
 * Zero raw firmware addresses inside this plugin.
 */
#include "s5p_abi.h"

#define SYNCHRO_SS_GAIN_ANGLE_ISO 1u
#define SYNCHRO_MIN_DHZ           240u   /*   24.0 Hz */
#define SYNCHRO_MAX_DHZ           25000u /* 2500.0 Hz */

#define MAX_PILL_W 54u
#define PILL_H     11u
#define CLUT_TRANS 0u
#define CLUT_DARK  1u
#define CLUT_WHITE 2u

static const s5p_host_api_t *g_api;
static uint32_t g_step_dhz;
static uint32_t g_start_dhz;
static uint32_t g_target_dhz;
static uint32_t g_last_click_ms;
static uint16_t g_last_angle;
static uint16_t g_last_qid;
static uint16_t g_osd_x;
static uint16_t g_osd_y;
static uint16_t g_last_pill_w;
static uint8_t  g_active;
static uint8_t  g_lv_ready;     /* wait for first clean Live View frame before boot seed */
static uint8_t  g_clear_frames; /* clear both ping-pong buffers on deactivate */
static volatile uint8_t g_in_poll;

static void synchro_poll_dial(void);

/* 5x7 bitmap font (MSB bit 4 = left pixel): 0-9, '.', 'H', 'z' (13 glyphs x 7 rows) */
static const uint8_t g_font5x7[13][7] = {
    { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E }, /* 0 */
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* 1 */
    { 0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F }, /* 2 */
    { 0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E }, /* 3 */
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 }, /* 4 */
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E }, /* 5 */
    { 0x0E, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x0E }, /* 6 */
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 }, /* 7 */
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E }, /* 8 */
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C }, /* 9 */
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18 }, /* 10: '.' (2px left-aligned) */
    { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* 11: 'H' */
    { 0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F }, /* 12: 'z' */
};

/* Exact Q8.8 APEX Tv -> 0.1 Hz (2^(tv/256) * 10), division-free via 17-entry LUT */
static uint32_t seed_dhz_from_tv(uint16_t tv_q88) {
    static const uint16_t pow2_lut[17] = {
        1024u, 1069u, 1117u, 1166u, 1218u, 1272u, 1328u, 1387u,
        1448u, 1512u, 1579u, 1649u, 1722u, 1798u, 1878u, 1961u, 2048u
    };
    uint32_t whole = (uint32_t)(tv_q88 >> 8);
    if (whole < 4u) return SYNCHRO_MIN_DHZ;
    if (whole > 12u) return SYNCHRO_MAX_DHZ;
    uint32_t frac = (uint32_t)(tv_q88 & 0xFFu);
    uint32_t idx  = frac >> 4;
    uint32_t rem  = frac & 0xFu;
    uint32_t v    = (uint32_t)pow2_lut[idx] +
                    ((((uint32_t)pow2_lut[idx + 1u] - (uint32_t)pow2_lut[idx]) * rem) >> 4);
    uint32_t dhz  = (((v * 10u) << whole) + 512u) >> 10;
    if (dhz < SYNCHRO_MIN_DHZ) return SYNCHRO_MIN_DHZ;
    if (dhz > SYNCHRO_MAX_DHZ) return SYNCHRO_MAX_DHZ;
    return dhz;
}

/* Compute 180-degree shutter frequency in 0.1 Hz from active clip fps_num/fps_den
 * (24p -> 480, 25p -> 500, 29.97p -> 600, 48p -> 960, 50p -> 1000, 59.94p -> 1200).
 * Falls back to exact Q8.8 APEX Tv if fps is unavailable. */
static uint32_t seed_dhz_from_fps_or_tv(uint16_t tv_q88) {
    if (g_api != NULL && g_api->get_clip_info != NULL) {
        s5p_clip_info_t ci;
        g_api->get_clip_info(&ci);
        if (ci.fps_num > 0u && ci.fps_den > 0u) {
            /* 180 deg = 2 * fps -> in 0.1 Hz units: 20 * fps_num / fps_den (division-free). */
            uint32_t num = ci.fps_num * 20u + (ci.fps_den >> 1);
            uint32_t dhz = 0u;
            uint32_t rem = 0u;
            for (int i = 31; i >= 0; --i) {
                rem = (rem << 1) | ((num >> (uint32_t)i) & 1u);
                if (rem >= ci.fps_den) {
                    rem -= ci.fps_den;
                    dhz |= (1u << (uint32_t)i);
                }
            }
            if (dhz >= SYNCHRO_MIN_DHZ && dhz <= SYNCHRO_MAX_DHZ) {
                return dhz;
            }
        }
    }
    return seed_dhz_from_tv(tv_q88);
}

static void fill_rect(const s5p_osd_t *osd, uint16_t x0, uint16_t y0, uint16_t w, uint16_t h, uint8_t color) {
    for (uint16_t dy = 0u; dy < h; ++dy) {
        uint16_t y = (uint16_t)(y0 + dy);
        if (y >= osd->h) break;
        uint8_t *row = osd->fb + (uint32_t)y * (uint32_t)osd->pitch;
        for (uint16_t dx = 0u; dx < w; ++dx) {
            uint16_t x = (uint16_t)(x0 + dx);
            if (x >= osd->w) break;
            row[x] = color;
        }
    }
}

/* Render 5x7 glyph at crisp 1x scale (5x7 px) */
static void draw_glyph_1x(const s5p_osd_t *osd, uint16_t x0, uint16_t y0, uint8_t idx, uint8_t fg) {
    if (idx >= 13u) return;
    for (uint16_t r = 0u; r < 7u; ++r) {
        uint8_t bits = g_font5x7[idx][r];
        uint16_t py = (uint16_t)(y0 + r);
        if (py >= osd->h) break;
        uint8_t *row = osd->fb + (uint32_t)py * (uint32_t)osd->pitch;
        for (uint16_t c = 0u; c < 5u; ++c) {
            if ((bits & (uint8_t)(0x10u >> c)) != 0u) {
                uint16_t px = (uint16_t)(x0 + c);
                if (px < osd->w) {
                    row[px] = fg;
                }
            }
        }
    }
}

static void synchro_on_osd_paint(const s5p_osd_t *osd, const s5p_clip_info_t *info) {
    (void)info;
    if (osd != NULL && osd->live_view_clean) {
        g_lv_ready = 1u;
    }
    /* Poll dial/mode synchronously on the GUI task right before painting so
     * Synchro Scan responds on the exact same frame with zero worker dependency. */
    synchro_poll_dial();
    if (osd == NULL || osd->fb == NULL || !osd->live_view_clean) {
        return;
    }

    if (g_active == 0u) {
        if (g_clear_frames > 0u) {
            uint16_t cw = (g_last_pill_w > 0u) ? g_last_pill_w : MAX_PILL_W;
            fill_rect(osd, g_osd_x, g_osd_y, cw, PILL_H, CLUT_TRANS);
            g_clear_frames--;
        }
        return;
    }

    /* Division-free decimal formatting of g_target_dhz -> e.g. "60.3Hz" or "120.5Hz" */
    static const uint16_t p10[5] = { 10000u, 1000u, 100u, 10u, 1u };
    uint32_t v = g_target_dhz;
    uint8_t glyphs[8];
    uint8_t n = 0u;
    uint8_t started = 0u;

    for (uint32_t i = 0u; i < 4u; ++i) {
        uint8_t d = 0u;
        while (v >= p10[i]) {
            v -= p10[i];
            d++;
        }
        if (d != 0u || started != 0u || i == 3u) {
            glyphs[n++] = d;
            started = 1u;
        }
    }
    glyphs[n++] = 10u; /* '.' */
    glyphs[n++] = (uint8_t)(v & 0xFu);
    glyphs[n++] = 11u; /* 'H' */
    glyphs[n++] = 12u; /* 'z' */

    /* Exact tight pill width around rendered glyphs (2px padding each side). */
    uint16_t text_w = 0u;
    for (uint8_t i = 0u; i < n; ++i) {
        text_w = (uint16_t)(text_w + ((glyphs[i] == 10u) ? 3u : 6u));
    }
    if (text_w > 0u) {
        text_w = (uint16_t)(text_w - 1u); /* trim trailing 1px kerning */
    }
    uint16_t pill_w = (uint16_t)(text_w + 4u);
    if (pill_w > MAX_PILL_W) {
        pill_w = MAX_PILL_W;
    }

    /* If pill shrank (e.g. 100.0Hz -> 99.9Hz), clear trailing strip cleanly. */
    if (g_last_pill_w > pill_w) {
        fill_rect(osd, (uint16_t)(g_osd_x + pill_w), g_osd_y,
                  (uint16_t)(g_last_pill_w - pill_w), PILL_H, CLUT_TRANS);
    }
    g_last_pill_w = pill_w;

    /* Dark pill background (CLUT 1) + crisp white text (CLUT 2) */
    fill_rect(osd, g_osd_x, g_osd_y, pill_w, PILL_H, CLUT_DARK);

    uint16_t cx = (uint16_t)(g_osd_x + 2u);
    uint16_t cy = (uint16_t)(g_osd_y + 2u);
    for (uint8_t i = 0u; i < n && cx + 2u <= g_osd_x + pill_w; ++i) {
        draw_glyph_1x(osd, cx, cy, glyphs[i], CLUT_WHITE);
        cx = (uint16_t)(cx + ((glyphs[i] == 10u) ? 3u : 6u));
    }
}

static void synchro_poll_dial(void) {
    if (g_api == NULL || g_api->get_exposure_info == NULL || g_api->set_shutter_synchro == NULL) {
        return;
    }
    /* Atomic non-blocking try-lock: prevents GUI task (on_osd_paint) from racing
     * with s5u_worker_task (on_standby_tick / on_rec_frame) on g_target_dhz/g_last_angle. */
    if (__sync_lock_test_and_set(&g_in_poll, 1u) != 0u) {
        return;
    }

    s5p_exposure_t ex;
    if (g_api->get_exposure_info(&ex) != 0) {
        __sync_lock_release(&g_in_poll);
        return;
    }

    if (ex.ss_gain_mode != SYNCHRO_SS_GAIN_ANGLE_ISO) {
        if (g_active != 0u) {
            (void)g_api->set_shutter_synchro(0u);
            g_active = 0u;
            g_clear_frames = 4u; /* wipe both ping-pong OSD surfaces cleanly */
        }
        __sync_lock_release(&g_in_poll);
        return;
    }

    /* Live UI shutter angle in 0.01 deg units (18000 = 180.0 deg, 9000 = 90.0 deg, max 36000). */
    if (ex.shutter_tv_q88 == 0u || ex.shutter_tv_q88 == 0x4000u ||
        ex.shutter_angle_q88 == 0u || ex.shutter_angle_q88 > 36000u) {
        __sync_lock_release(&g_in_poll);
        return;
    }

    if (g_active == 0u || (ex.qid != 0u && ex.qid != g_last_qid)) {
        if (g_lv_ready == 0u) {
            __sync_lock_release(&g_in_poll);
            return; /* wait until Live View settles so boot doesn't seed transient 119.9 Hz */
        }
        g_target_dhz = (g_start_dhz >= SYNCHRO_MIN_DHZ && g_start_dhz <= SYNCHRO_MAX_DHZ)
            ? g_start_dhz
            : seed_dhz_from_fps_or_tv(ex.shutter_tv_q88);
        g_last_qid = ex.qid;
        g_last_click_ms = 0u;
        if (g_api->set_shutter_synchro(g_target_dhz) == 0) {
            g_active = 1u;
            g_clear_frames = 0u;
            /* Host recenters the shutter angle dial to 180.00 deg for infinite travel. */
            g_last_angle = 18000u;
        }
        __sync_lock_release(&g_in_poll);
        return;
    }

    if (ex.shutter_angle_q88 != g_last_angle) {
        /* Spin acceleration using 1 ms uptime tick:
         *   deliberate click (>= 180 ms) -> 1x step (0.1 Hz)
         *   medium spin (90..179 ms)     -> 5x step (0.5 Hz)
         *   fast spin (< 90 ms)          -> 10x step (1.0 Hz) */
        uint32_t step = g_step_dhz;
        if (g_api->get_system_health != NULL) {
            s5p_health_t h;
            if (g_api->get_system_health(&h) == 0) {
                if (g_last_click_ms != 0u) {
                    uint32_t dt = h.tick_ms - g_last_click_ms;
                    if (dt < 90u) {
                        step = g_step_dhz * 10u;
                    } else if (dt < 180u) {
                        step = g_step_dhz * 5u;
                    }
                }
                g_last_click_ms = h.tick_ms;
            }
        }
        /* Rear wheel right increases angle (> 18000) -> higher Hz (+step);
         * rear wheel left decreases angle (< 18000) -> lower Hz (-step). */
        if (ex.shutter_angle_q88 > g_last_angle) {
            g_target_dhz = (g_target_dhz + step <= SYNCHRO_MAX_DHZ)
                ? (g_target_dhz + step) : SYNCHRO_MAX_DHZ;
        } else {
            g_target_dhz = (g_target_dhz >= SYNCHRO_MIN_DHZ + step)
                ? (g_target_dhz - step) : SYNCHRO_MIN_DHZ;
        }
        (void)g_api->set_shutter_synchro(g_target_dhz);
        /* Host recenters the shutter angle dial back to 180.00 deg after each click. */
        g_last_angle = 18000u;
    }
    __sync_lock_release(&g_in_poll);
}

static void synchro_on_standby_tick(const s5p_clip_info_t *info) {
    (void)info;
    synchro_poll_dial();
}

static void synchro_on_rec_frame(uint32_t frame_idx) {
    (void)frame_idx;
    synchro_poll_dial();
}

int s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *out_hooks) {
    if (api == NULL || out_hooks == NULL ||
        api->abi_ver != S5P_ABI_VER || api->api_minor < S5P_API_MINOR_V11) {
        return S5P_ERR_BAD_ABI;
    }
    if (api->get_exposure_info == NULL || api->set_shutter_synchro == NULL) {
        return S5P_ERR_INIT_FAIL;
    }

    g_api = api;
    g_step_dhz = 1u;  /* 0.1 Hz per rear-wheel click */
    g_start_dhz = 0u; /* auto-seed from current shutter */
    g_target_dhz = 600u;
    g_last_click_ms = 0u;
    g_last_angle = 18000u;
    g_last_qid = 0u;
    g_osd_x = 264u;
    g_osd_y = 7u;
    g_last_pill_w = 0u;
    g_active = 0u;
    g_lv_ready = 0u;
    g_clear_frames = 0u;
    g_in_poll = 0u;

    if (api->cfg_read_int != NULL) {
        int32_t v = 0;
        if (api->cfg_read_int("SYNCHRO.TXT", "step_dhz", &v) == 0 && v >= 1 && v <= 50) {
            g_step_dhz = (uint32_t)v;
        }
        if (api->cfg_read_int("SYNCHRO.TXT", "start_dhz", &v) == 0 &&
            v >= (int32_t)SYNCHRO_MIN_DHZ && v <= (int32_t)SYNCHRO_MAX_DHZ) {
            g_start_dhz = (uint32_t)v;
        }
        if (api->cfg_read_int("SYNCHRO.TXT", "osd_x", &v) == 0 && v >= 0 && v <= 416) {
            g_osd_x = (uint16_t)v;
        }
        if (api->cfg_read_int("SYNCHRO.TXT", "osd_y", &v) == 0 && v >= 0 && v <= 366) {
            g_osd_y = (uint16_t)v;
        }
    }

    out_hooks->on_standby_tick = synchro_on_standby_tick;
    out_hooks->on_rec_frame = synchro_on_rec_frame;
    out_hooks->on_osd_paint = synchro_on_osd_paint;
    return S5P_OK;
}
