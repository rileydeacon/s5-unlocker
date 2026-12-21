/* Called only by the preview worker. Use the plugin drive, never a fallback.
 * 1 verified, 5 refused before writing, 6 outcome uncertain. */
static S5U_CODE unsigned save_live(const grade_t *g, uint8_t style, unsigned i)
{
    style_bank_t *bank=COLOUR_STATE->bank;
    if (COLOUR_STATE->save_uncertain) return 6;
    save_head_t head;
    scan_saves(style,NULL,&head);
    if (head.blocked || head.generation==UINT32_MAX ||
        (!!head.generation != !!(COLOUR_STATE->saved_styles & (1u<<i))) ||
        (head.generation && (!(bank->valid & (1u<<i)) || head.grade_crc!=bank->grade[i].crc)))
        return 5;
    char path[]="A:\\S5PLUG\\BAYER00.SVA";
    save_path(path,style,1-head.side);
    save_record_t *r=(save_record_t *)(uintptr_t)S5U_STAGE2_CFG_BUF_ADDR;
    r->magic=SAVE_MAGIC;
    r->generation=head.generation+1;
    copy_grade(&r->grade,g);
    for (unsigned j=0;j<256;++j) r->recipe[j]=RECIPE[j];
    if (r->recipe[127]!=g->crc || r->recipe[255]!=s5p_crc32((uint8_t *)r->recipe,1020)) return 5;
    uint32_t crc=record_crc(r);
    r->crc=crc;
    uint32_t drive=0,fd=0,stat[2]={0,0};
    const char *rel=NULL;
    uint16_t flag=0;
    if (FW29_FS_PARSE_PATH(path,&drive,&rel,&flag) || !LIVE_STILL_READY(style)) return 5;
    uint32_t rc=FW29_FS_OPEN(drive,&fd,rel,FW29_FS_MODE_CREATE_NEW);
    if (rc==FW29_FS_EXISTS && (head.present & (1<<(1-head.side))) && LIVE_STILL_READY(style)) {
        fd=0;
        rc=FW29_FS_OPEN(drive,&fd,rel,2u); /* existing, write only */
    }
    if (rc) return 5;
    COLOUR_STATE->save_uncertain=1;
    int ok=LIVE_STILL_READY(style) && !FW29_FS_SEEK(fd,0,1) &&
        !FW29_FS_WRITE(fd,(uint8_t *)r,0,sizeof(*r),0,stat) && stat[1]==sizeof(*r);
    if (FW29_FS_CLOSE(fd,0) || !ok) return 6;
    /* Do not allow an unchanged DMA buffer to pass verification. */
    for (unsigned j=0;j<sizeof(*r);++j) ((volatile uint8_t *)r)[j]=0;
    if (read_record(path,r)!=1 || r->generation!=head.generation+1 ||
        r->magic!=SAVE_MAGIC || r->crc!=crc || record_crc(r)!=crc) return 6;
    for (unsigned j=0;j<256;++j) if (r->recipe[j]!=RECIPE[j]) return 6;
    for (unsigned j=0;j<sizeof(*g);++j)
        if (((const uint8_t *)&r->grade)[j]!=((const uint8_t *)g)[j]) return 6;
    /* Preview still masks this bank entry until the release store in live_tick. */
    copy_grade(&bank->grade[i],g);
    bank->rejected&=~(1u<<i);
    bank->valid|=1u<<i;
    COLOUR_STATE->saved_styles|=1u<<i;
    COLOUR_STATE->save_uncertain=0;
    return 1;
}
