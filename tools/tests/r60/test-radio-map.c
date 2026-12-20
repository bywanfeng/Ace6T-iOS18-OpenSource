// SPDX-License-Identifier: BSD-2-Clause-Patent
// No memory at any reported physical address is touched.
#include "PlrRadioMap.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
_Static_assert(sizeof(PlrRadioMap)==144 && PLR_RMAP_AT+sizeof(PlrRadioMap)==2048,"boot page");
_Static_assert(offsetof(PlrRadioMap,crc)==140,"checksum layout");
static void descriptor(unsigned char *p,uint32_t type,uint64_t start,uint64_t pages,uint64_t attr) {
    memcpy(p,&type,4); memcpy(p+8,&start,8); memcpy(p+24,&pages,8); memcpy(p+32,&attr,8);
}
static void reject(const unsigned char *p,size_t n,size_t stride,uint32_t ver) {
    PlrRadioMap r;
    plrRadioStart(&r);
    plrRadioScan(&r,0,p,n,stride,ver);
    for (unsigned i=0;i<8;i++) {
        assert((r.map[0][i].flags & PlrRadioInvalid) && !r.count[0]);
        assert(!plrRadioComplete(&r.map[0][i],i));
    }
}
static void consistency(void) {
    unsigned char handoff[4096] __attribute__((aligned(8)));
    memset(handoff,0x52,sizeof handoff);
    unsigned char raw[513], saved[513]; memset(raw,0xa9,sizeof raw);
    unsigned char *data=raw+1;
    for (unsigned i=0;i<8;i++) {
        PlrRadioSpan w=plrRadioWindows[i];
        assert(!(w.at%4096) && w.bytes && !(w.bytes%4096) && w.bytes/4096<65536);
        descriptor(data+64*i,0,w.at,w.bytes/4096,i<3?1:8);
        assert(plrRadioOverlaps(i,w.at,1));
        assert(plrRadioOverlaps(i,w.at-1,2));
        assert(plrRadioOverlaps(i,w.at+w.bytes-1,1));
        assert(!plrRadioOverlaps(i,w.at+w.bytes,UINT64_MAX));
        assert(!plrRadioOverlaps(i,w.at-1,1));
        assert(!plrRadioOverlaps(i,w.at,0));
    }
    memcpy(saved,raw,sizeof raw);
    PlrRadioMap record;
    plrRadioStart(&record);
    plrRadioScan(&record,0,data,512,64,1);
    plrRadioScan(&record,1,data,512,64,1);
    record.crc=plrRadioCrc(&record,37,42);
    assert(!memcmp(raw,saved,sizeof raw));
    assert(plrRadioValid(&record,37,42) && !plrRadioValid(&record,37,41) && !plrRadioValid(&record,36,42));
    assert(!plrRadioValid(&record,0,42) && !plrRadioValid(NULL,37,42));
    memcpy(handoff+PLR_RMAP_AT,&record,sizeof record);
    for (unsigned i=0;i<sizeof handoff;i++) if (i<PLR_RMAP_AT || i>=2048) assert(handoff[i]==0x52);
    for (unsigned i=0;i<sizeof(record)*8;i++) {
        PlrRadioMap changed=record;
        ((unsigned char *)&changed)[i/8]^=(unsigned char)(1u<<(i%8));
        assert(!plrRadioValid(&changed,37,42));
    }
    for (unsigned i=0;i<8;i++) {
        assert(plrRadioComplete(&record.map[0][i],i));
        assert(plrRadioComplete(&record.map[1][i],i));
    }
    // Same region in a transformed map, now partly conventional.
    descriptor(data+64*3,7,plrRadioWindows[3].at,0xd800,8);
    plrRadioScan(&record,1,data,512,64,1);
    assert(!plrRadioComplete(&record.map[1][3],3) && record.map[1][3].types==128);
    assert(plrRadioComplete(&record.map[0][3],3));
    // An EFI retry must clear all eight rows, even on a malformed map.
    plrRadioStart(&record);
    assert(!record.crc && !record.count[0] && !record.count[1]);
    for (unsigned i=0;i<8;i++) assert(!plrRadioComplete(&record.map[0][i],i));
    reject(NULL,40,40,1); reject(data,40,0,1); reject(data,39,39,1);
    reject(data,40,40,2); reject(data,39,40,1); reject(data,0,48,1);
    reject(data,40*2049,40,1); reject(data,8192,8192,1);
    descriptor(data,0,0x84a00001,1,0); reject(data,40,40,1);
    descriptor(data,0,0x84a00000,0,0); reject(data,40,40,1);
    descriptor(data,0,UINT64_MAX-4095,1,0); reject(data,40,40,1);
    descriptor(data,0,0x84a00000,UINT64_MAX,0); reject(data,40,40,1);
}
static void coverage(void) {
    unsigned char buf[144]={0};
    for (unsigned i=0;i<8;i++) {
        PlrRadioMap r;
        plrRadioStart(&r);
        const uint64_t start=plrRadioWindows[i].at, pages=plrRadioWindows[i].bytes/4096;
        for (uint64_t split=1;split<pages;split++) {
            descriptor(buf,0,start-4096,split+1,1);
            descriptor(buf+48,0,start+4096*split,pages-split+1,8);
            plrRadioScan(&r,0,buf,96,48,1);
            assert(plrRadioComplete(&r.map[0][i],i));
        }
        descriptor(buf,0,start,pages/2,1);
        descriptor(buf+48,0,start,pages/2,1);
        plrRadioScan(&r,0,buf,96,48,1);
        assert(!plrRadioComplete(&r.map[0][i],i));
        assert((r.map[0][i].flags & PlrRadioGap) && (r.map[0][i].flags & PlrRadioUnordered));
        descriptor(buf,0,start,pages,8);
        plrRadioScan(&r,0,buf,96,48,1);
        assert(!plrRadioComplete(&r.map[0][i],i) && (r.map[0][i].flags & PlrRadioOverlap));
        descriptor(buf,0,start,pages,1ULL<<63);
        plrRadioScan(&r,0,buf,48,48,1);
        assert(!plrRadioComplete(&r.map[0][i],i) && (r.map[0][i].flags & PlrRadioRuntime));
        for (unsigned type=1;type<=255;type++) {
            descriptor(buf,type,start,pages,8);
            plrRadioScan(&r,0,buf,48,48,1);
            assert(!plrRadioComplete(&r.map[0][i],i));
        }
    }
}
int main(void) {
    consistency(); coverage();
    puts("PASS C11 EFI summaries, 8 windows, all interior page splits, 1152 corrupted bits, retry, alias and bounds");
    return 0;
}
