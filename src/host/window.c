// SPDX-License-Identifier: BSD-2-Clause-Patent
// Reuse DarwinBoot Test/test-memory-window.py C harness (98f528d).

#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t UINT8; typedef uint32_t UINT32; typedef uint64_t UINT64;
typedef size_t UINTN; typedef int BOOLEAN;
#define STATIC static
#define CONST const
#define VOID void
#define TRUE 1
#define FALSE 0
#define MAX_UINT64 UINT64_MAX
#define EFI_PAGE_SIZE 4096
enum { EfiReservedMemoryType, EfiLoaderCode, EfiLoaderData, EfiBootServicesCode, EfiBootServicesData,
       EfiRuntimeServicesCode, EfiRuntimeServicesData, EfiConventionalMemory };
typedef struct { UINT32 Type; UINT64 PhysicalStart; UINT64 VirtualStart; UINT64 NumberOfPages; UINT64 Attribute; } EFI_MEMORY_DESCRIPTOR;
static UINT64 ReadUnaligned64(const UINT64 *p) { UINT64 v; memcpy(&v, p, 8); return v; }
static void WriteUnaligned64(UINT64 *p, UINT64 v) { memcpy(p, &v, 8); }
#include "MemoryWindow.h"
UINT64 start(const void *map, size_t size, size_t stride, UINT64 offset, UINT64 head, UINT64 window,
             UINT64 skip_usable, UINT64 skip_address, UINT64 *usable) {
  return DarwinWindowStart(map, size, stride, 0x200000, offset, head, window, skip_usable, skip_address, usable);
}
size_t exclusions(const void *map, size_t size, size_t stride, UINT64 base, UINT64 window, UINT8 *table,
                  size_t capacity, UINT64 *excluded) {
  return DarwinWindowExclusions(map, size, stride, base, window, table, capacity, excluded);
}
UINT64 run_end(const void *map, size_t size, size_t stride, int free_only, UINT64 address, UINT64 limit) {
  return DarwinRunEnd(map, size, stride, free_only, address, limit);
}
UINT64 reserve(UINT64 window) { return DARWIN_WINDOW_RESERVE(window); }

#include "WindowSize.h"
int legal(UINT64 bytes){ return DarwinWindowSizeValid(bytes); }
size_t outside(const void *map,size_t size,size_t stride,UINT64 base,UINT64 window,UINT8 *table,
               size_t capacity,UINT64 *sum){
 return DarwinOutsideRanges(map,size,stride,base,window,65536,1048576,table,capacity,sum);
}
