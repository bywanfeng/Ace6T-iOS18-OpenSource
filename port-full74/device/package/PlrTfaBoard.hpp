// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrPlayback.hpp"

namespace plraudio::tfa {
// Only the kernel's serialized audio owner can install these capabilities.
// A time-limited supervisor must independently own the thermal cutout,
// paired hard mute, watchdog, GPIO and the two-channel VI capture. Nothing
// here confers those rights on a client of the public audio service.
struct Supervisor {
    void *ctx;
    uint64_t generation,source,snapshot;
    unsigned preEnable[2];
    bool (*owns)(void *,uint64_t,const PlrAudioLease &);
    bool (*records)(void *,uint64_t,calibration::Snapshot &);
    bool (*limits)(void *,uint64_t,unsigned,uint64_t &,bool &,bool &);
    bool (*feedback)(void *,uint64_t,SpeakerFeedback &);
    bool (*reset)(void *,uint64_t);
};
extern "C" bool plr_tfa_stage(const PlrAudioLease *,const uint8_t *,unsigned);
extern "C" bool plr_tfa_supervise(const Supervisor *);
extern "C" bool plr_tfa_join(Playback *,const PlrAudioLease *);
extern "C" void plr_tfa_end();
}
