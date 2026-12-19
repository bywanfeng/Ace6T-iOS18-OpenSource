// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Published only on the read-only RAM volume, valid through Boot Services.
#define PLR_BORROW_GUID {0x44218b44,0x7e22,0x4faf,{0xa8,0x91,0x07,0x6f,0x1a,0xa0,0x3c,0x71}}
typedef struct {
    UINT64 Version, Base, Bytes, Offset, Length;
    UINT8 Sha256[32];
} PLR_BORROW;
