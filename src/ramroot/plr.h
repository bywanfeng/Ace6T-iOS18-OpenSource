/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include "verified_root.h"
#ifdef __cplusplus
extern "C" {
#endif
#define PLR_MAX_SEGMENTS 64u
#define PLR_FRAME 131072u
#define PLR_SECTOR 512u
#define PLR_SEGMENT_MAX (256u<<20)
enum plr_result { PLR_OK, PLR_BOUNDS, PLR_BAD_LAYOUT, PLR_IDENTITY, PLR_CORRUPT, PLR_READONLY, PLR_COPY, PLR_BUSY };
struct plr_spec { uint32_t n,first,count; uint8_t hash[32]; };
struct plr_plan {
    uint64_t bytes;
    uint32_t frames,pieces;
    uint8_t uuid[16],sha256[32];
    struct plr_spec index,proof,data[PLR_MAX_SEGMENTS];
};
struct plr_span { const uint8_t *p; size_t n; };
struct plr_input {
    struct plr_span index,proof,data[PLR_MAX_SEGMENTS];
    uint32_t pieces;
};
struct plr_disk {
    const struct plr_plan *plan;
    struct vr_view view;
    struct vr_crypto crypto;
    struct plr_input input;
    uint32_t *offsets;
    uint8_t *frame;
    void *decoder;
    uint32_t cached,busy;
};
extern const struct plr_plan plr_OS,plr_SystemOS;
extern const uint8_t plr_key[VR_KEY_BYTES];
size_t plr_workspace(const struct plr_plan *);
int plr_open(struct plr_disk *,const struct plr_plan *,const struct plr_input *,
             void *,size_t,const struct vr_crypto *);
typedef size_t (*plr_copy)(void *,uint64_t,const uint8_t *,size_t);
int plr_io(struct plr_disk *,int,uint64_t,uint64_t,plr_copy,void *,uint64_t *);
#ifdef __cplusplus
}
#endif
