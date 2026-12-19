// SPDX-License-Identifier: BSD-2-Clause-Patent
// Allocation-free SNS client wire format. Also compiled by the host tests.
#pragma once
#include <stdint.h>

namespace plrmotion {
enum Sensor : unsigned { Accel, Gyro, Mag, Count };
static constexpr const char *names[] = {"accel", "gyro", "mag"};
struct Descriptor {uint8_t bytes[38];};
constexpr Descriptor hidDescriptor(unsigned sensor) {
    if (sensor >= Count) return {};
    const uint8_t primary[] = {3, 9, 10};
    const uint8_t usage[] = {0x73, 0x7a, 0x8b};
    const uint8_t first[] = {0x53, 0x57, 0x85};
    return {{
        0x06,0x00,0xff,0x09,primary[sensor],0xa1,0x01, // vendor application
        0x05,0x20,0x09,usage[sensor],0xa1,0x00,        // physical sensor
        0x0a,first[sensor],0x04,0x0a,uint8_t(first[sensor]+1),0x04,0x0a,uint8_t(first[sensor]+2),0x04,
        0x16,0x01,0x80,0x26,0xff,0x7f,                 // logical -32767..32767
        0x55,uint8_t(sensor == Accel ? 0x0d : 0x0f),   // exponent -3 or -1
        0x75,0x10,0x95,0x03,0x81,0x02,0xc0,0xc0
    }};
}

struct Uid {
    uint64_t low, high;
    bool valid() const {return low || high;}
    bool operator==(Uid rhs) const {return low == rhs.low && high == rhs.high;}
};
constexpr Uid lookup{0xababababababababULL, 0xababababababababULL};
struct Sample {uint64_t ticks; int16_t xyz[3]; uint8_t accuracy;};

inline uint64_t le(const uint8_t *p, unsigned n) {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i) v |= uint64_t(p[i]) << (i * 8);
    return v;
}

// All nested payloads are <128 bytes. Each field length fits in one varint byte.
inline unsigned request(uint8_t (&out)[96], unsigned sensor, Uid uid, uint16_t transaction) {
    if (sensor >= Count || !transaction || uid == lookup) return 0;
    const bool query = !uid.valid();
    if (query) uid = lookup;
    unsigned n = 12; // 7-byte QMI header + TLV id/size + array size
    auto put = [&](uint64_t v, unsigned bytes = 1) {
        for (unsigned i = 0; i < bytes; ++i) {out[n++] = uint8_t(v); v >>= 8;}
    };
    put(0x0a); put(18); put(0x09); put(uid.low, 8); put(0x11); put(uid.high, 8);
    put(0x15); put(query ? 512 : 513, 4);
    put(0x1a); put(4); put(0x08); put(1); put(0x10); put(0); // APSS, wakeup
    put(0x22); const unsigned body = n++;
    put(0x12); const unsigned payload = n++;
    if (query) {
        const unsigned chars = sensor == Accel ? 5 : sensor == Gyro ? 4 : 3;
        put(0x0a); put(chars);
        for (unsigned i = 0; i < chars; ++i) put(uint8_t(names[sensor][i]));
        put(0x10); put(1); // register for delayed sensor availability
        put(0x18); put(1); // default sensor only
    } else {
        put(0x0d); put(sensor == Mag ? 0x41c80000 : 0x42480000, 4); // IEEE754 25/50 Hz
    }
    out[payload] = uint8_t(n - payload - 1);
    put(0x18); put(0); // non-passive
    out[body] = uint8_t(n - body - 1);
    const unsigned length = n;
    n = 0;
    put(0); put(transaction, 2); put(0x20, 2); put(length - 7, 2);
    put(1); put(length - 10, 2); put(length - 12, 2);
    return length; // small indications, no jumbo request
}

// Exact rational conversion from raw IEEE754 bits. A kernel thread must not use FP/SIMD.
// Units per LSB are 0.001 g, 0.1 degrees/second and 0.1 microtesla respectively.
inline bool scale(unsigned sensor, uint32_t bits, int16_t &out) {
    const unsigned e = (bits >> 23) & 255;
    if (sensor >= Count || e > 138) return false; // also excludes infinities and NaNs
    if (e < 116) {out = 0; return true;} // <2^-11, below half an LSB for every scale
    const uint64_t significand = (bits & 0x7fffffu) | 0x800000u;
    const uint64_t mul[] = {100000000, 5729578, 10};
    const uint64_t div[] = {980665, 10000, 1};
    const uint64_t denominator = div[sensor] << (150 - e);
    const uint64_t value = (significand * mul[sensor] + denominator / 2) / denominator;
    if (value > 32767) return false;
    out = int16_t(bits >> 31 ? -int32_t(value) : int32_t(value));
    return true;
}

struct Span {const uint8_t *p; unsigned n;};
struct Field {unsigned tag; uint64_t value; Span bytes;};
inline bool varint(Span &s, uint64_t &v) {
    v = 0;
    for (unsigned shift = 0; shift <= 63 && s.n; shift += 7) {
        const unsigned b = *s.p++;
        --s.n;
        if (shift == 63 && b > 1) return false;
        v |= uint64_t(b & 127) << shift;
        if (b < 128) return true;
    }
    return false;
}
inline bool take(Span &s, Field &f) {
    uint64_t key, n;
    if (!varint(s, key) || key < 8 || key > 0xffffffffu) return false;
    f.tag = unsigned(key);
    switch (key & 7) {
    case 0: return varint(s, f.value);
    case 1: n = 8; break;
    case 2: if (!varint(s, n)) return false; break;
    case 5: n = 4; break;
    default: return false;
    }
    if (n > s.n) return false;
    f.bytes = {s.p, unsigned(n)};
    if ((key & 7) != 2) f.value = le(s.p, unsigned(n));
    s.p += n;
    s.n -= unsigned(n);
    return true;
}
inline bool parseUid(Span s, Uid &id) {
    unsigned seen = 0;
    while (s.n) {
        Field f;
        if (!take(s, f)) return false;
        if (f.tag == 9 && !(seen & 1)) {seen |= 1; id.low = f.value;}
        else if (f.tag == 17 && !(seen & 2)) {seen |= 2; id.high = f.value;}
        else return false;
    }
    return seen == 3 && id.valid();
}
inline bool parseLookup(Span s, unsigned sensor, Uid &id) {
    bool matched = false;
    while (s.n) {
        Field f;
        if (!take(s, f)) return false;
        if (f.tag == 0x0a) {
            if (matched || sensor >= Count) return false;
            const char *name = names[sensor];
            unsigned i = 0;
            while (i < f.bytes.n && name[i] && f.bytes.p[i] == uint8_t(name[i])) ++i;
            if (name[i] || (i != f.bytes.n && !(i + 1 == f.bytes.n && !f.bytes.p[i]))) return false;
            matched = true;
        } else if (f.tag == 0x12) {
            Uid candidate{};
            if (!parseUid(f.bytes, candidate) || candidate == lookup) return false;
            if (!id.valid()) id = candidate;
        }
    }
    return matched;
}
inline bool parseVector(Span s, unsigned sensor, Sample &sample) {
    unsigned axes = 0;
    bool status = false;
    while (s.n) {
        Field f;
        if (!take(s, f)) return false;
        if (f.tag == 0x0d || f.tag == 0x0a) { // packed or unpacked repeated float
            if (f.bytes.n % 4) return false;
            for (unsigned i = 0; i < f.bytes.n; i += 4) {
                if (axes == 3 || !scale(sensor, uint32_t(le(f.bytes.p + i, 4)), sample.xyz[axes])) return false;
                ++axes;
            }
        } else if (f.tag == 0x10) {
            if (status || f.value > 3) return false;
            sample.accuracy = uint8_t(f.value);
            status = true;
        }
    }
    return axes == 3 && status;
}

struct Event {uint32_t id; uint64_t ticks; Span payload;};
inline bool parseEvent(Span s, Event &e) {
    unsigned seen = 0;
    while (s.n) {
        Field f;
        if (!take(s, f)) return false;
        if (f.tag == 13 && !(seen & 1)) {seen |= 1; e.id = uint32_t(f.value);}
        else if (f.tag == 17 && !(seen & 2)) {seen |= 2; e.ticks = f.value;}
        else if (f.tag == 26 && !(seen & 4)) {seen |= 4; e.payload = f.bytes;}
        else return false;
    }
    return seen == 7;
}

// Commit only after validating the whole indication. Coalesce a burst to its newest sample.
enum Result { Invalid, Ignored, Resolved, Unavailable, Measurement };
inline Result indication(Span s, unsigned sensor, Uid &uid, Sample &last) {
    if (sensor >= Count || s.n > 4096) return Invalid;
    Uid source{}, resolved{};
    Span rest = s;
    while (rest.n) {
        Field f;
        if (!take(rest, f)) return Invalid;
        if (f.tag == 10 && (source.valid() || !parseUid(f.bytes, source))) return Invalid;
    }
    if (!source.valid()) return Invalid;
    if (!(source == lookup) && !(source == uid)) return Ignored;
    Result result = Ignored;
    Sample candidate = last;
    while (s.n) {
        Field f;
        if (!take(s, f)) return Invalid;
        if (f.tag != 18) continue;
        Event event{};
        if (!parseEvent(f.bytes, event)) return Invalid;
        if (source == lookup) {
            if (event.id != 768) continue;
            resolved = {};
            if (!parseLookup(event.payload, sensor, resolved)) return Invalid;
            result = resolved.valid() ? Resolved : Unavailable;
        } else if (event.id == 1025 && event.ticks > candidate.ticks) {
            if (!parseVector(event.payload, sensor, candidate)) return Invalid;
            candidate.ticks = event.ticks;
            result = Measurement;
        }
    }
    if ((result == Resolved || result == Unavailable) && !(uid == resolved)) {
        uid = resolved;
        last = {};
    } else if (result == Measurement) last = candidate;
    return result;
}
}
