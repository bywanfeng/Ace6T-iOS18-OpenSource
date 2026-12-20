/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "PlrC11Mdt.h"
#define CHECK(cond)                                                                                        \
    do {                                                                                                   \
        if (!(cond)) {                                                                                     \
            fprintf(stderr, "line %d %s\n", __LINE__, #cond);                                              \
            exit(1);                                                                                       \
        }                                                                                                  \
    } while (0)
static uint8_t *src;
static PlrC11Plan out;
static PlrC11Workspace ws;
static unsigned nth, calls;
static int sum(const uint8_t *p, size_t n, uint8_t digest[32]) {
    if (n > UINT32_MAX || (nth && ++calls == nth))
        return -1;
#if defined(__APPLE__)
    return CC_SHA256(p, (CC_LONG)n, digest) ? 0 : -1;
#else
    return SHA256(p, n, digest) ? 0 : -1;
#endif
}
static void report(const uint8_t *p, size_t n) {
    uint8_t hash[32];
    CHECK(!sum(p, n, hash));
    for (unsigned i = 0; i < sizeof(hash); i++)
        printf("%02x", hash[i]);
}
static void canary(const uint8_t *p, size_t n, int want) {
    for (size_t i = 0; i < n; i++)
        CHECK(p[i] == want);
}
static void trial(unsigned index) {
    const PlrC11Family *f = &out.image[index];
    uint8_t *ram = malloc(f->region + 8192);
    CHECK(ram);
    memset(ram, 0x5a, f->region + 8192);
    uint8_t *base = ram + 4096;
    uint32_t cursor = 0, loaded = 0, zero = 0, holes = 0;
    for (unsigned i = f->first; i < f->first + f->count; i++) {
        CHECK(i < PlrC11Loads);
        const PlrC11Segment *s = &out.load[i];
        CHECK(s->target >= cursor && s->target <= f->pageSpan && f->pageSpan <= f->region);
        CHECK(s->file.count <= f->pageSpan - s->target &&
              s->zero <= f->pageSpan - s->target - s->file.count);
        CHECK(s->file.src <= PlrC11Bytes && s->file.count <= PlrC11Bytes - s->file.src);
        canary(base + cursor, s->target - cursor, 0x5a);
        holes += s->target - cursor;
        cursor = s->target;
        if (s->file.count) {
            CHECK(s->file.src);
            memcpy(base + cursor, src + s->file.src, s->file.count);
            loaded += s->file.count;
            cursor += s->file.count;
        } else
            CHECK(index == 1 && i == 26 && s->zero == 4096 && !s->file.src);
        if (s->zero) {
            memset(base + cursor, 0, s->zero);
            zero += s->zero;
            cursor += s->zero;
        }
    }
    canary(base + cursor, f->region - cursor, 0x5a);
    canary(ram, 4096, 0x5a);
    canary(base + f->region, 4096, 0x5a);
    printf("image %u %u %u %u %u %u %u %u %u %u ", index, f->count, f->metadata.count, f->metaPages, loaded,
           zero, holes, cursor, f->pageSpan, f->region);
    report(base, f->region);
    putchar('\n');
    free(ram);
}
static void bad(unsigned off, int expected) {
    memset(&out, 0xff, sizeof(out));
    src[off] ^= 1;
    CHECK(plr_c11_plan(src, PlrC11Bytes, sum, &ws, &out) == expected);
    src[off] ^= 1;
    canary((const uint8_t *)&out, sizeof(out), 0);
}
int main(int argc, char **argv) {
    CHECK(argc == 1 || argc == 2);
    src = calloc(1, PlrC11Bytes);
    CHECK(src);
    CHECK(plr_c11_plan(NULL, PlrC11Bytes, sum, &ws, &out) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan(src, PlrC11Bytes - 1, sum, &ws, &out) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan(src, PlrC11Bytes + 1, sum, &ws, &out) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan(src, PlrC11Bytes, NULL, &ws, &out) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan(src, PlrC11Bytes, sum, NULL, &out) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan(src, PlrC11Bytes, sum, &ws, NULL) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan(src, PlrC11Bytes, sum, &ws, &ws.pending) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan(src, PlrC11Bytes, sum, (PlrC11Workspace *)src, &out) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan(src, PlrC11Bytes, sum, &ws, (PlrC11Plan *)src) == PlrC11PlanBadArgs);
    CHECK(plr_c11_plan((const uint8_t *)(UINTPTR_MAX - 4), PlrC11Bytes, sum, &ws, &out) ==
          PlrC11PlanBadArgs);
    if (argc == 1) {
        CHECK(plr_c11_plan(src, PlrC11Bytes, sum, &ws, &out) == PlrC11PlanDirectory);
        puts("synthetic inputs only, 11 invalid requests rejected");
        free(src);
        return 0;
    }
    FILE *f = fopen(argv[1], "rb");
    CHECK(f);
    CHECK(fread(src, 1, PlrC11Bytes, f) == PlrC11Bytes && fgetc(f) == EOF && !ferror(f));
    CHECK(!fclose(f));
    CHECK(!plr_c11_plan(src, PlrC11Bytes, sum, &ws, &out));
    for (unsigned i = 0; i < PlrC11Images; i++)
        trial(i);
    bad(0, PlrC11PlanDirectory);
    bad(8, PlrC11PlanDirectory);
    bad(12, PlrC11PlanDirectory);
    bad(16, PlrC11PlanDirectory);
    bad(24, PlrC11PlanDirectory);
    bad(32, PlrC11PlanDirectory);
    bad(4095, PlrC11PlanDirectory);
    bad(PlrC11Bytes - 1, PlrC11PlanDirectory);
    for (unsigned i = 0; i < PlrC11Members; i++) {
        bad(64 + 64 * i, PlrC11PlanDirectory);
        bad(64 + 64 * i + 16, PlrC11PlanDirectory);
        bad(64 + 64 * i + 31, PlrC11PlanDirectory);
        bad(64 + 64 * i + 32, PlrC11PlanIntegrity);
        bad(ws.file[i].src + ws.file[i].count - 1, PlrC11PlanIntegrity);
    }
    for (nth = 1; nth <= PlrC11Members + 1; nth++) {
        calls = 0;
        CHECK(plr_c11_plan(src, PlrC11Bytes, sum, &ws, &out) == PlrC11PlanIntegrity);
        CHECK(calls == nth);
        canary((const uint8_t *)&out, sizeof(out), 0);
    }
    nth = 0;
    CHECK(!plr_c11_plan(src, PlrC11Bytes, sum, &ws, &out));
    printf("rejections %d workspace %zu plan %zu\n", 10 + 8 + 5 * PlrC11Members + PlrC11Members + 1,
           sizeof(ws), sizeof(out));
    free(src);
}
