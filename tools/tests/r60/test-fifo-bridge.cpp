// SPDX-License-Identifier: BSD-2-Clause-Patent
// ctypes bridge used by the optional offline reference comparison.
#include "PlrMpssSnapshot.hpp"
extern "C" unsigned readsnapshot(const uint8_t *data, unsigned n) {
    const auto q=plrmpss::smem::snapshot(data,n);
    return q.result | (q.items<<8) | (q.state<<16) | (q.restart<<24);
}
