// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 minimal daily-driver touch-backlight synchronization daemon.
// Synchronizes com.apple.backboardd.backlight.changed on GOP displays without a
// hardware backlight driver, on initial boot and after every SpringBoard reload.
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <notify.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

extern int proc_listpids(uint32_t, uint32_t, void *, int);
extern int proc_name(int, void *, uint32_t);

static pid_t springboard_pid(void) {
    pid_t pids[2048];
    pid_t found = 0;
    int bytes = proc_listpids(1, 0, pids, (int)sizeof(pids));
    if (bytes <= 0) {
        bytes = proc_listpids(4, (uint32_t)getuid(), pids, (int)sizeof(pids));
    }
    for (int i = 0; i < bytes / (int)sizeof(pid_t); ++i) {
        char name[64] = {};
        if (pids[i] > found && proc_name(pids[i], name, (uint32_t)sizeof(name)) > 0 &&
            strcmp(name, "SpringBoard") == 0) {
            found = pids[i];
        }
    }
    return found;
}

static uint64_t find_button_sender(void) {
    io_iterator_t iter = 0;
    uint64_t sender = 0;
    uint64_t fallback = 0;
    if (IOServiceGetMatchingServices(0, IOServiceMatching("IOHIDEventDriver"), &iter) != KERN_SUCCESS) {
        return 0;
    }
    io_service_t service;
    while ((service = IOIteratorNext(iter))) {
        CFTypeRef product = IORegistryEntryCreateCFProperty(service, CFSTR("Product"), NULL, 0);
        if (product && CFGetTypeID(product) == CFStringGetTypeID()) {
            if (CFEqual(product, CFSTR("PLR110 Hardware Buttons"))) {
                IORegistryEntryGetRegistryEntryID(service, &sender);
            } else if (!fallback && CFEqual(product, CFSTR("Offline HID input probe"))) {
                IORegistryEntryGetRegistryEntryID(service, &fallback);
            }
        }
        if (product) CFRelease(product);
        IOObjectRelease(service);
    }
    IOObjectRelease(iter);
    return sender ? sender : fallback;
}

static void keyboard_pulse(FILE *log, unsigned usage) {
    void *iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW);
    void *(*createClient)(CFAllocatorRef) = iokit ? dlsym(iokit, "IOHIDEventSystemClientCreate") : NULL;
    CFTypeRef (*createEvent)(CFAllocatorRef, uint64_t, uint32_t, uint32_t, int, uint32_t) =
        iokit ? dlsym(iokit, "IOHIDEventCreateKeyboardEvent") : NULL;
    void (*setSender)(CFTypeRef, uint64_t) = iokit ? dlsym(iokit, "IOHIDEventSetSenderID") : NULL;
    void (*dispatch)(void *, CFTypeRef) = iokit ? dlsym(iokit, "IOHIDEventSystemClientDispatchEvent") : NULL;
    if (!createClient || !createEvent || !setSender || !dispatch) {
        fprintf(log, "keyboard missing IOKit HID symbols\n");
        return;
    }
    uint64_t sender = find_button_sender();
    void *client = createClient(NULL);
    fprintf(log, "keyboard usage=%u sender=%llu client=%p\n", usage, (unsigned long long)sender, client);
    if (!client || !sender) {
        if (client) CFRelease(client);
        return;
    }
    for (int down = 1; down >= 0; --down) {
        CFTypeRef event = createEvent(NULL, mach_absolute_time(), 12, usage, down, 0);
        if (!event) break;
        setSender(event, sender);
        dispatch(client, event);
        CFRelease(event);
        usleep(100000);
    }
    CFRelease(client);
}

static unsigned synchronize_touch(FILE *log, void *library, int relaunch) {
    mach_port_t (*serverPort)(void) = library ? dlsym(library, "SBSSpringBoardServerPort") : NULL;
    int (*getFactor)(mach_port_t, float *) = library ? dlsym(library, "SBGetCurrentBacklightFactor") : NULL;
    int (*undim)(void) = library ? dlsym(library, "SBSUndimScreen") : NULL;
    if (!serverPort || !getFactor || !undim) {
        fprintf(log, "missing SpringBoardServices interface\n");
        return 0;
    }
    int token = 0;
    if (notify_register_check("com.apple.backboardd.backlight.changed", &token)) {
        return 0;
    }
    unsigned mismatch = 0, cycle = 0, undim_sent = 0, synchronized = 0;
    for (unsigned sample = 0; sample < 60; ++sample) {
        sleep(2);
        mach_port_t port = serverPort();
        float factor = -1.0f;
        int get = port ? getFactor(port, &factor) : -1;
        uint64_t state = UINT64_MAX;
        uint32_t notify_status = notify_get_state(token, &state);
        fprintf(log, "sample=%u get=%d factor=%.2f bb_status=%u bb_state=%llu relaunch=%d\n",
                sample, get, factor, notify_status, (unsigned long long)state, relaunch);
        if (get || notify_status) continue;
        if (factor > 0.9f && state >= 99 && state <= 100 && (!relaunch || cycle)) {
            fprintf(log, "touch-state synchronized relaunch=%d cycle=%u\n", relaunch, cycle);
            synchronized = 1;
            break;
        }
        if (!cycle && factor > 0.9f && (state == 0 || relaunch) && ++mismatch >= 2) {
            fprintf(log, "touch-state power transition relaunch=%d\n", relaunch);
            keyboard_pulse(log, 48); // Consumer Power
            cycle = sample + 1;
        }
        if (cycle && !undim_sent && sample >= cycle + 1) {
            fprintf(log, "touch-state undim status=%d\n", undim());
            undim_sent = 1;
        }
    }
    notify_cancel(token);
    return synchronized;
}

extern int plr_ui_probe(void);

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc == 2 && !strcmp(argv[1], "--ui-probe")) return plr_ui_probe();
    if (argc != 1) return 64;
    FILE *log = fopen("/private/var/mobile/Library/Logs/plr-touch-state.log", "a");
    if (!log) log = stderr;
    setvbuf(log, NULL, _IOLBF, 0);
    fprintf(log, "plr-touch-state start pid=%d uid=%d\n", getpid(), getuid());

    void *sb_lib = dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices", RTLD_NOW);
    unsigned synced = synchronize_touch(log, sb_lib, 0);
    pid_t session_pid = springboard_pid();
    fprintf(log, "plr-touch-state initial SpringBoard pid=%d sync=%u\n", session_pid, synced);

    for (;;) {
        sleep(3);
        pid_t current = springboard_pid();
        if (current && current != session_pid) {
            fprintf(log, "plr-touch-state SpringBoard reload old=%d new=%d\n", session_pid, current);
            session_pid = current;
            unsigned restored = synchronize_touch(log, sb_lib, 1);
            fprintf(log, "plr-touch-state reload restored=%u pid=%d\n", restored, current);
        }
    }
}
