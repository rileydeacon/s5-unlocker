/* B6G2. Called only from the post-builder hook, never from YC dispatch. */
static S5U_CODE void relative_yc(const volatile s5p_cinelook_t *cl, volatile uint32_t *dst)
{
    uint32_t gains = dst[2], out = 0;
    for (unsigned pair=0; pair<2; ++pair) {
        uint32_t in = dst[pair], word = 0;
        for (unsigned j=0; j<2; ++j) {
            unsigned i = pair*2+j;
            int m = (int16_t)(in >> (16*j)) + cl->chroma_mat[i];
            if (m < -512) m = -512;
            if (m > 512) m = 512;
            word |= (uint32_t)(uint16_t)m << (16*j);
            unsigned factor = cl->chroma_sat[i] + 256u*(uint8_t)cl->luma16_lo[i];
            unsigned s = (((gains >> (8*i)) & 255u)*factor + 5000u)/10000u;
            out |= (s > 255u ? 255u : s) << (8*i);
        }
        dst[pair] = word;
    }
    dst[2] = out;
}
