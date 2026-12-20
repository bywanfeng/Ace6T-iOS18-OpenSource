// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <sys/errno.h>
#include "Adsp/Ace6tSpeakerProtection.h"
#include "Adsp/QcomGlink.h"
#include "PlrAudioPcm.hpp"

namespace plraudio {
namespace route {
constexpr unsigned kViPort = 0x2011, kSpeakerPort = 0x2012;
constexpr uint32_t kOpen = 0x01001000, kConfig = 0x01001006;
constexpr unsigned kOverhead = GPR_HEADER_BYTES + 16;
static_assert(Ace6tSpeaker::kShmemMediaFormat[11] == ACE6T_AUDIO_RATE &&
              Ace6tSpeaker::kShmemMediaFormat[13] == 0x00170018 &&
              Ace6tSpeaker::kShmemMediaFormat[14] == 0x00020001 &&
              Ace6tSpeaker::kI2sMediaFormat[8] == ACE6T_AUDIO_RATE &&
              Ace6tSpeaker::kI2sMediaFormat[9] == 0x00020018 &&
              kPeriodBytes == 2880, "PLR110 Q23 stereo playback contract");

struct File {
    const char *name;
    unsigned bytes, crc, client, opcode;
};
// The build checks SHA-256 via plr_acdb.files. The runtime CRC only checks
// that the mounted bytes match the selected export during this read.
constexpr File files[] = {
    {"plr110-vi-graph.bin", 608, 0x5a2df6a3, kViPort, kOpen},
    {"plr110-vi-cal.bin", 576, 0xf4824f59, kViPort, kConfig},
    {"plr110-speaker-graph.bin", 3072, 0x5eee2736, kSpeakerPort, kOpen},
    {"plr110-speaker-cal.bin", 6904, 0x13a97444, kSpeakerPort, kConfig},
    {"plr110-speaker-volume.bin", 176, 0x49935c06, kSpeakerPort, kConfig}
};
inline uint32_t crc(const uint8_t *p, unsigned n) {
    uint32_t state = ~0u;
    for (unsigned i = 0; i < n; ++i) {
        state ^= p[i];
        for (unsigned b = 0; b < 8; ++b)
            state = (state >> 1) ^ ((0u - (state & 1u)) & 0xedb88320u);
    }
    return ~state;
}

struct Plan {
    // One instance per owner, never on the kernel stack. The read buffer is
    // not mapped for DMA and no pointer to it is published to the DSP.
    uint8_t input[6904];
    uint8_t body[GPR_MAX_PACKET - GPR_HEADER_BYTES];
    uint8_t packet[GPR_MAX_PACKET];
    unsigned index, records, packets, largest;

    // An APM parameter is four words, payload, then alignment to eight bytes.
    // Reject malformed records even if an earlier record ended at a valid split.
    static unsigned record(const uint8_t *p, unsigned left) {
        if (left < 16) return 0;
        uint32_t h[4];
        __builtin_memcpy(h, p, sizeof(h));
        if (!h[0] || !h[1] || h[3] || !h[2] || h[2] > left - 16) return 0;
        const unsigned length = 16u + ((h[2] + 7u) & ~7u);
        return length <= left ? length : 0;
    }

    template<class Inspect>
    int encode(unsigned client, unsigned port, unsigned opcode, const void *payload,
               unsigned bytes, unsigned limit, Inspect &inspect) {
        GprPacket p{};
        p.src_domain = GPR_DOMAIN_APPS;
        p.dst_domain = GPR_DOMAIN_ADSP;
        p.src_port = client;
        p.dst_port = port;
        p.token = packets + 1;
        p.opcode = opcode;
        const auto n = gpr_encode(packet, limit, &p, payload, bytes);
        if (!n) return EMSGSIZE;
        if (!inspect(packet, n)) return EPROTO;
        if (largest < n) largest = n;
        ++packets;
        return 0;
    }

    template<class Inspect>
    int filePackets(const File &f, unsigned limit, Inspect &inspect) {
        if (!f.bytes || f.bytes > sizeof(input) || limit > GPR_MAX_PACKET || limit <= kOverhead)
            return EINVAL;
        const unsigned room = limit - kOverhead;
        // OPEN must remain a single graph. SET_CFG may split only immediately
        // before another complete module parameter.
        if (f.opcode == kOpen && f.bytes > room) return EMSGSIZE;
        for (unsigned off = 0; off < f.bytes;) {
            unsigned chunk = 0;
            while (off + chunk < f.bytes) {
                const auto span = record(input + off + chunk, f.bytes - off - chunk);
                if (!span) return EPROTO;
                if (span > room) return EMSGSIZE;
                if (span > room - chunk) break;
                chunk += span;
                ++records;
            }
            const uint32_t header[] = {0, 0, 0, chunk};
            __builtin_memcpy(body, header, sizeof(header));
            __builtin_memcpy(body + sizeof(header), input + off, chunk);
            if (const int rc = encode(f.client, GPR_PORT_APM, f.opcode, body,
                                      chunk + 16, limit, inspect)) return rc;
            off += chunk;
        }
        return 0;
    }

    // Build only OPEN/SET_CFG in host memory. No handle, MAP, PRM, AMDB,
    // PREPARE, START, WRITE, RPC or GLINK send is available to this code.
    template<class Read, class Inspect>
    int build(unsigned limit, Read read, Inspect inspect) {
        using namespace Ace6tSpeaker;
        index = records = packets = largest = 0;
        if (limit > GPR_MAX_PACKET || limit <= kOverhead) return EINVAL;
        struct Config { unsigned port; const void *data; unsigned bytes; };
        const Config vi[] = {
            {kViSource, kViMedia, sizeof(kViMedia)}, {kViSource, kViInterface, sizeof(kViInterface)}
        };
        const Config protection[] = {
            {GPR_PORT_APM, kTfaParameters, sizeof(kTfaParameters)},
            {kViLoopback, kViLoopbackMedia, sizeof(kViLoopbackMedia)}
        };
        const Config output[] = {
            {kShmem, kShmemMediaFormat, sizeof(kShmemMediaFormat)},
            {kI2s, kI2sMediaFormat, sizeof(kI2sMediaFormat)},
            {kI2s, kI2sInterface, sizeof(kI2sInterface)},
            {kDecode, &kDecoderOutput, sizeof(kDecoderOutput)},
            {kConvert, &kConverterOutput, sizeof(kConverterOutput)},
            {kHardwareReference, kReferenceSink, sizeof(kReferenceSink)},
            {kHardwareReference, kReferenceMode, sizeof(kReferenceMode)}
        };
        auto controls = [&](unsigned client, const auto &group) {
            for (const auto &c : group)
                if (const int rc = encode(client, c.port, kConfig, c.data, c.bytes, limit, inspect)) return rc;
            return 0;
        };
        for (const auto &f : files) {
            ++index;
            if (f.bytes > sizeof(input)) return EMSGSIZE;
            if (const int rc = read(f, input)) return rc;
            if (crc(input, f.bytes) != f.crc) return EILSEQ;
            if (const int rc = filePackets(f, limit, inspect)) return rc;
            const int rc = index == 2 ? controls(kViPort, vi) :
                           index == 4 ? controls(kSpeakerPort, protection) :
                           index == 5 ? controls(kSpeakerPort, output) : 0;
            if (rc) return rc;
        }
        return 0;
    }
};

struct Credits {
    unsigned rpc, gpr, online;
    void sample(const QcomGlink &link) {
        rpc = gpr = online = 0;
        if (link.broken) return;
        for (const auto &ch : link.channel) {
            if (!ch.used || !ch.up) continue;
            const bool fast = !__builtin_memcmp(ch.name, "fastrpcglink-apps-dsp", sizeof("fastrpcglink-apps-dsp"));
            if (!fast && __builtin_memcmp(ch.name, "adsp_apps", sizeof("adsp_apps"))) continue;
            online |= fast ? 1u : 2u;
            for (const auto &it : ch.remote) {
                if (!it.valid || it.busy) continue;
                if (fast) rpc += it.size >= 40;
                else if (gpr < it.size) gpr = it.size;
            }
        }
    }
};

struct Monitor {
    uint64_t start;
    unsigned next;
    static constexpr unsigned schedule[] = {0, 50, 250, 1000, 3000, 10000, 30000};
    bool done() const { return next >= sizeof(schedule) / sizeof(schedule[0]); }
    bool due(uint64_t now) {
        if (done() || now < start || now - start < schedule[next]) return false;
        do { ++next; } while (!done() && now - start >= schedule[next]);
        return true;
    }
};
}
}
