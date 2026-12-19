/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * One handoff from the board allocator to the kernel storage worker.
 * Scope: the entry contract and the current firmware's participating producers.
 * This is not a hardware SMMU audit of unrelated peripherals.
 */
#pragma once
#include "PlrReceipt.h"
#define PLR_LIFE_AT 0x480
#define PLR_LIFE_TAG 0x324546494c524c50ULL
#define PLR_PANEL_AT 0xfc800000ULL
#define PLR_PANEL_LEN 0x02b00000ULL
#define PLR_LIFE_BYTES 8659980407ULL
typedef struct {
    uint64_t tag,epoch,key,offered,clean,streamBytes,requests,usbRx,usbTx,closed,entered;
    uint64_t starts[PLR_FW_COUNT],sizes[PLR_FW_COUNT];
    uint64_t journalCrc,treeCrc,leaseCrc;
} PlrLifetime;
static inline uint64_t PlrLifeCrc(const PlrLifetime *v){
    const uint8_t *p=(const uint8_t *)v;
    uint32_t sum=~0u;
    for(size_t i=0;i<__builtin_offsetof(PlrLifetime,leaseCrc);i++){
        sum^=p[i];
        for(unsigned j=0;j<8;j++) sum=(sum>>1)^(0xedb88320u&(0u-(sum&1u)));
    }
    return ~sum;
}
static inline int PlrLifeReady(const PlrLifetime *v){
    return v && v->tag==PLR_LIFE_TAG && v->epoch && v->key &&
        v->offered==PLR_RECEIPT_ALL && v->clean==PLR_RECEIPT_ALL &&
        v->streamBytes==PLR_LIFE_BYTES && v->requests==8262 && v->closed==1 &&
        v->usbRx && v->usbTx && v->usbRx<=0x100000000ULL-1048576 &&
        v->usbTx<=0x100000000ULL-1048576 &&
        (v->usbTx+1048576<=v->usbRx || v->usbRx+1048576<=v->usbTx);
}
