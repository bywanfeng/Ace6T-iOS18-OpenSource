// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <kern/clock.h>
#include <IOKit/IOLib.h>
#include "PlrModemRuntime.hpp"

namespace {
plrmpss::Runtime owner;
uint64_t nowMs() {
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000;
}
}
namespace plrmpss {
Runtime &runtime() { return owner; }
uint64_t runtimeClock(const void *) { return nowMs(); }
void sampleRuntime(const smem::Observation &o) {
    owner.observe(o, nowMs());
}
}
extern "C" bool pong_modem_is_powered() { return owner.powered(nowMs()); }
extern "C" bool pong_modem_is_ready() { return owner.ready(nowMs()); }
extern "C" void pong_modem_request_data_port() { owner.request(nowMs()); }
extern "C" int pong_modem_data_port_status() { return owner.status(nowMs()); }
