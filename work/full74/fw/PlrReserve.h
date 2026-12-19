/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include "PlrWire.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {uint64_t start,length;uint32_t type;} PlrDescriptor;
typedef struct {uint64_t n,size;uint8_t sha[32];} PlrSpec;
/* Descriptors must be the complete memory map. Allocation supplies the
 * exact pages or returns failure without ownership. All addresses are PA. */
typedef struct {
    void *owner;
    int (*reserve)(void *,uint64_t,uint64_t);
    int (*release)(void *,uint64_t,uint64_t);
} PlrPageOps;
typedef struct {uint64_t at,size;} PlrSpan;
typedef struct {
    PLR_FW_LAYOUT plan;
    uint64_t pending;
} PlrAllocation;
int PlrAllocate(const PlrDescriptor *,size_t,PlrSpan,PlrSpan,uint64_t,const PlrSpec *,PlrPageOps,PlrAllocation *);
int PlrRollback(PlrAllocation *,PlrPageOps);
int PlrSeal(const PlrDescriptor *,size_t,const PlrAllocation *,const PlrSpec *,uint8_t *,size_t);
#ifdef __cplusplus
}
#endif
