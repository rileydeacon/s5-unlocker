/* SYNCHRO guard candidate for DC-S5 FW 2.9, E9.
 * Builds on synchro-stability (RC1 baseline) with two safeguards:
 *  1. Require Fn2 set to Off (Disable Press and Hold, assignment 256).
 *     Otherwise release to native shutter, hide the badge, and on return
 *     settle in standby and rebase the stored trim on the current angle.
 *  2. During recording, confirm any reported mode mismatch before releasing
 *     to native shutter. Never set a new target mid-take.
 * Same optional SYNCHRO.TXT keys as E9. No acceleration in this build.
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
#include "input.h"
static uint32_t since, last_poll;
static uint8_t tracking, style, dial_mode, style2, have_target;
static uint16_t g_osd_x;
static uint16_t g_osd_y;
static uint16_t g_evf_x;
static struct { uint16_t x, width; } previous[2];
static uint8_t g_active;
#include "mode.h"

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

#include "relative.h"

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

    if (osd == NULL || osd->fb == NULL || !osd->live_view_clean) {
        return;
    }

    uint32_t snapshot = __atomic_load_n(&display_word,__ATOMIC_RELAXED);
    int visible = snapshot && mode_key(info) == (snapshot >> 16);
    unsigned page = !!(osd->reserved & S5P_OSD_SECOND);
    uint16_t x = (osd->reserved & S5P_OSD_EVF) ? g_evf_x : g_osd_x;
    uint16_t last = previous[page].width;
    if (last && (!visible || previous[page].x != x)) {
        fill_rect(osd, previous[page].x, g_osd_y, last, PILL_H, CLUT_TRANS);
        previous[page].width = last = 0u;
    }
    if (!visible) return;
    previous[page].x = x;

    /* Division-free decimal formatting of g_target_dhz -> e.g. "60.3Hz" or "120.5Hz" */
    static const uint16_t p10[5] = { 10000u, 1000u, 100u, 10u, 1u };
    uint32_t v = snapshot & 0x7fffu;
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
    if (last > pill_w) {
        fill_rect(osd, (uint16_t)(x + pill_w), g_osd_y,
                  (uint16_t)(last - pill_w), PILL_H, CLUT_TRANS);
    }
    previous[page].width = pill_w;

    uint8_t edit = (snapshot >> 15) & 1u;
    fill_rect(osd, x, g_osd_y, pill_w, PILL_H, edit ? CLUT_WHITE : CLUT_DARK);

    uint16_t cx = (uint16_t)(x + 2u);
    uint16_t cy = (uint16_t)(g_osd_y + 2u);
    for (uint8_t i = 0u; i < n && cx + 2u <= x + pill_w; ++i) {
        draw_glyph_1x(osd, cx, cy, glyphs[i], edit ? CLUT_DARK : CLUT_WHITE);
        cx = (uint16_t)(cx + ((glyphs[i] == 10u) ? 3u : 6u));
    }
}

/* The v1.1 host suppresses paint callbacks in menus. Use the same
 * read-only UIST predicate as cam_v11_paint_osd_now on FW 2.9 only. */
#ifdef S5U_CAMERA
static int in_live_view(void) {
    return *(const volatile uint16_t *)(uintptr_t)0x08A9288Cu == 0x1001u;
}
#else
static int in_live_view(void);
#endif

static void lock_input(void) {
    forget_motion();
    tracking = 0;
    cancel_gesture();
}

/* An invalid Fn2 assignment disables the override even without a gesture.
 * Force a fresh standby settle and angle sample on return while preserving trim. */
static void disable_override(void) {
    lock_input();
    use_native();
    applied_mode = 0;
}

static int fn2_configured(void) {
    if (controls().assignment == 256u) return 1;
    disable_override();
    return 0;
}

static int seconds_mode(uint8_t mode) { return mode == 0 || mode == 2; }

static void record_start(const s5p_clip_info_t *info) {
    lock_input();
    /* The worker may first see a new quality at REC start, with no standby
     * callback between selection and recording. Keep a matching lock. */
    if (g_active && fn2_configured()) {
        s5p_exposure_t ex;
        if (release_pending || mode_key(info) != applied_mode ||
            (!g_api->get_exposure_info(&ex) &&
             (quality(ex.qid) != quality(info->qid) || seconds_mode(ex.ss_gain_mode))))
            use_native();
    }
    publish_badge();
}

static void record_frame(uint32_t frame) {
    (void)frame;
    if (!g_active || !fn2_configured()) return;
    if (release_pending) { use_native(); return; }
    /* A quality change can be reported after REC starts. Never retarget
     * in a take. Confirm a mismatch within the poll to ignore torn reads
     * before releasing to native shutter. */
    s5p_clip_info_t current;
    g_api->get_clip_info(&current);
    uint16_t seen = mode_key(&current);
    if (seen != applied_mode) {
        g_api->get_clip_info(&current);
        if (seen == mode_key(&current)) {
            use_native();
            applied_mode = 0;
        }
    }
}

static void record_stop(const s5p_clip_info_t *info) {
    (void)info;
    lock_input();
    publish_badge();
}

static void update_standby(const s5p_clip_info_t *live) {
    s5p_health_t h;
    s5p_exposure_t ex;
    if (!live || live->is_recording) { lock_input(); return; }
    if (!fn2_configured()) return;
    uint16_t mode = mode_key(live);
    if (release_pending || (g_active && mode != applied_mode)) {
        /* Confirm a changed selection as early as the menu permits.
         * Avoid clearing a good lock on a single torn/stale sample. */
        s5p_clip_info_t confirm;
        g_api->get_clip_info(&confirm);
        lock_input();
        if (confirm.is_recording || mode_key(&confirm) != mode) return;
        use_native();
        if (g_active) return;
    }
    if (!mode || !in_live_view() || g_api->get_system_health(&h) ||
        g_api->get_exposure_info(&ex) || quality(live->qid) != quality(ex.qid)) {
        lock_input();
        return;
    }
    if (ex.ss_gain_mode != SYNCHRO_SS_GAIN_ANGLE_ISO) {
        lock_input();
        if (g_active && seconds_mode(ex.ss_gain_mode)) {
            s5p_clip_info_t confirm;
            g_api->get_clip_info(&confirm);
            if (!confirm.is_recording && mode_key(&confirm) == mode && in_live_view())
                use_native();
        }
        return;
    }
    if (!ex.shutter_tv_q88 || ex.shutter_tv_q88 == 0x4000u ||
        !ex.shutter_angle_q88 || ex.shutter_angle_q88 > 36000u) {
        lock_input();
        return;
    }
    uint32_t now = h.tick_ms;
    uint8_t actual_style = g_api->get_photo_style ? g_api->get_photo_style() : live->photo_style;
    if (!tracking || now - last_poll > 120u || mode != observed_mode || style != live->photo_style || actual_style != style2 ||
        dial_mode != ex.mode_dial) {
        lock_input();
        tracking = 1;
        since = now;
        observed_mode = mode;
        style = live->photo_style;
        style2 = actual_style;
        dial_mode = ex.mode_dial;
    }
    last_poll = now;
    int mode_change = have_target && mode != applied_mode;
    if (mode_change && now - since < 1000u) return;
    int activate = !g_active || mode_change;
    int step = 0, repair = 0;
    /* After a quality change the dial may have moved while native timing
     * was in charge. Rebase the stored trim on the new native angle. */
    uint16_t angle = (!have_target || mode_change) ? ex.shutter_angle_q88 : selected;
    if (!activate) {
        controls_t before = previous_input;
        int was_up = released && !before.key;
        step = rear_step();
        if (now - since < 1000u && editing) { cancel_gesture(); forget_motion(); return; }
        if (step) forget_motion();
        else {
            uint16_t new_angle = normal_angle(now, &ex, before, was_up, &repair);
            prior_iso = ex.iso;
            prior_av = ex.aperture_av_q88;
            if (!new_angle) return;
            angle = new_angle;
        }
    }

    s5p_clip_info_t check;
    s5p_exposure_t second;
    g_api->get_clip_info(&check);
    if (!in_live_view() || check.is_recording || mode_key(&check) != mode ||
        check.photo_style != style ||
        (g_api->get_photo_style && g_api->get_photo_style() != style2) ||
        g_api->get_exposure_info(&second) || quality(second.qid) != quality(ex.qid) ||
        second.mode_dial != ex.mode_dial || second.ss_gain_mode != ex.ss_gain_mode ||
        (activate && (!have_target || mode_change) && second.shutter_angle_q88 != angle) ||
        (step && (!still_held() || second.iso != ex.iso))) {
        lock_input();
        return;
    }
    if (!step && !activate) {
        controls_t end = controls();
        if (end.assignment != 256u) {
            disable_override();
            return;
        }
        if (end.key != previous_input.key ||
            end.rear != previous_input.rear || end.other != previous_input.other ||
            second.shutter_angle_q88 != ex.shutter_angle_q88 || second.iso != ex.iso)
            return;
    }

    if (activate && !fn2_configured()) return;
    int32_t base = (int32_t)angle_dhz(live,angle);
    int32_t low = (int32_t)angle_dhz(live,36000);
    if (low < (int32_t)SYNCHRO_MIN_DHZ) low = SYNCHRO_MIN_DHZ;
    int32_t next = base + trim;
    if (!have_target && g_start_dhz) next = (int32_t)g_start_dhz;
    if (step) next = (int32_t)g_target_dhz + step * (int32_t)g_step_dhz;
    if (next < low) next = low;
    if (next > (int32_t)SYNCHRO_MAX_DHZ) next = SYNCHRO_MAX_DHZ;
    uint16_t restore = (step || repair) ? angle : 0;
    if (g_api->set_shutter_synchro(RELATIVE_REQUEST((uint32_t)next,restore))) {
        lock_input();
        return;
    }
    if (!have_target || step) trim = next - base;
    selected = angle;
    g_target_dhz = (uint32_t)next;
    applied_mode = mode;
    have_target = g_active = 1;
    prior_iso = ex.iso;
    prior_av = ex.aperture_av_q88;
    if (step) {
        moved_at = now;
        moved_iso = ex.iso;
        restoring = 1;
    }
}

static void synchro_on_standby_tick(const s5p_clip_info_t *live) {
    update_standby(live);
    publish_badge();
}

int s5p_plugin_init(const s5p_host_api_t *api, s5p_hooks_t *out_hooks) {
    if (api == NULL || out_hooks == NULL ||
        api->abi_ver != S5P_ABI_VER || api->camera_id != S5P_CAM_DC_S5_FW29 || api->api_minor < S5P_API_MINOR_V12) {
        return S5P_ERR_BAD_ABI;
    }
    if (!api->get_clip_info || !api->get_system_health || api->get_exposure_info == NULL || api->set_shutter_synchro == NULL) {
        return S5P_ERR_INIT_FAIL;
    }

    g_api = api;
    g_step_dhz = 1u;  /* 0.1 Hz per rear-wheel click */
    g_start_dhz = 0u; /* derive from selected angle */
    g_target_dhz = 600u;
    have_target = 0;
    selected = 0;
    trim = 0;
    applied_mode = observed_mode = 0;
    release_pending = 0;
    lock_input();
    g_osd_x = 264u;
    g_osd_y = 7u;
    g_evf_x = 370u;
    previous[0].width = previous[1].width = 0u;
    g_active = 0u;
    publish_badge();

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
        if (api->cfg_read_int("SYNCHRO.TXT", "evf_x", &v) == 0 && v >= 0 && v <= 458)
            g_evf_x = (uint16_t)v;
        if (api->cfg_read_int("SYNCHRO.TXT", "osd_y", &v) == 0 && v >= 0 && v <= 366) {
            g_osd_y = (uint16_t)v;
        }
    }

    out_hooks->on_standby_tick = synchro_on_standby_tick;
    out_hooks->on_rec_start = record_start;
    out_hooks->on_rec_stop = record_stop;
    out_hooks->on_rec_frame = record_frame;
    out_hooks->on_osd_paint = synchro_on_osd_paint;
    return S5P_OK;
}
