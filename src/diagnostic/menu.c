/* PLR110 host diagnostic experiment. No payload, storage, variable, network or reset APIs.
 * Interface layouts provided by the ios-macan loader header, pinned in build-diagnostic.sh.
 * All ranges are observations. No allocation or dereference of candidate physical addresses. */
#include "efi.h"
typedef struct { uint16_t scan, ch; } key;
typedef struct input { void *reset; efi_status (*read)(struct input *,key *); void *event; } input;
static _Alignas(16) uint8_t descriptors[128*1024];
static const efi_guid gop_id=EFI_GOP_GUID;
static const uint64_t limit_lo=0x8c0000000ULL, limit_hi=0xc00000000ULL;
#define BAD (EFI_ERROR_BIT | 2)
#define NOT_READY (EFI_ERROR_BIT | 6)
static void say(efi_system_table *t,const char *s) {
    char16 out[96]; unsigned i=0;
    while(*s && i<95) out[i++]=(uint8_t)*s++;
    out[i]=0; t->con_out->output_string(t->con_out,out);
}
static void num(efi_system_table *t,uint64_t n) {
    char s[24]; unsigned i=sizeof(s)-1;s[i]=0;
    do { s[--i]='0'+n%10; n/=10; } while(n);
    say(t,s+i);
}
static void inspect(efi_system_table *t) {
    efi_boot_services *b=t->bs;
    void *p=0;
    if (b->locate_protocol && b->locate_protocol(&gop_id,0,&p)==0 && p &&
        ((efi_gop*)p)->mode && ((efi_gop*)p)->mode->info &&
        ((efi_gop*)p)->mode->info_size>=sizeof(efi_gop_mode_info)) {
        efi_gop_mode_info *i=((efi_gop*)p)->mode->info;
        say(t,"GOP ");num(t,i->width);say(t,"x");num(t,i->height);
        say(t," stride ");num(t,i->pixels_per_scanline);say(t,"\r\n");
    } else say(t,"GOP unavailable\r\n");
    uint64_t size=sizeof(descriptors),cookie=0,step=0,best=0;
    uint32_t ver=0;
    if(!b->get_memory_map || b->get_memory_map(&size,descriptors,&cookie,&step,&ver)!=0 ||
       step<sizeof(efi_memory_descriptor) || step%8 || size>sizeof(descriptors) ||
       !size || size%step || ver!=1) {say(t,"Memory map unavailable\r\n");return;}
    for(uint64_t off=0;off<size;off+=step){
        const efi_memory_descriptor *d=(const efi_memory_descriptor*)(descriptors+off);
        uint64_t start=d->phys_start;
        if(d->type!=EfiConventionalMemory || (start & 4095) ||
            d->pages>((~(uint64_t)0-start)>>12) || (d->attribute>>63))continue;
        uint64_t end=start+(d->pages<<12);
        if(start<limit_lo)start=limit_lo;
        if(end>limit_hi)end=limit_hi;
        if(end>start && end-start>best)best=end-start;
    }
    say(t,"Largest single free descriptor in high DDR: ");
    num(t,best>>20);say(t," MiB (unverified)\r\n");
}
efi_status EFIAPI efi_main(efi_handle image,efi_system_table *t) {
    (void)image;
    if(!t || t->hdr.signature!=0x5453595320494249ULL || !t->bs ||
       !t->con_out || !t->con_out->output_string)return BAD;
    say(t,"Ace 6T | PLR110 | diagnostic only\r\n");
    inspect(t);
    say(t,"Up/Down refresh   Enter/Esc return   Timeout 15s\r\n");
    input *in=t->con_in;
    if(!in || !in->read || !t->bs->stall)return 0;
    for(unsigned k=0;k<300;k++) {
        key a={0,0};
        efi_status r=in->read(in,&a);
        if(r==0){
            if(a.scan==23 || a.ch==13)break;
            if(a.scan==1 || a.scan==2)inspect(t);
        }else if(r!=NOT_READY)break;
        if(t->bs->stall(50000)!=0)break;
    }
    say(t,"Returning to caller\r\n");return 0;
}
