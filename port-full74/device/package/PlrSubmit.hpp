// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "PlrCallers.hpp"
#include <libkern/c++/OSSymbol.h>

namespace plrpanel {
// The presenter retains the immutable frame until this synchronous call
// returns. The client stays alive across concurrent driver termination.
inline IOReturn submitCompleted(IOService *provider, Frame &frame) {
    if (!provider || provider->isInactive() || strcmp(provider->getName(), "plr-scanout"))
        return kIOReturnNotReady;
    auto *category = OSSymbol::withCString("plr-display");
    if (!category) return kIOReturnNoMemory;
    IOService *client = provider->copyClientWithCategory(category);
    category->release();
    if (!client) return kIOReturnNotReady;
    IOReturn status = kIOReturnNotOpen;
    if (!client->isInactive() && client->getProvider() == provider &&
        client->metaCast("PlrFramePort") && provider->isOpen(client))
        status = provider->messageClient(frameReady, client, &frame, sizeof(frame));
    client->release();
    return status;
}
}
