// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOService.h>
#include "PlrLease.hpp"
// A passive worker entry. No auto-start or firmware access. Queries IOMedia on demand.
// A trusted board provider must keep the frozen metadata and pages pinned for
// as long as the owner is retained. Call only from a sleepable worker with no
// matching locks held. Inputs and owner are kernel objects, never wire data.
struct PlrGroupResult { IOReturn status; unsigned phase, slot, registered; };
PlrGroupResult plr_publish_group(IOService *parent,OSObject *owner,
                                  const plrgroup::Inventory *snapshot);
