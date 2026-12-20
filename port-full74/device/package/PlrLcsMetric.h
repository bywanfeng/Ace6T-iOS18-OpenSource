// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <limits.h>
#include <stdio.h>
#include <string.h>

#define PLR_LCS_METRIC "PLR LCS v1 sample=%u item=%u files=%u path=%u ext=%u parent=%u host=%u member=%u err=%u"

#define PLR_LCS_DETAIL "PLR LCS v2 sample=%u item=%u ms=%llu end=%llu bid=%u url=%u " \
    "child=%u urlchild=%u uuid=%u src=%u have=%u same=%u reuse=%u err=%u"
#define PLR_LCS_DETAIL_MAX 156u

// Only decimal counters are emitted. Reject signs, extra leading zeros,
// oversized timestamps and unknown fields without scanf integer overflow.
static inline int plr_lcs_detail_metric(const char *s)
{
    static const char *const labels[] = {
        "PLR LCS v2 sample=", " item=", " ms=", " end=", " bid=", " url=",
        " child=", " urlchild=", " uuid=", " src=", " have=", " same=", " reuse=", " err="
    };
    static const unsigned long long limits[] = {
        2, 2, ULLONG_MAX, ULLONG_MAX, 21, 21, 21, 21, 21, 4, 31, 31, 30, 31
    };
    if (!s || strnlen(s, PLR_LCS_DETAIL_MAX + 1) > PLR_LCS_DETAIL_MAX) return 0;
    unsigned long long start = 0;
    for (size_t i = 0; i < sizeof labels / sizeof labels[0]; ++i) {
        size_t len = strlen(labels[i]);
        if (strncmp(s, labels[i], len)) return 0;
        s += len;
        if (*s < '0' || *s > '9' || (*s == '0' && s[1] >= '0' && s[1] <= '9')) return 0;
        unsigned long long number = 0;
        do {
            unsigned digit = (unsigned)(*s++ - '0');
            if (number > (ULLONG_MAX - digit) / 10) return 0;
            number = number * 10 + digit;
        } while (*s >= '0' && *s <= '9');
        if (number > limits[i]) return 0;
        if (i == 2) start = number;
        if (i == 3 && number < start) return 0;
        if (i == 12 && (number & 1)) return 0;
    }
    return !*s;
}

// Restrict the optional logdump fallback to canonical counters from this probe.
// No free-form fields from the rest of the touch process are needed.
static inline int plr_lcs_metric(const char *s)
{
    if (s && !strncmp(s, "PLR LCS v2 ", 11)) return plr_lcs_detail_metric(s);
    unsigned sample, item, files, path, ext, parent, host, member, err;
    if (!s || strnlen(s, 128) >= 128 ||
        sscanf(s, "PLR LCS v1 sample=%1u item=%1u files=%2u path=%2u ext=%1u parent=%1u host=%1u member=%1u err=%3u",
               &sample, &item, &files, &path, &ext, &parent, &host, &member, &err) != 9 ||
        sample > 2 || item > 2 || files > 15 || path > 63 || ext > 5 ||
        parent > 5 || host > 5 || member > 4 || err > 255) return 0;
    char expected[128];
    int n = snprintf(expected, sizeof expected, PLR_LCS_METRIC,
                     sample, item, files, path, ext, parent, host, member, err);
    return n > 0 && (size_t)n < sizeof expected && !strcmp(expected, s);
}
