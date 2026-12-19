/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include "PlrTree.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    void *ctx;
    uint8_t *(*map)(void *,uint32_t,uint64_t,uint64_t);
    int (*read)(void *,uint32_t,uint64_t,uint8_t *,size_t);
    int (*sha)(const void *,size_t,uint8_t[32]);
    int (*flush)(void *,uint32_t,uint8_t *,size_t);
} PlrStreamOps;
typedef struct {uint64_t bytes,epoch;uint32_t messages,ready;} PlrTransfer;
int PlrReceive(const PlrAllocation *,const PlrSpec *,PlrStreamOps,PlrTransfer *);
int PlrTreeCommitAt(uint8_t *,size_t,const PlrDescriptor *,size_t,const PlrAllocation *,const PlrSpec *,const PlrTransfer *,size_t *);
int PlrCommitReceived(uint8_t *,size_t,const PlrDescriptor *,size_t,const PlrAllocation *,const PlrSpec *,const PlrTransfer *);
#ifdef __cplusplus
}
#endif
