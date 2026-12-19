// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrScanout.hpp"
namespace plrpanel {
// Called from a sleepable platform worker after a verified firmware lease.
// On success terminate the parent scanout on shutdown, then release both.
// A failed attempt leaves both outputs null and releases the lease.
IOReturn startLegacy(const ScanLease &lease,IOService **provider,IOService **display);
}
