/* FW 2.9 private trial, based on fn-off-gesture.csv. No writes to input state.
 * Fn2 = 0 (up), 1 (pressed), 2 (long hold). D1 decreases turning right.
 * These are snapshots, not queued events. Never carry a delta over a boundary. */
typedef struct {
    uint16_t key, assignment, other, rear;
} controls_t;

#ifdef S5U_CAMERA
static controls_t controls(void) {
    controls_t s;
    s.key = *(const volatile uint16_t *)(uintptr_t)0x08AA82C2u;
    s.assignment = *(const volatile uint16_t *)(uintptr_t)0x08CC54EEu;
    s.other = *(const volatile uint16_t *)(uintptr_t)0x08AA81A2u;
    s.rear = *(const volatile uint16_t *)(uintptr_t)0x08AA81A4u;
    return s;
}
#else
static controls_t controls(void);
#endif

static controls_t previous_input;
static uint8_t released;
static volatile uint8_t editing;
static void cancel_gesture(void) {
    editing = 0;
    released = 0;
}

static int rear_step(void) {
    controls_t s = controls();
    if (s.assignment != 256u || s.key > 2u) {
        cancel_gesture();
        return 0;
    }
    if (!s.key) {
        editing = 0;
        released = 1;
        previous_input = s;
        return 0;
    }
    if (!released) return 0;
    /* Require a distinct press, and reject a missed release or mixed controls. */
    uint16_t diff = (uint16_t)(previous_input.rear - s.rear);
    int delta = diff <= 32767u ? (int)diff : (int)diff - 65536;
    if (s.other != previous_input.other || delta < -8 || delta > 8 ||
        (!editing && (s.key != 1u || delta)) ||
        (previous_input.key == 2u && s.key == 1u)) {
        cancel_gesture();
        return 0;
    }
    previous_input = s;
    editing = 1;
    return delta;
}

/* Confirm the same gesture is still down immediately before a change.
 * A subsequent dial tick belongs to the next poll. */
static int still_held(void) {
    controls_t s = controls();
    return s.assignment == 256u && s.key >= previous_input.key &&
           s.key <= 2u && s.other == previous_input.other;
}
