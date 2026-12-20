/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Original PLR110 PLR58OFF reader. No DMA, physical access, kernel API or PAS.
 * The caller owns the immutable input during planning AND subsequent use.
 * Output contains offsets only. No result implies an approved destination. */
#ifndef PLR_C11_MDT_H
#define PLR_C11_MDT_H
#if !defined(PLR_C11_MDT_OFFLINE) || PLR_C11_MDT_OFFLINE != 1
#error "PLR C11 MDT planning is isolated to explicit offline builds"
#endif
#include <stddef.h>
#include <stdint.h>
#include "QcomMdt.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef int (*PlrC11Digest)(const uint8_t *, size_t, uint8_t[32]); /* 0 on success */
enum { PlrC11Bytes = 66043904, PlrC11Members = 32, PlrC11Images = 3, PlrC11Loads = 30 };
typedef struct {
    uint32_t src, count;
} PlrC11Piece;
/* src is relative to the bundle. target is relative to the segment family.
 * A zero-only entry has file={0,0}. No segment describes any gap. */
typedef struct {
    PlrC11Piece file;
    uint32_t target, zero;
} PlrC11Segment;
typedef struct {
    PlrC11Piece metadata;
    uint32_t first, count, pageSpan, region, metaPages;
} PlrC11Family;
typedef struct {
    PlrC11Family image[PlrC11Images]; /* modem_dtb, modem, ipa_fws. IPA layout only. */
    PlrC11Segment load[PlrC11Loads];
} PlrC11Plan;
typedef struct {
    QcomMdtImage md, logical;
    PlrC11Piece file[PlrC11Members];
    uint8_t meta[8192];
    PlrC11Plan pending;
} PlrC11Workspace; /* 14 KiB, provide caller-owned off-stack storage */
enum {
    PlrC11PlanOk = 0,
    PlrC11PlanBadArgs,
    PlrC11PlanDirectory,
    PlrC11PlanIntegrity,
    PlrC11PlanMetadata,
    PlrC11PlanSegments
};
/* Output, workspace and source must occupy mutually disjoint ranges.
 * Treat output as invalid unless the result is PlrC11PlanOk. The caller
 * provides a trusted SHA-256 function and pins input for the lifetime of all
 * referenced offsets. This function never requests memory or enables an owner. */
int plr_c11_plan(const uint8_t *, size_t, PlrC11Digest, PlrC11Workspace *, PlrC11Plan *);
#ifdef __cplusplus
}
#endif
#endif
