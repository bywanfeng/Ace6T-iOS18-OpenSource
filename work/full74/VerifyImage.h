// SPDX-License-Identifier: BSD-2-Clause-Patent
// Verify the embedded source first. Verify high mappings only on return.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <arm_acle.h>
#include "Layout.h"
#define WINDOW_PA 0xa8800000ULL
#define META_PA 0xa8700000ULL
_Static_assert(WINDOW_PA+FAT_BYTES==STOCK,"FAT boundary");
_Static_assert(META_PA+32<=WINDOW_PA,"metadata boundary");
static int verify_loaded(void) {
  const volatile uint64_t *meta=(const volatile uint64_t*)META_PA;
  if(meta[0]!=0x504c524641543031ULL || meta[1]!=FAT_BYTES || meta[2]!=BUILD_NONCE ||
     meta[3]!=FAT_CRC || !BUILD_NONCE)return 0;
  uint64_t features=0;
  __asm__ volatile("mrs %0,id_aa64isar0_el1":"=r"(features));
  if(!((features>>16)&15))return 0;
  // ACLE CRC32D uses the IEEE polynomial. The host binds all bytes by SHA256.
  // Reject a damaged transfer before trying either executable.
  const uint64_t *p=(const uint64_t*)WINDOW_PA;
  uint32_t crc=~0u;
  for(size_t i=0;i<FAT_BYTES/8;i++)crc=__crc32d(crc,p[i]);
  if((~crc)!=FAT_CRC)return 0;
  p=(const uint64_t*)STOCK;
  crc=~0u;
  for(size_t i=0;i<STOCK_BYTES/8;i++)crc=__crc32d(crc,p[i]);
  if((~crc)!=STOCK_CRC)return 0;
  return 1;
}
