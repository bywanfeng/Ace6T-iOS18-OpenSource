/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include "PlrReserve.h"
#include "PlrCarveout.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Operate only on the private copy of the ADT passed to XNU. */
uint8_t *PlrTreeCarveouts(uint8_t *,size_t);
int PlrWriteSlot(uint8_t *,size_t,const PlrDescriptor *,size_t,const PlrAllocation *,const PlrSpec *,size_t *);
int PlrTreeCommit(uint8_t *,size_t,const PlrDescriptor *,size_t,const PlrAllocation *,const PlrSpec *);
#ifdef __cplusplus
}
#endif
