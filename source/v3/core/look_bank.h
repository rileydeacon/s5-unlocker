/* Only ARIA can stage slot zero. Publish after successful initialization. */
S5U_CODE int s5u_stage_look(const s5p_cinelook_t *cfg)
{
    volatile s5p_cinelook_t *slot=S5U_V12_CINELOOK_SLOT(0);
    if (!cfg || cfg->enable!=1 || (cfg->target_style!=10 && cfg->target_style!=30) || cfg->slot_idx ||
        cfg->apply_luma16 || cfg->nr_off || slot->enable || slot->pad_16axis[0])
        return S5P_ERR_CONFLICT;
    if (prepare_look_stages(0)) return S5P_ERR_INIT_FAIL;
    const uint8_t *src=(const uint8_t *)cfg;
    volatile uint8_t *dst=(volatile uint8_t *)slot;
    /* Byte zero is enable. Readers ignore the slot throughout the copy. */
    for (unsigned i=1; i<sizeof(*cfg); ++i) dst[i]=src[i];
    slot->pad_16axis[0]=1;
    return S5P_OK;
}

S5U_CODE void s5u_finish_looks(int success)
{
    volatile s5p_cinelook_t *slot=S5U_V12_CINELOOK_SLOT(0);
    if (!slot->pad_16axis[0]) return;
    slot->pad_16axis[0]=0;
    if (success) {
        __atomic_store_n(&slot->enable,1,__ATOMIC_RELEASE);
        commit_looks();
    }
}
