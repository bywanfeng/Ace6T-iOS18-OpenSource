#pragma once
// Canonical subset of the Zstandard Seekable format. One regular frame per
// 128 KiB (last may be shorter), followed by a skippable table, no dictionary.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>
#include <zstd.h>
namespace zr {
using Bytes = std::vector<uint8_t>;
constexpr size_t chunk = 128 * 1024;
constexpr uint64_t maxVolume = 16ULL << 30;
constexpr uint32_t tableMagic = 0x184D2A5E, footerMagic = 0x8F92EAB1;
inline uint32_t le32(const uint8_t *p) {
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}
inline void append32(Bytes &v, uint32_t n) {
    for (int i=0; i<4; ++i) v.push_back(uint8_t(n >> (i*8)));
}
inline void check(bool ok, const char *what) { if (!ok) throw std::runtime_error(what); }
struct Packer {
    uint64_t raw=0, packed=0;
    Bytes entries, buf = Bytes(ZSTD_compressBound(chunk));
    bool ended=false;
    int level;
    explicit Packer(int compressionLevel=3) : level(compressionLevel) {
        check(level>=1 && level<=19, "Zstd level 1..19 required");
    }
    template<class Sink> void push(const uint8_t *data, size_t n, Sink sink) {
        check(!ended && data && n && n<=chunk && raw%chunk==0 && n<=maxVolume-raw, "invalid chunk");
        size_t used=ZSTD_compress(buf.data(),buf.size(),data,n,level);
        check(!ZSTD_isError(used) && used<=UINT32_MAX,"encoding failed");
        sink(buf.data(),used);
        append32(entries,uint32_t(used)); append32(entries,uint32_t(n));
        raw+=n; packed+=used;
    }
    template<class Sink> void finish(Sink sink) {
        check(!ended && raw && raw%512==0, "expected nonempty sector-aligned image");
        Bytes tail;
        append32(tail,tableMagic); append32(tail,uint32_t(entries.size()+9));
        tail.insert(tail.end(),entries.begin(),entries.end());
        append32(tail,uint32_t(entries.size()/8)); tail.push_back(0);
        append32(tail,footerMagic);
        sink(tail.data(),tail.size()); packed+=tail.size(); ended=true;
    }
};
}
