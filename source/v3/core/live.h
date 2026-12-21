/* Private B16L protocol. The browser can only stage a file and request an
 * operation. Active grades and SD records are never USB transfer targets. */
typedef struct {
    uint16_t magic, version, tick, style, epoch, ready; /* 0..10 */
    uint16_t request, ack, result, op, target, expected; /* 12..22 */
    uint16_t mode, parts, reserved[2]; /* 24 = 0 card, 1 preview, 2 stock */
    grade_t payload;
} live_page_t;
_Static_assert(offsetof(live_page_t,payload)==32 && sizeof(live_page_t)<=768,
               "private USB page must fit below ARIA");
#include "save_live.h"
static S5U_CODE void live_tick(volatile live_page_t *p, uint8_t style, int standby)
{
    volatile colour_state_t *s=COLOUR_STATE;
    style_bank_t *bank=s->bank;
    if (!bank) return;
    unsigned i=0;
    while(i<STYLE_COUNT && style_ids[i]!=style) ++i;
    int ready=standby && i<STYLE_COUNT && !aria_owns(style);
    if (p->style!=style || p->ready!=ready) {
        ++p->epoch; p->parts=0;
        if (p->style!=style && s->preview) {
            __atomic_store_n(&s->preview,NULL,__ATOMIC_RELEASE);
            p->mode=0;
        }
    }
    p->style=style;
    p->ready=(uint16_t)ready;
    p->version=0x0109;
    ++p->tick;
    p->magic=0xb616;
    uint16_t seq=__atomic_load_n(&p->request,__ATOMIC_ACQUIRE);
    if (!seq || seq==p->ack) return;
    unsigned op=p->op;
    p->result=0xffff;
    if (!ready || p->target!=style || p->expected!=p->epoch) goto done;
    unsigned parts=p->parts;
    p->parts=0;
    if (op==6 || op==7) {
        /* Two fixed blocks, bound to the active preview by its CRC. */
        if (p->mode!=1 || (op==7 && parts!=1)) goto done;
        const volatile uint32_t *from=(const volatile uint32_t *)&p->payload;
        for (unsigned j=0;j<128;++j) RECIPE[(op-6)*128+j]=from[j];
        p->parts=op==6?1:2;
        p->result=1;
    } else if (op==8 || op==9) {
        if (op==8) {
            save_head_t head;
            scan_saves(style,NULL,&head);
            if (!head.generation) {p->result=2;goto done;}
            char path[]="A:\\S5PLUG\\BAYER00.SVA";
            save_path(path,style,head.side);
            save_record_t *r=(save_record_t *)(uintptr_t)S5U_STAGE2_CFG_BUF_ADDR;
            if (read_record(path,r)!=1 || r->generation!=head.generation || r->crc!=record_crc(r)) goto done;
            if (r->magic==OLD_MAGIC) {p->result=2;goto done;}
            for (unsigned j=0;j<256;++j) RECIPE[j]=r->recipe[j];
            p->parts=3;
        } else if (parts!=3) goto done;
        volatile uint32_t *to=(volatile uint32_t *)&p->payload;
        for (unsigned j=0;j<128;++j) to[j]=RECIPE[(op-8)*128+j];
        p->result=1;
    } else if (op==1) {
        const grade_t *g=grade_for(style);
        if(g) {
            volatile uint32_t *to=(volatile uint32_t *)&p->payload;
            const uint32_t *from=(const uint32_t *)g;
            for(unsigned j=0;j<128;++j)to[j]=from[j];
        }
        p->result=g?1:2;
    } else if(op==5) {
        const grade_t *g=__atomic_load_n(&s->preview,__ATOMIC_ACQUIRE);
        if (!g || p->mode!=1 || parts!=2 ||
            g->crc!=s5p_crc32((const uint8_t *)g,508) || !s->validate(g,style) ||
            p->request!=seq || p->op!=op || p->target!=style || p->expected!=p->epoch ||
            !LIVE_STILL_READY(style)) goto done;
        p->result=save_live(g,style,i);
        if (p->result==1) {
            __atomic_store_n(&s->preview,NULL,__ATOMIC_RELEASE);
            p->mode=0;
            commit_looks();
        }
    } else if(op>=2 && op<=4) {
        grade_t *next=NULL;
        if (op!=3) {
            next=&bank->preview[s->preview==&bank->preview[0]];
            if (op==2) {
                uint32_t *to=(uint32_t *)next;
                const volatile uint32_t *from=(const volatile uint32_t *)&p->payload;
                for(unsigned j=0;j<128;++j)to[j]=from[j];
                if(next->crc!=s5p_crc32((uint8_t*)next,508) || !s->validate(next,style))goto done;
            } else {
                next->look.target_style=style;
                next->look.enable=0;
            }
        }
        if(p->request!=seq || p->op!=op || p->target!=style || p->expected!=p->epoch ||
           !LIVE_STILL_READY(style))goto done;
        __atomic_store_n(&s->preview,next,__ATOMIC_RELEASE);
        p->mode=op==2?1:op==4?2:0;
        commit_looks();
        p->result=1;
    }
done:
    __atomic_store_n(&p->ack,seq,__ATOMIC_RELEASE);
}
