/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * PLR110 C11 Memshare, offline protocol and ownership accounting.
 * There is no allocator, mapper, GLINK, firmware, SCM, or device I/O here.
 * Never accept ownership evidence from the wire. The trusted owner must
 * independently obtain and pin a fresh, complete receipt for each action.
 */
#ifndef PLR_C11_MEMSHARE_H
#define PLR_C11_MEMSHARE_H
#if !defined(PLR_C11_MEMSHARE_OFFLINE) || PLR_C11_MEMSHARE_OFFLINE != 1
#error "PLR C11 Memshare is isolated to explicit offline builds"
#endif
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum {
    PlrMsService = 0x34, PlrMsInstance = 0x101,
    PlrMsAlloc = 0x22, PlrMsFree = 0x23, PlrMsQuery = 0x24,
    PlrMsSlots = 5, PlrMsInput = 39, PlrMsOutput = 37,
    PlrMsAp = 1u << 3, PlrMsMss = 1u << 15, PlrMsRW = 6, PlrMsApReturned = 7
};

/* All values come from the authenticated MPSS owner and its QRTR binding.
 * edge is the SMEM host ID, not the QRTR node. session is a local identifier
 * invalidated on disconnect even if the QRTR addresses do not change. */
typedef struct {
    uint64_t generation, session;
    uint64_t observed, expires; /* local monotonic ticks, owner-controlled */
    uint32_t edge, node, peerPort, localPort, service, instance;
} PlrMsSource;
typedef struct { uint64_t base, bytes; } PlrMsRange;

/* A window is an upper bound from the lease provider, never a grant.
 * The means of proving dynamic allocation and current ownership remain
 * external. No API accepts a "default" address or computes free RAM from DT. */
enum {
    PlrMsDynamic = 1, PlrMsPinned = 2, PlrMsDmaReachable = 4, PlrMsMapChecked = 8,
    PlrMsQmcPool = 16, PlrMsZeroed = 32, PlrMsCoherent = 64, PlrMsAssigned = 128,
    PlrMsRegistered = 256, PlrMsQuiesced = 512, PlrMsUnregistered = 1024,
    PlrMsReturned = 2048, PlrMsReleased = 4096, PlrMsMeasured = 8192
};
typedef struct {
    PlrMsRange region;
    uint64_t generation, mapId, windowId;
    uint32_t client, evidence;
} PlrMsWindow;

typedef struct {
    PlrMsSource source;
    uint64_t ticket, mapId, windowId;
    uint32_t client, sequence, transaction, op;
    /* First eligible address and remaining bytes for allocation/query.
     * For free these are the exact live address and page-rounded length. */
    PlrMsRange range;
    uint64_t loanId;
    uint32_t bytes, owners;  /* exact wire bytes, expected borrower mask */
} PlrMsPlan;
typedef struct {
    PlrMsPlan forPlan;
    PlrMsRange pages;
    uint64_t loanId, completed;
    uint32_t from, to, permission, evidence;
} PlrMsReceipt;

typedef struct {
    PlrMsWindow window;
    uint64_t next, loanId, base;
    uint32_t sequence, bytes;
} PlrMsSlot;
typedef struct {
    PlrMsSource source;
    PlrMsSlot slots[PlrMsSlots];
    uint64_t issued, lastLoan;
    PlrMsPlan pending;
    uint32_t count, blocked;
    uint8_t seen[65536 / 8];
} PlrMsState;
typedef struct {
    uint8_t data[PlrMsOutput];
    uint8_t size;
} PlrMsReply;

enum { PlrMsDrop = 0, PlrMsFailure = 1, PlrMsSuccess = 2 };

/* One serialized owner, initially zeroed off-stack state. Buffers are
 * disjoint, valid and stable for each call. bind requires a fresh generation,
 * a fresh session, verified private windows and a full dynamic exclusion list.
 * No automatic release, reset or reuse on error, reconnect or SSR. */
int plr_ms_bind(PlrMsState *, const PlrMsSource *, const PlrMsWindow *, size_t,
                const PlrMsRange *excluded, size_t count);
/* Validate the source and QMI SDU, then reserve a single-use ticket.
 * A zero result issues no ticket. The caller must never invent a response. */
int plr_ms_begin(PlrMsState *, const PlrMsSource *, const uint8_t *, size_t, PlrMsPlan *);
/* Supply only a trusted local complete receipt, or NULL for a definitive
 * refusal with NO physical transition. An inconsistent receipt quarantines
 * the state. Drop returns no message. A valid negative reply reports failure.
 * Never send bytes from this offline module to hardware. */
int plr_ms_finish(PlrMsState *, const PlrMsSource *, uint64_t ticket,
                  const PlrMsReceipt *, PlrMsReply *);
/* Invalidate on uncertain completion, expiry, disconnect, or reset. Still
 * owned or in-flight ranges require independent reclamation. No reuse here. */
void plr_ms_invalidate(PlrMsState *);
#ifdef __cplusplus
}
#endif
#endif
