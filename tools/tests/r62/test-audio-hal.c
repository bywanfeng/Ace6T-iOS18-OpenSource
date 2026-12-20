// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise the pinned production WriteMix code without opening a service.
#if defined(KERNEL) || defined(NDEBUG)
#error Host test only
#endif
#include <CoreAudio/AudioServerPlugIn.h>
#include <stdatomic.h>
#include <math.h>
#include "Ace6tAudioAbi.h"
enum { kOutStream = 3 };
static Ace6tAudioControl *gControl;
static Ace6tAudioRing *gOut;
static _Atomic Float32 gVolume = 1.0f;
static _Atomic uint32_t gInactiveFrames, gFullFrames, gOverlapFrames;
static _Atomic uint32_t gGapFrames, gMaxGapFrames, gClippedSamples;
static _Atomic int64_t gLastOutputEnd;
#include "mix.inc"

int writeMix(Ace6tAudioControl *control, Ace6tAudioRing *ring, float *samples, UInt32 frames) {
    gControl = control;
    gOut = ring;
    AudioServerPlugInIOCycleInfo info = {0};
    info.mOutputTime.mSampleTime = (Float64)ring->produced;
    return DoIOOperation(NULL, 2, kOutStream, 1, kAudioServerPlugInIOOperationWriteMix,
                         frames, &info, samples, NULL);
}
