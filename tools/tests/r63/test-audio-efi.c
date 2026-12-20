// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test only. The generated ADT walker and production reservation paths
// are compiled before this file. Boot service and CPU callbacks record calls.
static uint64_t parse(const uint8_t *p,size_t n) {
    UINTN a=MAX_UINTN,b=a,c=a,d=a,e=a,f=a,g=a,h=a,off=0;
    UINT64 size=0; BOOLEAN packed=0;
    PlrAudioOffset=MAX_UINTN;
    assert(AdtNode(p,n,&off,0,3,&a,&b,&c,&d,&e,&size,&packed,&f,&g,&h) && off==n);
    return PlrAudioOffset;
}
typedef struct {uint64_t type,at,virt,pages,attr,pad;} Desc;
static void tree(void) {
    // Empty root, one chosen node holding "name" and two optional properties.
    uint8_t data[260]={0};
    data[4]=1;
    data[8]=2;
    memcpy(data+16,"name",5);
    data[48]=7;
    memcpy(data+52,"chosen",7);
    memcpy(data+60,PLR_AUDIO_PROPERTY,sizeof(PLR_AUDIO_PROPERTY));
    data[92]=64;
    assert(parse(data,160)==96);
    data[159]=1; assert(!parse(data,160)); data[159]=0;
    data[92]=63; assert(!parse(data,160)); data[92]=64;
    data[52]='x';assert(!parse(data,160));data[52]='c';
    data[8]=3;
    memcpy(data+160,data+60,100);
    assert(!parse(data,260));
    data[8]=1;assert(parse(data,60)==MAX_UINTN);
    assert(!PlrAudioReserveDma(heap) && !calls);
    data[8]=2;assert(parse(data,160)==96);
}
static void lease(unsigned mode) {
    next=0xbd001000;
    calls=releases=step=0;
    if (mode==1) next=UINT64_MAX;
    if (mode==2) next=heap+4096;
    if (mode==3) next=0xc223f000;
    if (mode==4) next+=8;
    uint64_t pool=PlrAudioReserveDma(heap);
    assert(calls==1);
    if (mode && mode<=4) { assert(!pool && releases==(mode!=1) && !step);return; }
    assert(pool==next && !releases);
    PlrAudioLease r={PLR_AUDIO_TAG,12,34,heap,pool,PlrAudioPdBytes,PlrAudioPoolBytes,0,0,0,0};
    assert(plrAudioRpcBase(&r)==0xbd004000 && plrAudioLayout(&r));
    PlrLifetime life={.usbRx=0x85000000,.usbTx=0x88000000};
    for (unsigned i=0;i<40;++i) { life.starts[i]=0x100000000ULL+i*0x100000;life.sizes[i]=0x100000; }
    uint64_t xnu=0x200000000ULL;
    Desc map[]={{0,heap,0,768,8,0},{0,pool,0,100,8,0},{0,pool+100*4096,0,111,8,0}};
    if (mode==5) map[1].type=7;
    if (mode==6) ++map[1].pages;
    if (mode==7) --map[1].pages;
    if (mode==8) map[0].attr=0;
    if (mode==9) map[1].attr|=1ULL<<63;
    if (mode==10) map[2].attr|=0x20000;
    if (mode==11) life.starts[39]=pool;
    if (mode==12) life.usbTx=pool;
    if (mode==13) life.usbRx=heap;
    if (mode==14) xnu=pool-4096;
    if (mode==15) life.starts[11]=UINT64_MAX;
    inaccessible=mode==16?pool:mode==17?heap:0;
    if (mode==18) map[1].pages=UINT64_MAX;
    assert(!plrAudioCoverage(&r,map,sizeof(map)-1,sizeof(Desc),1));
    assert(!plrAudioCoverage(&r,map,sizeof(map),32,1));
    assert(!plrAudioCoverage(&r,map,sizeof(map),sizeof(Desc),2));
    r.rawCount=plrAudioCoverage(&r,map,sizeof(map),sizeof(Desc),1);
    if (mode==19) map[1].type=7;
    if (mode==5) map[1].type=0;
    PlrAudioSeal(&r,&life,xnu,0x30000,map,sizeof(map),sizeof(Desc),1);
    uint64_t pair[2]={heap,PlrAudioPdBytes};
    assert(plrAudioBound(&r,12,34,pair,16)==!mode && step==(mode?0:2));
    if (mode) return;
    assert(r.flags==31 && r.rawCount==3 && r.finalCount==3);
    assert(!plrAudioBound(&r,12,35,pair,16));
    assert(!plrAudioBound(&r,11,34,pair,16));
    assert(!plrAudioBound(&r,12,34,pair,15));
    for (unsigned i=0;i<sizeof(r);++i) {
        unsigned char *p=(unsigned char *)&r+i;
        *p^=1;assert(!plrAudioBound(&r,12,34,pair,16));*p^=1;
    }
}
int main(void) {
    tree();
    for (unsigned i=0;i<20;++i) lease(i);
    puts("PASS generated ADT optional slot, real reservation/seal, 20 EFI cases, 64 receipt mutations, stale key");
}
