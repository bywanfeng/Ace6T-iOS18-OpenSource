// SPDX-License-Identifier: BSD-2-Clause-Patent
// The only permitted message bodies for sensitive FXLOG events are constants.
// No identifiers, message fragments, numbers, lengths or hashes are exported.
#pragma once
#include <stddef.h>
#include <string.h>

static inline int plrCellularProcess(const char *name)
{
    return name && (!strncmp(name, "CommCenter", 10) || !strcmp(name, "MobilePhone") ||
                    !strcmp(name, "callservicesd") || !strcmp(name, "WirelessRadioManagerd"));
}

static inline const char *plrLogBody(const char *name, const char *text)
{
    // Match across punctuation, whitespace and case before any printf precision
    // truncation. Suppress multiline, binary, non-ASCII and oversize messages.
    int sensitive = !name || !*name || plrCellularProcess(name);
    if (!text) return "privacy=protected event=unknown";
    char lower[421], compact[421];
    size_t n = 0, letters = 0;
    unsigned digits = 0;
    for (; n < 420 && text[n]; ++n) {
        unsigned char c = (unsigned char)text[n];
        if (c < 32 || c > 126 || c == '@' || c == '*' || c == '+' || c == '%') sensitive = 1;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        lower[n] = (char)c;
        if (c >= 'a' && c <= 'z') compact[letters++] = (char)c;
        if (c >= '0' && c <= '9') {
            if (++digits >= 7) sensitive = 1;
        } else if (!strchr(" ()./-", c)) digits = 0;
    }
    if (text[n]) sensitive = 1;
    lower[n] = compact[letters] = 0;
    static const char *const protectedWords[] = {
        "commcenter", "mobilephone", "callservicesd", "wirelessradiomanagerd",
        "baseband", "telephony", "cellular", "sim", "uim", "qrtr", "qmi", "mpss",
        "imei", "imsi", "iccid", "meid", "eid", "msisdn", "subscriber", "serial",
        "udid", "ecid", "deviceid", "equipmentid", "phone", "dial", "telnumber",
        "phonenumber", "caller", "callee", "callid", "contact", "voicemail", "soscall",
        "sms", "imsuser", "puk", "pin", "uuid", "mailaddress", "credential", "password", "passcode", "authorization", "authkit", "token",
        "account", "keybag", "ssid", "macaddress", "private", "activation", "anisette",
    };
    for (size_t i = 0; !sensitive && i < sizeof protectedWords / sizeof protectedWords[0]; ++i)
        sensitive = strstr(compact, protectedWords[i]) != NULL;
    if (!sensitive && !strstr(lower, "tel:") && !strstr(lower, "sip:")) return text;
    if (strstr(lower, "timeout") || strstr(lower, "timed out")) return "privacy=protected event=timeout";
    if (strstr(lower, "denied")) return "privacy=protected event=denied";
    if (strstr(lower, "unsupported")) return "privacy=protected event=unsupported";
    if (strstr(lower, "unavailable")) return "privacy=protected event=unavailable";
    if (strstr(lower, "fault") || strstr(lower, "crash")) return "privacy=protected event=fault";
    if (strstr(lower, "error") || strstr(lower, "fail") || strstr(lower, "invalid"))
        return "privacy=protected event=error";
    return "privacy=protected event=observed";
}
