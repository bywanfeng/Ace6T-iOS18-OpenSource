// SPDX-License-Identifier: BSD-2-Clause-Patent
// Called outside the Nuwa stream/device locks. The kernel owns all PMIC state.
#pragma once
#include <IOKit/IOKitLib.h>
#include <math.h>
#include <dlfcn.h>

// Private IOKit export on this 22G100 target. Absence disables control.
typedef kern_return_t (*PlrSetProperties)(io_registry_entry_t, CFTypeRef);
static PlrSetProperties plr_torch_writer(void) {
    return (PlrSetProperties)dlsym(RTLD_DEFAULT, "IORegistryEntrySetCFProperties");
}

static io_service_t plr_torch_service(void) {
    CFMutableDictionaryRef match = IOServiceMatching("AppleH13CamIn");
    return match ? IOServiceGetMatchingService(0, match) : IO_OBJECT_NULL;
}

static bool plr_torch_key(NSString *key) {
    return [key isEqualToString:@"TorchLevel"] || [key isEqualToString:@"TorchAvailable"];
}

static OSStatus plr_copy_torch(bool rear, NSString *key, void *result) {
    CFTypeRef *out = result;
    *out = NULL;
    io_service_t service = rear ? plr_torch_service() : IO_OBJECT_NULL;
    id enabled = service ? CFBridgingRelease(IORegistryEntryCreateCFProperty(
        service, CFSTR("TorchAvailable"), NULL, 0)) : nil;
    bool ready = plr_torch_writer() && [enabled isKindOfClass:NSNumber.class] && [enabled boolValue];
    if ([key isEqualToString:@"TorchAvailable"]) {
        *out = CFBridgingRetain(@(ready));
    } else if (ready) {
        id value = CFBridgingRelease(IORegistryEntryCreateCFProperty(
            service, CFSTR("TorchMilliAmp"), NULL, 0));
        if ([value isKindOfClass:NSNumber.class] && [value unsignedLongLongValue] <= 300)
            *out = CFBridgingRetain(@([value doubleValue] / 300.0));
    }
    if (service) IOObjectRelease(service);
    return *out ? noErr : kNuwaErrNotSupported;
}

static OSStatus plr_set_torch(bool rear, NSString *key, CFTypeRef value) {
    if (!rear || ![key isEqualToString:@"TorchLevel"]) return kNuwaErrNotSupported;
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID()) return kNuwaErrParam;
    double level = [(__bridge NSNumber *)value doubleValue];
    if (!isfinite(level) || level < 0 || level > 1) return kNuwaErrParam;
    unsigned steps = (unsigned)(level * 30.0);
    if (level > 0 && !steps) steps = 1;
    PlrSetProperties writeProperties = plr_torch_writer();
    if (!writeProperties) return kNuwaErrNotSupported;
    io_service_t service = plr_torch_service();
    if (!service) return kNuwaErrNotSupported;
    NSDictionary *request = @{@"TorchMilliAmp": @(steps * 10)};
    kern_return_t rc = writeProperties(service, (__bridge CFDictionaryRef)request);
    IOObjectRelease(service);
    nuwa_cam_log("TorchLevel request=%u mA status=0x%x", steps * 10, rc);
    return rc == KERN_SUCCESS ? noErr : kNuwaErrNotSupported;
}
