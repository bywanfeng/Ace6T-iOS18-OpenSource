/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include "PlrReserve.h"

/* DarwinBoot 22G100 platform extension in the tail of its existing arguments
 * page. No new pointers; a receipt alone never confers the right to map a PA. */
#define PLR_RECEIPT_OFFSET 2048u
#define PLR_RECEIPT_BYTES 2048u
#define PLR_ARGS_PAGE 4096u
#define PLR_RECEIPT_TAG 0x315047524c50584eULL /* NXPLRGP1 */
#define PLR_RECEIPT_ROWS 80u
#define PLR_RECEIPT_STRIDE 24u
#define PLR_RECEIPT_CRC 72u
#define PLR_RECEIPT_ALL ((1ULL<<PLR_FW_COUNT)-1)
typedef struct {
    PlrPageOps pages;
    PlrSpan xnu,video;
    uint64_t epoch,live;
    unsigned count;
    PlrSpan held[PLR_FW_COUNT]; /* order of successful AllocatePages calls */
} PlrJournal;
typedef struct {
    uint64_t epoch;
    PlrSpan xnu,video;
    uint64_t physicalArgs;
    PLR_FW_RANGE held[PLR_FW_COUNT]; /* acquisition order */
} PlrReceipt;
#ifdef __cplusplus
extern "C" {
#endif
int PlrJournalInit(PlrJournal *,PlrPageOps,PlrSpan,PlrSpan,uint64_t);
PlrPageOps PlrJournalOps(PlrJournal *);
/* Commit only after successful PlrBootFinish. Repeat with each new final map.
 * args must reference the full 4 KiB reserved arguments page. No EFI calls. */
int PlrWriteReceipt(const PlrJournal *,const PlrAllocation *,const PlrDescriptor *,size_t,
                    void *args,size_t bytes,uint64_t physicalArgs);
int PlrReadReceipt(const void *args,size_t bytes,uint64_t physicalArgs,PlrReceipt *);
#ifdef __cplusplus
}
#endif
