/* Fixed per-style pair. Never write the original .BIN or the newest good copy.
 * The generation and the grade data (excluding its own CRC) are covered by the outer CRC. */
typedef struct {
    uint32_t magic, generation;
    grade_t grade;
    uint32_t recipe[256];
    uint32_t crc;
} save_record_t;
#define OLD_MAGIC 0x31565342u
#define SAVE_MAGIC 0x32565342u /* BSV2 */
#define RECIPE ((uint32_t *)((uintptr_t)S5U_STAGE2_CFG_BUF_ADDR+2048u))
/* Exclude embedded checksums so valid data does not have a constant residue. */
static S5U_CODE uint32_t record_crc(const save_record_t *r)
{
    uint32_t c=s5p_crc32((const uint8_t *)r,516);
    return r->magic==OLD_MAGIC ? c : c ^ r->recipe[255];
}
_Static_assert(sizeof(save_record_t)==1548 && sizeof(save_record_t)<=2048 && S5U_STAGE2_CFG_BUF_CAP>=3072,"save scratch");
typedef struct { uint32_t generation, grade_crc; int side, blocked, present; } save_head_t;

static S5U_CODE void save_path(char *path, uint8_t style, int side)
{
    path[0]=COLOUR_STATE->drive;
    path[15]=(char)('0'+style/10);
    path[16]=(char)('0'+style%10);
    path[20]=(char)('A'+side);
}

/* Strict reads for this pair. A failed read can never authorize replacement. */
static S5U_CODE int read_record(char *path, save_record_t *r)
{
    uint32_t mount=0, fd=0, got=0;
    const char *rel=NULL;
    uint64_t size=0;
    if (FW29_PARSE_PATH(path,&mount,&rel,NULL) || !mount) return -1;
    uint32_t rc=FW29_SD_OPEN(mount,&fd,rel,0,2,0);
    if (rc) return rc==0xA405u || rc==0xA406u ? 0 : -1;
    int ok=!FW29_SD_SIZE(fd,&size) && size<=sizeof(*r);
    if (ok && size) {
        got=(uint32_t)size;
        ok=!FW29_SD_READ(fd,(uint8_t *)r,got,&got,0,NULL) && got==size;
    }
    if (FW29_SD_CLOSE(fd,0) || !ok) return -1;
    if (!size) return 2;
    if (size<4) return -1;
    if (r->magic==OLD_MAGIC) {
        if (size!=524) return 2;
        r->crc=r->recipe[0];
        return 1;
    }
    if (r->magic!=SAVE_MAGIC) return -1;
    return size==sizeof(*r) ? 1 : 2;
}

static S5U_CODE void copy_grade(grade_t *to,const grade_t *from)
{
    for (unsigned j=0;j<sizeof(*to);++j) ((uint8_t *)to)[j]=((const uint8_t *)from)[j];
}

static S5U_CODE void scan_saves(uint8_t style, grade_t *dest, save_head_t *head)
{
    save_record_t *r=(save_record_t *)(uintptr_t)S5U_STAGE2_CFG_BUF_ADDR;
    char path[]="A:\\S5PLUG\\BAYER00.SVA";
    head->generation=0;
    head->side=1;
    head->blocked=0;
    head->present=0;
    for (int side=0;side<2;++side) {
        save_path(path,style,side);
        int rc=read_record(path,r);
        if (rc<0) head->blocked=1;
        if (rc>0) head->present|=1<<side;
        if (rc!=1 || !r->generation ||
            r->crc!=record_crc(r) ||
            (r->magic==SAVE_MAGIC && (r->recipe[127]!=r->grade.crc ||
             r->recipe[255]!=s5p_crc32((uint8_t *)r->recipe,1020))) ||
            r->grade.crc!=s5p_crc32((uint8_t *)&r->grade,508) ||
            !COLOUR_STATE->validate(&r->grade,style)) continue;
        if (r->generation==head->generation) head->blocked=1;
        if (r->generation<=head->generation) continue;
        head->side=side;
        head->generation=r->generation;
        head->grade_crc=r->grade.crc;
        if (dest) copy_grade(dest,&r->grade);
    }
}
