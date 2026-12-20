/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "PlrC11Mdt.h"

/* PLR58OFF membership and sizes are pinned to the recovered C11 family. */
typedef struct {
    const char *name;
    uint32_t first, segments, origin, capacity, metadata, pageSpan;
} Spec;
static const Spec specs[PlrC11Images] = {{"modem_dtb", 0, 1, 0x99500000, 0x80000, 4044, 0x15000},
                                         {"modem", 2, 26, 0x8aa00000, 0xd800000, 7392, 0xd800000},
                                         {"ipa_fws", 28, 3, 0, 0xa000, 4204, 0x9000}};
static int same(const uint8_t *a, const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}
static int valid(const void *p, size_t n) {
    return p && n && n - 1 <= UINTPTR_MAX - (uintptr_t)p;
}
static int disjoint(const void *p, size_t n, const void *q, size_t m) {
    uintptr_t x = (uintptr_t)p, y = (uintptr_t)q;
    return x < y ? y - x >= n : x - y >= m;
}
static uint64_t u64(const uint8_t *p) {
    uint64_t t = 0;
    for (unsigned i = 0; i < 8; i++)
        t |= (uint64_t)p[i] << (8 * i);
    return t;
}
static int pin(const uint8_t *h, const char *s) {
    static const char hex[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; i++)
        if (hex[h[i] >> 4] != s[2 * i] || hex[h[i] & 15] != s[2 * i + 1])
            return 0;
    return 1;
}
static int member(const uint8_t *row, const char *base, unsigned piece) {
    char path[16] = {0};
    unsigned i = 0;
    while (i < 12 && base[i]) {
        path[i] = base[i];
        i++;
    }
    if (base[i] || piece > 99)
        return 0;
    path[i++] = '.';
    path[i++] = piece ? 'b' : 'm';
    path[i++] = piece ? (char)('0' + piece / 10) : 'd';
    path[i] = piece ? (char)('0' + piece % 10) : 't';
    return same(row, (const uint8_t *)path, sizeof(path));
}
static int directory(const uint8_t *data, PlrC11Digest digest, PlrC11Workspace *ws) {
    const uint64_t used = u64(data + 16);
    if (!same(data, (const uint8_t *)"PLR58OFF", 8) || u64(data + 8) != (UINT64_C(32) << 32 | 1) ||
        used != 66030376 || u64(data + 24) != PlrC11Bytes ||
        !pin(data + 32, "cbb6c6ee8c51302f2bfaa50da73df1af06722d4198a3a71006c79959b8cf68b9"))
        return PlrC11PlanDirectory;
    for (size_t j = 64 + 64 * PlrC11Members; j < 4096; j++)
        if (data[j])
            return PlrC11PlanDirectory;
    uint64_t prev = 4096;
    uint8_t hash[32];
    for (unsigned i = 0; i < PlrC11Members; i++) {
        const Spec *s = &specs[i < 2 ? 0 : i < 28 ? 1 : 2];
        const uint8_t *d = data + 64 + 64 * i;
        uint64_t off = u64(d + 16), n = u64(d + 24);
        if (!member(d, s->name, i - s->first) || off != ((prev + 15u) & ~UINT64_C(15)) || off > used ||
            !n || n > used - off)
            return PlrC11PlanDirectory;
        for (; prev < off; prev++)
            if (data[prev])
                return PlrC11PlanDirectory;
        if (digest(data + off, (size_t)n, hash) || !same(hash, d + 32, 32))
            return PlrC11PlanIntegrity;
        ws->file[i] = (PlrC11Piece){(uint32_t)off, (uint32_t)n};
        prev = off + n;
    }
    if (prev != used)
        return PlrC11PlanDirectory;
    for (; prev < PlrC11Bytes; prev++)
        if (data[prev])
            return PlrC11PlanDirectory;
    if (digest(data, PlrC11Bytes, hash) ||
        !pin(hash, "c0ad076a45bd7ed676786ce3c7ee4b4ee948b33403e0bb07d1bc61c283629097"))
        return PlrC11PlanIntegrity;
    return PlrC11PlanOk;
}

typedef struct {
    const uint8_t *p;
    uint32_t n;
} Blob;
static int packed(void *ctx, uint64_t at, void *to, size_t n) {
    const Blob *b = (const Blob *)ctx;
    if (at > b->n || n > b->n - at)
        return -1;
    __builtin_memcpy(to, b->p + at, n);
    return 0;
}
/* The pinned QcomMdt parser validates p_offset against a single logical file.
 * Build a sparse view without faking the file_size or materialising holes.
 * b00 and the last hash already reside in the packed MDT. */
typedef struct {
    const uint8_t *data;
    const PlrC11Piece *part;
    const QcomMdtImage *md;
} Sparse;
static int joined(void *ctx, uint64_t at, void *to, size_t n) {
    const Sparse *v = (const Sparse *)ctx;
    for (unsigned i = 0; i < v->md->count; i++) {
        const QcomMdtSegment *p = &v->md->segment[i];
        if (!p->file_size || at < p->file_offset)
            continue;
        uint64_t rel = at - p->file_offset;
        if (rel > p->file_size || n > p->file_size - rel)
            continue;
        uint32_t start =
            i + 1 == v->md->count ? v->part[0].src + (uint32_t)v->md->header_size : v->part[i].src;
        __builtin_memcpy(to, v->data + start + rel, n);
        return 0;
    }
    return -1;
}
static int family(const uint8_t *data, unsigned index, unsigned cursor, PlrC11Workspace *ws) {
    const Spec *s = &specs[index];
    const PlrC11Piece *part = ws->file + s->first;
    PlrC11Family *out = &ws->pending.image[index];
    QcomMdtImage *md = &ws->md;
    Blob b = {data + part->src, part->count};
    if (b.n != s->metadata || qcom_mdt_parse(md, b.n, packed, &b) || md->elf64 ||
        md->count != s->segments + 2 || (unsigned)md->hash != md->count - 1u || !md->relocatable ||
        md->min_address != s->origin || md->segment[0].file_offset || md->segment[0].load ||
        md->header_size != 52 + 32 * md->count || qcom_mdt_metadata_size(md) != b.n ||
        qcom_mdt_metadata(md, packed, &b, ws->meta, sizeof(ws->meta)) || !same(ws->meta, b.p, b.n))
        return PlrC11PlanMetadata;
    uint64_t fileEnd = md->header_size, last = 0;
    for (unsigned i = 1; i < md->count; i++) {
        const QcomMdtSegment *p = &md->segment[i];
        if (p->file_offset < fileEnd || p->file_offset + p->file_size > PlrC11Bytes)
            return PlrC11PlanSegments;
        fileEnd = p->file_offset + p->file_size;
        if (i + 1 == md->count)
            break;
        if (!p->load || (p->flags & 0x0f000000) != QCOM_MDT_RELOCATABLE || p->address < s->origin ||
            p->address - s->origin < last || p->address - s->origin + p->memory_size > s->capacity)
            return PlrC11PlanSegments;
        if (index == 1 && i == 26) {
            if (p->file_size || p->memory_size != 4096 || p->address != 0x981ff000)
                return PlrC11PlanSegments;
        } else if (!p->file_size || part[i].count != p->file_size)
            return PlrC11PlanSegments;
        last = p->address - s->origin + p->memory_size;
    }
    uint64_t span = ((md->max_address + 4095) & ~UINT64_C(4095)) - md->min_address;
    if (last != qcom_mdt_span(md) || span != s->pageSpan || span > s->capacity)
        return PlrC11PlanSegments;
    Sparse sparse = {data, part, md};
    QcomMdtImage *logical = &ws->logical;
    if (qcom_mdt_parse(logical, fileEnd, joined, &sparse) || logical->count != md->count ||
        qcom_mdt_metadata(logical, joined, &sparse, ws->meta, sizeof(ws->meta)) ||
        !same(ws->meta, b.p, b.n))
        return PlrC11PlanMetadata;
    *out = (PlrC11Family){*part, cursor, s->segments, (uint32_t)span, s->capacity, (b.n + 4095u) >> 12};
    for (unsigned i = 1; i <= s->segments; i++) {
        const QcomMdtSegment *p = &logical->segment[i];
        uint64_t at;
        if (qcom_mdt_place(logical, i, s->origin, s->capacity, &at) || at != p->address - s->origin ||
            cursor >= PlrC11Loads)
            return PlrC11PlanSegments;
        ws->pending.load[cursor++] =
            (PlrC11Segment){p->file_size ? part[i] : (PlrC11Piece){0, 0}, (uint32_t)at,
                            (uint32_t)(p->memory_size - p->file_size)};
    }
    return PlrC11PlanOk;
}
int plr_c11_plan(const uint8_t *data, size_t size, PlrC11Digest digest, PlrC11Workspace *ws,
                 PlrC11Plan *out) {
    if (!valid(out, sizeof(*out)) || !valid(ws, sizeof(*ws)) || !valid(data, size) || size != PlrC11Bytes ||
        !digest || !disjoint(data, size, ws, sizeof(*ws)) || !disjoint(data, size, out, sizeof(*out)) ||
        !disjoint(out, sizeof(*out), ws, sizeof(*ws)) || (uintptr_t)ws % _Alignof(PlrC11Workspace) ||
        (uintptr_t)out % _Alignof(PlrC11Plan))
        return PlrC11PlanBadArgs;
    *out = (PlrC11Plan){0};
    int status = directory(data, digest, ws);
    if (status)
        return status;
    unsigned cursor = 0;
    for (unsigned i = 0; i < PlrC11Images; i++) {
        status = family(data, i, cursor, ws);
        if (status)
            return status;
        cursor += specs[i].segments;
    }
    if (cursor != PlrC11Loads)
        return PlrC11PlanSegments;
    *out = ws->pending;
    return PlrC11PlanOk;
}
