/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host-only descriptor model. No physical mmaps, firmware services or USB. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "PlrPool.h"
#include "PlrCarveout.h"
#include "PlrSpecs.inc"

#define REQUIRE(e) do { if (!(e)) { fprintf(stderr, "pool check at %d\n", __LINE__); exit(1); } } while (0)
#define LO 0x8c0000000ULL
#define BANK 0xa00000000ULL
#define HI 0xbe0000000ULL
_Static_assert(PLR_FW_COUNT == 40 && PLR_FW_IMAGES == 38 && PLR_FW_VERSION == 1, "v1 only");

typedef struct {
    PlrDescriptor held[PLR_FW_COUNT];
    unsigned used, fail_at;
    uint64_t ceiling;
} Ledger;

static int reserve(void *ctx, uint64_t at, uint64_t n) {
    Ledger *l = ctx;
    if (l->used == l->fail_at || l->used >= PLR_FW_COUNT) return 0;
    REQUIRE(PlrPoolContains(at, n) && at + n <= l->ceiling);
    for (unsigned j = 0; j < l->used; ++j) {
        PlrDescriptor d = l->held[j];
        REQUIRE(at + n <= d.start || d.start + d.length <= at);
    }
    l->held[l->used++] = (PlrDescriptor){at, n, 2};
    return 1;
}
static int release(void *ctx, uint64_t at, uint64_t n) {
    Ledger *l = ctx;
    for (unsigned j = 0; j < l->used; ++j) {
        if (l->held[j].start == at && l->held[j].length == n) {
            l->held[j] = l->held[--l->used];
            return 1;
        }
    }
    return 0;
}

static uint64_t model(uint64_t base, uint64_t independent, int expected) {
    const uint64_t end = base + PLR_FW_XNU;
    const uint64_t ceiling = HI - independent;
    PlrSpan window = {base, PLR_FW_XNU}, video = {0xfc800000, 0x2b00000};
    REQUIRE(base > LO && end < BANK && ceiling > BANK);
    /* The low descriptor deliberately marks DSM2 conventional. The pool must discard it. */
    PlrDescriptor map[] = {{0x89b00000,0xe80000,7}, {LO, base-LO, 7},
        {base, PLR_FW_XNU, 1}, {end, BANK-end, 7}, {BANK, ceiling-BANK, 7},
        {ceiling, independent, 2}};
    size_t n = independent ? 6 : 5;
    REQUIRE(PlrPoolLimit(map, n, window) && !map[0].type);
    PlrAllocation alloc = {0};
    Ledger l = {.ceiling = ceiling, .fail_at = 17};
    PlrPageOps ops = {&l, reserve, release};
    REQUIRE(!PlrAllocate(map, n, window, video, 1, PlrSpecs, ops, &alloc));
    REQUIRE(!l.used && !alloc.pending);
    l.fail_at = PLR_FW_COUNT;
    REQUIRE(PlrAllocate(map, n, window, video, 1, PlrSpecs, ops, &alloc) == expected);
    if (!expected) {
        REQUIRE(!l.used && !alloc.pending);
        return 0;
    }
    REQUIRE(PlrPoolCheck(&alloc) && l.used == PLR_FW_COUNT);
    PlrDescriptor final[128];
    size_t count = 0;
    /* Split every free descriptor around the exact reservations, retaining the other types. */
    for (size_t i = 0; i < n; ++i) {
        PlrDescriptor d = map[i];
        if (i == 0) d.type = 7;  /* Original map, not the allocation filter. */
        if (d.type != 7) { final[count++] = d; continue; }
        uint64_t cursor = d.start, stop = d.start + d.length;
        while (cursor < stop) {
            PlrDescriptor next = {stop, 0, 0};
            for (unsigned j = 0; j < l.used; ++j) {
                PlrDescriptor held = l.held[j];
                if (cursor <= held.start && held.start < next.start) next = held;
            }
            if (cursor < next.start) final[count++] = (PlrDescriptor){cursor, next.start - cursor, 7};
            if (next.length) final[count++] = next;
            cursor = next.start + next.length;
            REQUIRE(cursor <= stop && count < 128);
        }
    }
    uint8_t wire[PLR_FW_BYTES] = {0}, carve[PLR_CARVE_BYTES] = {0};
    REQUIRE(PlrSeal(final, count, &alloc, PlrSpecs, wire, sizeof wire));
    REQUIRE(PlrEncodeCarveouts(carve, sizeof carve, &alloc.plan));
    REQUIRE(PlrFwRead(wire + 48, 8) == 8659980407ULL);
    REQUIRE(PlrFwRead(wire + PLR_FW_CRC_AT, 4) == PlrFwCrc(wire));
    uint64_t free_bytes = 0, booked = 0;
    for (size_t i = 0; i < count; ++i) {
        if (final[i].type == 7 && PlrPoolContains(final[i].start, final[i].length))
            free_bytes += final[i].length;
    }
    for (unsigned i = 0; i < PLR_FW_COUNT; ++i) {
        booked += alloc.plan.ranges[i].bytes;
        REQUIRE(PlrFwRead(carve + i * PLR_CARVE_ROW, 8) == alloc.plan.ranges[i].at);
    }
    REQUIRE(free_bytes + booked + PLR_FW_XNU + independent == HI - LO);

    /* A firmware object cannot be inserted as a 39th image or an extra v1 slot. */
    PlrAllocation wrong = alloc;
    memset(wire, 0, sizeof wire);
    ++wrong.plan.count;
    REQUIRE(!PlrPoolCheck(&wrong) && !PlrSeal(final, count, &wrong, PlrSpecs, wire, sizeof wire));
    wrong = alloc;
    wrong.plan.ranges[PLR_FW_IMAGES].use = 1;
    REQUIRE(!PlrSeal(final, count, &wrong, PlrSpecs, wire, sizeof wire));
    wrong = alloc;
    wrong.plan.ranges[0].at = 0x8aa00000;
    REQUIRE(!PlrPoolCheck(&wrong) && !PlrSeal(final, count, &wrong, PlrSpecs, wire, sizeof wire));
    REQUIRE(PlrRollback(&alloc, ops) && !l.used && !alloc.pending);
    return free_bytes;
}

int main(int argc, char **argv) {
    REQUIRE(argc == 3);
    uint64_t base = strtoull(argv[1], NULL, 0), size = strtoull(argv[2], NULL, 0);
    REQUIRE(PlrXnuBankContains(base, PLR_FW_XNU) && size && size <= (256ULL << 20));
    REQUIRE(!(size & (PLR_FW_GRANULE - 1)));
    REQUIRE(!PlrPoolContains(0x84a00000, 0x5100000) && !PlrPoolContains(0x99500000, 0x80000));
    REQUIRE(!PlrPoolContains(HI - 1, 2) && !PlrPoolContains(LO, UINT64_MAX));
    uint64_t before = model(base, 0, 1);
    uint64_t after = model(base, size, 1);
    REQUIRE(before == after + size);
    model(base, before + PLR_FW_GRANULE, 0);
    printf("{\"v1_images\":38,\"v1_slots\":40,\"free_before\":%" PRIu64
           ",\"free_after\":%" PRIu64 ",\"model_only\":true}\n", before, after);
    return 0;
}
