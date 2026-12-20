// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic SMEM only. Metadata access is checked word by word.
#include "PlrMpssSnapshot.hpp"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace plrmpss::smem;
constexpr unsigned p = 0x10000, toc = kTable + 32, in = p + 48;
static std::vector<uint32_t> ram(kBytes / 4);
static uint32_t &w(unsigned pos) { assert(pos < kBytes && !(pos & 3)); return ram.at(pos / 4); }
static auto sample() { return snapshot(reinterpret_cast<const uint8_t *>(ram.data()), kBytes); }
static void reject(unsigned pos, unsigned value, Result error) {
    const auto old = w(pos);
    w(pos) = value;
    const auto got = sample();
    if (got.result != error) std::fprintf(stderr, "offset=%u expected=%u got=%u\n", pos, unsigned(error), unsigned(got.result));
    assert(got.result == error && !got.state && !got.restart);
    w(pos) = old;
}
int main() {
    assert(snapshot(nullptr, kBytes).result == BadWindow);
    const auto ptr = reinterpret_cast<const uint8_t *>(ram.data());
    assert(snapshot(ptr + 1, kBytes).result == BadWindow);
    assert(snapshot(ptr, kBytes - 1).result == BadWindow);
    assert(sample().result == BadTable);
    w(kTable) = 0x434f5424; w(kTable + 4) = 1;
    assert(sample().result == NoPartition);
    w(kTable + 8) = 2;
    w(toc) = p; w(toc + 4) = 4096; w(toc + 12) = 1;
    w(toc + 48) = p + 4096; w(toc + 52) = 4096; w(toc + 60) = 13;
    w(p) = 0x54525024; w(p + 4) = 1; w(p + 8) = 4096;
    w(p + 12) = 32; w(p + 16) = 4096;
    assert(sample().result == NoInbound);
    reject(p + 16, 4000, CachedNotScanned);
    unsigned at = p + 32;
    for (unsigned id : {435, 428, 478, 479, 480, 421}) {
        w(at) = (id << 16) | 0xa5a5; w(at + 4) = 344; w(at + 8) = 4;
        at += 360;
    }
    w(p + 12) = at - p;
    w(in) = 0x504d5324; w(in + 4) = 0x101; w(in + 8) = 1;
    w(in + 12) = 0x10010; w(in + 16) = 1;
    w(in + 20) = 0x76616c73; w(in + 24) = 0x656b2d65; w(in + 28) = 0x6c656e72;
    // AP->MPSS item 428 has the reverse PID pair and master-kernel.
    // Give the two valid items conflicting states to detect a direction swap.
    const unsigned out = in + 360;
    w(out) = 0x504d5324; w(out + 4) = 0x101; w(out + 8) = 0x10000;
    w(out + 12) = 0x10010;
    w(out + 20) = 0x7473616d; w(out + 24) = 0x6b2d7265;
    w(out + 28) = 0x656e7265; w(out + 32) = 0x6c; w(out + 36) = 0x8d;
    reject(p + 32, (427u << 16) | 0xa5a5, NoInbound);
    const auto before = ram;
    for (unsigned bits = 0; bits < 256; ++bits) {
        w(in + 36) = bits;
        const auto o = stable([at](unsigned pos) {
            if (pos >= in && pos < at) {
                unsigned relative = pos - in;
                assert(relative <= 36 || (relative % 360 >= 344 && relative % 360 <= 352));
            }
            return w(pos);
        });
        assert(o.result == Valid && o.items == 31 && o.state == (bits & 143) && o.restart == 1);
    }
    w(in + 36) = 0;
    unsigned turn = 0;
    assert(stable([&](unsigned pos) { return pos == in + 36 ? turn++ : w(pos); }).result == Changed);
    reject(kTable + 8, 85, BadTable);
    reject(toc, 0xfffffff8, BadPartition);
    reject(toc + 4, 0xfffffff8, BadPartition);
    reject(toc + 12, 2, NoPartition);
    reject(toc + 60, 1, BadPartition);
    reject(toc + 48, p - 8, BadPartition);
    reject(p + 12, 4097, BadPartition);
    reject(p + 16, 16, BadPartition);
    reject(p + 32, 0, BadList);
    reject(p + 36, ~3u, BadList);
    reject(p + 40, 0xffff0000, BadList);
    reject(p + 40, 345, BadList);
    reject(p + 32 + 360, (435u << 16) | 0xa5a5, BadList);
    reject(p + 40, 5, BadInbound);
    reject(in + 4, 2, BadInbound);
    reject(in + 8, 0x10000, BadInbound);
    reject(in + 12, 0x110010, BadInbound);
    reject(in + 12, 0x11, BadInbound);
    reject(in + 20, 0, NoKernel);
    assert(ram == before);
    w(toc + 12) = w(p + 4) = 0x10000;
    assert(sample().result == Valid);
    puts("PASS MPSS snapshot, 256 flag combinations, malformed metadata, no write or FIFO payload access");
}
