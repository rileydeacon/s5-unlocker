#include "paired.h"

/* Hz in tenths = fps * 360000 / angle in hundredths of a degree.
 * Preserve the rational rate to the final rounding. ARM build has no
 * division runtime. Bound intermediates for E9's table through 60000/1001. */
static uint32_t angle_dhz(const s5p_clip_info_t *clip, uint16_t angle) {
    uint32_t n = clip->fps_num, d = clip->fps_den;
    if (!angle || angle > 36000 || !n || !d || n > 60000 || d > 1001) return 0;
    if ((clip->qid & 0x7fffu) == 0x9du && n == 48000 && d == 1001) {
        n = 48;
        d = 1;
    }
    n *= 360u;
    d *= angle;
    uint32_t q = 0, rem = 0;
    for (int i = 31; i >= 0; --i) {
        rem = (rem << 1) | ((n >> i) & 1u);
        q <<= 1;
        if (rem >= d) { rem -= d; q++; }
    }
    if (q > 25u) return SYNCHRO_MAX_DHZ;
    for (unsigned i = 0; i < 3; ++i) {
        rem *= 10u;
        q *= 10u;
        while (rem >= d) { rem -= d; q++; }
    }
    q += (rem * 2u >= d);
    return q > SYNCHRO_MAX_DHZ ? SYNCHRO_MAX_DHZ : q;
}

static uint16_t selected;
static int32_t trim;
static uint8_t watching, restoring;
static uint32_t moved_at;
static uint16_t moved_iso, moved_av, candidate, prior_iso, prior_av;
static uint32_t candidate_at;

static void forget_motion(void) {
    watching = restoring = 0;
    candidate = 0;
}

/* A bare dial movement can change the native angle. Require a stable value
 * linked to that movement, never an isolated ISO/menu/REC read. A recent
 * Fn2 turn can instead produce a late native echo. Repair it once, at the
 * same target, and abandon the repair as soon as another control moves. */
static uint16_t normal_angle(uint32_t now, const s5p_exposure_t *ex,
                             controls_t before, int was_up, int *repair) {
    controls_t s = previous_input;
    if (!released) { forget_motion(); return 0; }
    if (was_up && !s.key && (s.other != before.other || s.rear != before.rear)) {
        forget_motion();
        if (ex->iso != prior_iso || ex->aperture_av_q88 != prior_av) return 0;
        watching = 1;
        moved_at = now;
        moved_iso = ex->iso;
        moved_av = ex->aperture_av_q88;
    }
    if (!watching && !restoring) return 0;
    if ((watching && (s.key || ex->aperture_av_q88 != moved_av)) || now - moved_at > 220u || ex->iso != moved_iso ||
        (restoring && (s.rear != before.rear || s.other != before.other ||
                       (!before.key && s.key)))) {
        forget_motion();
        return 0;
    }
    uint16_t angle = ex->shutter_angle_q88;
    if (angle == selected) { candidate = 0; return 0; }
    if (angle != candidate) { candidate = angle; candidate_at = now; return 0; }
    /* Legacy traces show temporary angle excursions lasting 40–76 ms.
     * Wait for four stable worker intervals on an unmodified turn. */
    if (now - candidate_at < (restoring ? 35u : 80u)) return 0;
    *repair = restoring;
    forget_motion();
    return *repair ? selected : angle;
}
