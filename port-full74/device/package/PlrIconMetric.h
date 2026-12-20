// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdio.h>
#include <string.h>

#define PLR_ICON_METRIC "PLR icons v1 sample=%u kind=%u cache=%u w=%u h=%u alpha=%u rc=%u"
static inline int plr_icon_metric(const char *s) {
    unsigned sample, kind, cache, w, h, alpha, rc;
    if (!s || strnlen(s, 128) >= 128 ||
        sscanf(s, "PLR icons v1 sample=%1u kind=%1u cache=%1u w=%3u h=%3u alpha=%6u rc=%1u",
               &sample, &kind, &cache, &w, &h, &alpha, &rc) != 7 ||
        sample > 1 || kind > 5 || cache > 4 || w > 512 || h > 512 || alpha > w * h ||
        rc > 7 || (!rc && (!w || !h)) || (rc && alpha)) return 0;
    char expected[128];
    int n = snprintf(expected, sizeof expected, PLR_ICON_METRIC, sample, kind, cache, w, h, alpha, rc);
    return n > 0 && (size_t)n < sizeof expected && !strcmp(expected, s);
}

static inline int plr_metal_metric(const char *name, const char *s) {
    static const char *const roles[] = {"backboardd", "SpringBoard", "iconservicesagent", "Preferences", "cameracaptured"};
    unsigned role, event;
    if (!name || !s || strnlen(s, 64) >= 64 ||
        sscanf(s, "PLR metal v1 role=%1u event=%1u", &role, &event) != 2 ||
        !role || role > 5 || event > 6 || (!event && role != 3) || strcmp(name, roles[role-1])) return 0;
    char expected[64];
    int n = snprintf(expected, sizeof expected, "PLR metal v1 role=%u event=%u", role, event);
    return n > 0 && (size_t)n < sizeof expected && !strcmp(expected, s);
}
