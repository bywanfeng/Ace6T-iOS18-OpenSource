// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included inside PlrVolumeProvider. Only query the live platform expert.
// Success requires a retained platform reference. The service must hold the
// lifetime of all methods in Resources for the whole exclusion interval.
IOReturn acquirePlatform() {
    auto *expert=IOService::getPlatform();
    if(!expert || expert->isInactive() || isInactive())return kIOReturnNotReady;
    plrboard::Resources r{};
    auto status=static_cast<IOService *>(expert)->callPlatformFunction(
        "PLR110-Copy-Volume-Resources-v1",false,this,&r,nullptr,nullptr);
    if(status!=kIOReturnSuccess)return status;
    if(!r.platform)return kIOReturnBadArgument;
    if(r.platform!=expert || expert!=IOService::getPlatform() ||
       expert->isInactive() || isInactive())status=kIOReturnNotPermitted;
    else status=plr_adopt_volume_resources(r);
    r.platform->release();
    return status;
}
