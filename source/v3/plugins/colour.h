#ifndef S5_COLOUR_H
#define S5_COLOUR_H
#include "s5p_abi.h"

/* Private v1.7 init contract. The normal API and installed hook sizes stay unchanged. */
#define COLOUR_MINOR 7u
#define STYLE_COUNT 19u
#define B16_MAGIC 0x31473642u /* B6G1 */
typedef struct {
    uint32_t magic;
    uint32_t rises[3][24];
    s5p_cinelook_t look;
    uint32_t crc;
} grade_t;
_Static_assert(sizeof(grade_t)==512 && offsetof(grade_t,look)==292 &&
               offsetof(grade_t,crc)==508, "grade layout");
typedef struct {
    grade_t grade[STYLE_COUNT];
    grade_t preview[2];
    uint32_t valid;
    uint32_t rejected;
} style_bank_t;
typedef struct {
    s5p_hooks_t hooks;
    style_bank_t *bank;
    int (*valid)(const grade_t *, uint8_t);
} colour_init_t;
#endif
