/* Private extension of the E9 setter. Old cores reject this out-of-range
 * request before changing anything. Zero angle leaves the native dial alone. */
#define RELATIVE_FLAG 0x80000000u
#define RELATIVE_HZ_MASK 0x7fffu
#define RELATIVE_ANGLE(v) ((uint16_t)(((v) & ~RELATIVE_FLAG) >> 15))
#define RELATIVE_REQUEST(hz,angle) (RELATIVE_FLAG | ((uint32_t)(angle)<<15) | (hz))
