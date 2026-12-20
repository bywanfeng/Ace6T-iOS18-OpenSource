// SPDX-License-Identifier: BSD-2-Clause-Patent
// Offline PLR110 C11 read-request policy. No file, socket, service or modem access.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace plrmcfg {
constexpr char kRoot[] = "/readonly/firmware/image/modem_pr/mcfg/configs/mcfg_sw/";
struct Entry { const char *relative; uint32_t bytes; const char *sha256; };
// The two C11 indices plus their common China/Commercial/OPLUS subset.
constexpr Entry kFiles[] = {
    {"mbn_sw.txt", 25231, "3b5461c8d5a50cb9870dad8d9fb7f2c5822d7df3da1b45ec5199eef3ff61057a"},
    {"oem_sw.txt", 23696, "410acc25c9a960f9bd9f48b2ca8b85338f2a0e9e5726308f1e59de028e5eafa7"},
    {"generic/China/CMCC/Commercial/OPLUS_Volte_OpenMkt/mcfg_sw.mbn", 78896,
     "67813edde8497d0191d61a502426318f18c103ba90e3f282bfc23849f83c1f3b"},
    {"generic/China/CU/Commercial/OPLUS_VoLTE/mcfg_sw.mbn", 83160,
     "ac30b19b2e2ed1c5979c7f18f7cd4f659d98fc2b9e0a580eef177f4fe02d0dda"},
    {"generic/China/CT/Commercial/OPLUS_VoLTE_OpenMkt/mcfg_sw.mbn", 99008,
     "110ca0366e232081d1b9cc18b0d1f83fa6667b0796e11cd2dd0488bbf67aec87"}
};
constexpr unsigned kCount = sizeof(kFiles) / sizeof(kFiles[0]);
constexpr uint32_t kMaxBlock = 4000;
enum class Status { Ok, Malformed, ReadOnly, Unknown, Mode, Option, Range, Integrity };
struct Plan {
    uint32_t file, offset, bytes, block, timeoutMs;
    uint8_t options;
    // The host models only a single pending block, irrespective of a requested wsize.
};
struct Field { const uint8_t *p; size_t n; };
struct Cursor {
    const uint8_t *p;
    size_t left;
    bool take(Field &out) {
        size_t n = 0;
        while (n < left && p[n]) ++n;
        if (!n || n == left) return false;
        out = {p, n};
        p += n + 1;
        left -= n + 1;
        return true;
    }
};
inline bool same(Field field, const char *text, bool fold = false) {
    for (size_t i = 0; i < field.n; ++i) {
        uint8_t b = field.p[i];
        if (fold && b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (!text[i] || b != static_cast<uint8_t>(text[i])) return false;
    }
    return text[field.n] == 0;
}
inline bool decimal(Field field, uint32_t &value) {
    if (field.n > 10) return false;
    value = 0;
    for (size_t i = 0; i < field.n; ++i) {
        const uint32_t digit = uint32_t(field.p[i]) - '0';
        if (digit > 9 || value > (UINT32_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    return field.n != 0;
}
namespace detail {
inline Status options(Cursor input, uint32_t file, uint32_t size, Plan &out) {
    Plan plan{file, 0, 0, 512, 1000, 0};
    while (input.left) {
        Field name{}, number{};
        uint32_t v = 0;
        if (!input.take(name) || !input.take(number) || !decimal(number, v)) return Status::Option;
        uint8_t bit;
        if (same(name, "blksize", true)) {
            if (v < 8 || v > 65464) return Status::Option;
            plan.block = v > kMaxBlock ? kMaxBlock : v;
            bit = 1;
        } else if (same(name, "tsize", true) && !v) {
            bit = 2;
        } else if (same(name, "seek", true)) {
            plan.offset = v;
            bit = 4;
        } else if (same(name, "rsize", true) && v) {
            plan.bytes = v;
            bit = 8;
        } else if (same(name, "wsize", true) && v && v <= 65535) {
            bit = 16;
        } else if (same(name, "timeoutms", true) && v && v <= 60000) {
            plan.timeoutMs = v;
            bit = 32;
        } else {
            return Status::Option;
        }
        if (plan.options & bit) return Status::Option;
        plan.options |= bit;
    }
    if (plan.offset >= size || plan.bytes > size - plan.offset) return Status::Range;
    if (!plan.bytes) plan.bytes = size - plan.offset;
    out = plan;
    return Status::Ok;
}
} // namespace detail

inline Status parse(const uint8_t *p, size_t n, Plan &out) {
    out = {};
    if (!p || n < 4 || n > 512) return Status::Malformed;
    if (p[0] || p[1] != 1) return Status::ReadOnly;
    Cursor input{p + 2, n - 2};
    Field path{}, mode{};
    if (!input.take(path) || !input.take(mode)) return Status::Malformed;
    if (!same(mode, "octet", true)) return Status::Mode;
    constexpr size_t prefix = sizeof(kRoot) - 1;
    if (path.n <= prefix || path.n > 255 || !same({path.p, prefix}, kRoot)) return Status::Unknown;
    Plan plan{0, 0, 0, 512, 1000, 0};
    for (; plan.file < kCount; ++plan.file)
        if (same({path.p + prefix, path.n - prefix}, kFiles[plan.file].relative)) break;
    if (plan.file == kCount) return Status::Unknown;
    return detail::options(input, plan.file, kFiles[plan.file].bytes, out);
}

// The caller owns a stable, immutable memory buffer. The policy never constructs a filesystem path.
using Hash = bool (*)(const uint8_t *, size_t, uint8_t *);
namespace detail {
inline bool matches(const uint8_t *file, size_t length, Hash sha256, const char *expected) {
    if (!file || !length || !sha256 || length - 1 > UINTPTR_MAX - reinterpret_cast<uintptr_t>(file))
        return false;
    uint8_t digest[32]{};
    if (!sha256(file, length, digest)) return false;
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof digest; ++i) {
        if (hex[digest[i] >> 4] != expected[2 * i] || hex[digest[i] & 15] != expected[2 * i + 1])
            return false;
    }
    return true;
}
} // namespace detail
inline Status checkedSpan(const Plan &plan, const uint8_t *file, size_t length, Hash sha256, Field &out) {
    out = {};
    if (!file || !sha256 || plan.file >= kCount || length != kFiles[plan.file].bytes) return Status::Integrity;
    if (!plan.bytes || plan.offset >= length || plan.bytes > length - plan.offset ||
        plan.block < 8 || plan.block > kMaxBlock) return Status::Range;
    if (!detail::matches(file, length, sha256, kFiles[plan.file].sha256)) return Status::Integrity;
    out = {file + plan.offset, plan.bytes};
    return Status::Ok;
}
} // namespace plrmcfg
