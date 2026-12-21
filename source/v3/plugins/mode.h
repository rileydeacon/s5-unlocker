/* Worker state is private. Publish one aligned word to the display task.
 * High 16 bits = quality + rate. Low 15 = tenths of Hz. Bit 15 = editing.
 * Zero means native shutter. A paint never combines two worker updates. */
static uint32_t display_word;
_Static_assert(__atomic_always_lock_free(4, 0), "needs lock-free word access");
static uint16_t applied_mode, observed_mode;
static uint8_t release_pending;

static uint16_t quality(uint16_t raw) { return raw & 0x7fffu; }

/* Preserve the exact eight FW 2.9 rate identities through mode changes.
 * The working core already supplies these fields. Do not probe the firmware.
 * S&Q 0x26 reports playback speed. Unrecognized modes use native timing. */
static uint16_t mode_key(const s5p_clip_info_t *clip) {
    if (!clip) return 0;
    uint16_t q = quality(clip->qid);
    if (!q || q >= 0x1c0 || q == 0x26) return 0;
    uint32_t n = clip->fps_num, d = clip->fps_den;
    unsigned code;
    if (d == 1) {
        if (n == 24) code=1;
        else if (n == 25) code=2;
        else if (n == 48) code=5;
        else if (n == 50) code=6;
        else return 0;
    } else if (d == 1001) {
        if (n == 24000) code=0;
        else if (n == 30000) code=3;
        else if (n == 48000) code=4;
        else if (n == 60000) code=7;
        else return 0;
    } else return 0;
    return (uint16_t)((q << 3) | code);
}

static void publish_badge(void) {
    uint32_t value = 0;
    if (g_active && !release_pending)
        value = ((uint32_t)applied_mode << 16) | (editing ? 0x8000u : 0u) | g_target_dhz;
    __atomic_store_n(&display_word,value,__ATOMIC_RELAXED);
}

/* On this paired core zero only disables the override. No new Hz or angle
 * can be set from menu, record-start, record-frame or display callbacks. */
static void use_native(void) {
    if (!g_active) return;
    release_pending = 1;
    publish_badge();
    if (!g_api->set_shutter_synchro(0)) {
        g_active = 0;
        release_pending = 0;
    }
}
