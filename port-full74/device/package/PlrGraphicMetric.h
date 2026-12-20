// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdio.h>
#include <string.h>

#define PLR_GRAPHIC_METRIC "PLR graphic v1 sample=%u kind=%u scale=%u placeholder=%u w=%u h=%u alpha=%u opaque=%u span=%u rc=%u"
static inline int plr_graphic_metric(const char *s) {
    unsigned sample, kind, scale, placeholder, w, h, alpha, opaque, span, rc;
    if (!s || strnlen(s, 128) >= 128 ||
        sscanf(s, "PLR graphic v1 sample=%1u kind=%1u scale=%1u placeholder=%1u w=%3u h=%3u alpha=%6u opaque=%3u span=%3u rc=%1u",
               &sample, &kind, &scale, &placeholder, &w, &h, &alpha, &opaque, &span, &rc) != 10 ||
        sample > 1 || kind > 3 || scale < 2 || scale > 3 || placeholder > 2 ||
        w > 512 || h > 512 || alpha > w*h || opaque > 256 || span > 255 ||
        (span && opaque < 2) || rc > 7 || (rc && (alpha || opaque || span)) || (!rc && (!w || !h)))
        return 0;
    char expected[128];
    int n = snprintf(expected, sizeof expected, PLR_GRAPHIC_METRIC, sample, kind,
                     scale, placeholder, w, h, alpha, opaque, span, rc);
    return n > 0 && (size_t)n < sizeof expected && !strcmp(s, expected);
}
