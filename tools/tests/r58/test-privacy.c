// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic strings only, no device, files or OS logging.
#include "PlrLogPrivacy.h"
#include <stdio.h>
#include <stdlib.h>

#define TEST(x) do { if (!(x)) { fprintf(stderr, "privacy check at %d\n", __LINE__); abort(); } } while (0)

int main(void)
{
    const char *names[] = {"CommCenter", "CommCenterMobileHelper", "MobilePhone",
                           "callservicesd", "WirelessRadioManagerd"};
    const char *samples[] = {"canary", "timed out canary", "denied canary", "unsupported canary",
                             "unavailable canary", "fault canary", "error canary"};
    const char *kinds[] = {"observed", "timeout", "denied", "unsupported", "unavailable", "fault", "error"};
    for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) {
        TEST(plrCellularProcess(names[i]));
        for (unsigned j = 0; j < sizeof samples / sizeof *samples; ++j) {
            const char *result = plrLogBody(names[i], samples[j]);
            TEST(!strncmp(result, "privacy=protected event=", 24));
            TEST(!strcmp(result + 24, kinds[j]));
        }
    }
    const char *events[] = {"I.M.E.I=canary", "UIM service canary", "SIMStatus canary", "iCcId=canary",
        "MEID-canary", "MSISDN=canary", "IMSI=canary", "PIN canary", "PUK canary",
        "canary\r\nACE6T_GPU", "canary\033", "canary\xff", "tel:canary", "*#06# canary",
        "canary / +00(000)000-0000", "000 000 0000", "canary@example.invalid",
        "commCenter error canary", "service callservicesd canary", "Password=canary",
        "Bluetooth MAC address=canary", "ssid=canary", "activation token canary",
        "phoneNumber canary", "device identifier canary", NULL};
    for (unsigned i = 0; events[i]; ++i) {
        const char *result = plrLogBody("SpringBoard", events[i]);
        TEST(result != events[i] && !strncmp(result, "privacy=protected event=", 24));
    }
    const char *ordinary[] = {"native-metal: render failed method=3", "plr-camera-hal: unavailable",
                              "Ace6t speaker fault", "PowerLog BatteryUsage error", "ARSession error"};
    for (unsigned i = 0; i < sizeof ordinary / sizeof *ordinary; ++i)
        TEST(plrLogBody("backboardd", ordinary[i]) == ordinary[i]);
    char boundary[428];
    memset(boundary, 'x', sizeof boundary);
    boundary[420] = 0;
    TEST(plrLogBody("backboardd", boundary) == boundary);
    memcpy(boundary + 420, "canary", 7);
    TEST(plrLogBody("backboardd", boundary) != boundary);
    TEST(!strcmp(plrLogBody(NULL, NULL), "privacy=protected event=unknown"));
    puts("PASS FXLOG category allowlist, sensitive messages and ordinary diagnostics");
    return 0;
}
