/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef PLR_FW_WIRE_H
#define PLR_FW_WIRE_H
#include <stddef.h>
#include <stdint.h>

/* Version 1 pins the compact 22G100 three-volume ABI. Integers are LE.
 * This record conveys no right to map a PA. CRC is for corruption only. */
#define PLR_FW_PROPERTY "plr-volume-reservations"
#define PLR_FW_BYTES 4096u
#define PLR_FW_GRANULE 16384u
#define PLR_FW_XNU (4ULL << 30)
#define PLR_FW_COUNT 40u
#define PLR_FW_IMAGES 38u
#define PLR_FW_STRIDE 64u
#define PLR_FW_HEADER 64u
#define PLR_FW_CRC_AT 56u
#define PLR_FW_VERSION 1u
#define PLR_FW_TAG 0x315256524c50584eULL /* "NXPLRVR1" */
typedef struct {
    uint64_t at, bytes;
    uint32_t slot, use;
} PLR_FW_RANGE;
typedef struct {
    uint64_t epoch, xnuBase, xnuBytes;
    uint32_t count;
    PLR_FW_RANGE ranges[PLR_FW_COUNT];
} PLR_FW_LAYOUT;

static inline uint64_t PlrFwRead(const uint8_t *p, unsigned n) {
    uint64_t x=0;
    for(unsigned i=0;i<n;i++) x |= (uint64_t)p[i]<<(8*i);
    return x;
}
static inline void PlrFwWrite(uint8_t *p,unsigned n,uint64_t x) {
    for(unsigned i=0;i<n;i++) p[i]=(uint8_t)(x>>(8*i));
}
static inline uint32_t PlrFwCrc(const uint8_t *p) {
    uint32_t x=(uint32_t)-1;
    for(unsigned i=0;i<PLR_FW_BYTES;i++) {
        if(i<PLR_FW_CRC_AT || i>=PLR_FW_CRC_AT+4) x^=p[i];
        for(unsigned j=0;j<8;j++) x=(x>>1)^(0xedb88320u & (0u-(x&1u)));
    }
    return ~x;
}
#endif
