# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Adapt 22G100 Apple80211 and WCN7750 receive handling. No active scans or auto-join."""

COUNTERS = r'''
// v1 kinds: GET / SET / KEV post / link outcome. Do not log user fields,
// payloads, interface identifiers or unrecognised ioctl numbers.
uint32_t plrJoinRequests, plrEventPosts, plrFailures;
uint32_t plrScanShort, plrScanPrefix, plrScanStale, plrScanBusy;
void plrWlanRecord(unsigned kind, int code, int status) {
    constexpr int known[] = {
        0, Ssid, AuthType, CipherKey, Channel, PowerSave, Bssid, Scan, ScanResult,
        Capabilities, State, PhyMode, OpMode, Rssi, Noise, Power, Associate,
        AssociateResult, Disassociate, SupportedChannels, Locale, Deauth,
        DriverVersion, HardwareVersion, Country, ScanMultiple, ScanCacheClear,
        CurrentNetwork, HardwareChannels, int(kRssiEvent)
    };
    constexpr unsigned slots = sizeof(known) / sizeof(known[0]);
    static uint32_t totals[4][slots][2];
    if (kind >= 4) return;
    unsigned slot = 0;
    for (unsigned i = 1; i < slots; ++i) {
        if (code == known[i] && (kind == 2 || code != int(kRssiEvent))) {
            slot = i;
            break;
        }
    }
    if (kind == 2) __atomic_fetch_add(&plrEventPosts, 1, __ATOMIC_RELAXED);
    if (status) __atomic_fetch_add(&plrFailures, 1, __ATOMIC_RELAXED);
    const auto n = __atomic_add_fetch(&totals[kind][slot][status != 0], 1, __ATOMIC_RELAXED);
    if (n && !(n & (n - 1))) {
        const unsigned err = status >= 0 && status < 255 ? unsigned(status) : 255u;
        IOLog("PLR wlan v1 kind=%u code=%u err=%u n=%u\n", kind, unsigned(known[slot]), err, n);
    }
}

// One survey worker. daemon is a recent process-name sample, not liveness.
// scans = successful surveys, reads = named, complete 22G100 scan records,
// joins = all SET Associate attempts before validation, events = KEV attempts,
// errors = nonzero statuses (includes normal enumeration end and ENOENT).
void plrWlanSnapshot() {
    static uint64_t next;
    static unsigned sample;
    if (sample >= 64 || mach_absolute_time() < next) return;
    ++sample;
    clock_interval_to_deadline(sample < 12 ? 15000 : 300000, kMillisecondScale, &next);
    const auto readCount = [](const uint32_t &v) { return __atomic_load_n(&v, __ATOMIC_RELAXED); };
    IOLog("PLR wlan v2 sample=%u daemon=%u opens=%u req=%u scans=%u reads=%u joins=%u events=%u errors=%u\n",
          sample, unsigned(readCount(wifiDaemonPid) != 0), readCount(registryOpens),
          readCount(requestCount), readCount(scansCompleted), readCount(resultsRead),
          readCount(plrJoinRequests), readCount(plrEventPosts), readCount(plrFailures));
    IOLog("PLR wlan v3 sample=%u short=%u prefix=%u stale=%u busy=%u\n", sample,
          readCount(plrScanShort), readCount(plrScanPrefix), readCount(plrScanStale), readCount(plrScanBusy));
}
'''

SCAN_STATE = r'''
// 22G100 IO80211 _Apple80211Scan at 0x210399d24 and the async path at
// 0x210392d7c both set request type 11 and length 0x8d8. The final 16 bytes
// of the newer structure are not part of the reply expected by this system.
constexpr unsigned plrScanReplyBytes = offsetof(Result, timestamp) + sizeof(Result::timestamp);
static_assert(plrScanReplyBytes == 0x8d8 && offsetof(Result, elements) == 0x8c,
              "22G100 scan reply");

// Under lock, cursor is the first uncommitted index. A faulting copyout
// releases only its reservation. Another reader can commit a later item
// without causing this one to disappear. Reset invalidates old completions.
enum class PlrScanSlot : uint8_t { Free, Reserved, Delivered };
PlrScanSlot plrScanSlots[kAce6tWifiMaxBss];
uint64_t plrScanGeneration;
// The WPSS worker owns one survey at a time, including its early boot survey.
// Delivery generations also advance on cached requests and EIO. Neither
// invalidates an in-flight physical survey. Power-off and cache clear do.
enum class PlrSurvey { Live, Cleared, PoweredOff };
PlrSurvey plrSurvey;
uint32_t plrSurveyMask = kPlrAllChannels;
unsigned plrAvailableChannels = kAce6tWifiChannelCount;
Ace6tWifiScanRequest plrInFlight, plrView;
uint64_t plrLastAir[kAce6tWifiChannelCount], plrLinkSince;
// A narrow sweep is not evidence of a broad one. Its positive result is
// reusable for that channel alone, on the same association, for five seconds.
uint64_t plrLastOne[kAce6tWifiChannelCount], plrAirLink;
uint32_t plrAirJoin;
void plrForgetAir() {
    bzero(plrLastAir, sizeof(plrLastAir));
    bzero(plrLastOne, sizeof(plrLastOne));
}
// The worker stores the last actual survey in plrInFlight. A cached
// delivery never changes it. Only one successful, same-link, same-mask,
// same-name physical observation may short-circuit a repeated survey.
uint32_t plrSurveyJoin;
uint64_t plrSurveyLink, plrNamedAt;
uint32_t plrCacheAnswers;
bool plrMatchesName(const Ace6tWifiBss &row, const Ace6tWifiScanRequest &r) {
    return row.ssidBytes == r.ssidBytes && !memcmp(row.ssid, r.ssid, r.ssidBytes);
}
bool plrRecent(uint64_t start, uint64_t now, unsigned ms) {
    if (!start || start > now) return false;
    uint64_t ns;
    absolutetime_to_nanoseconds(now - start, &ns);
    return ns / 1000000 < ms;
}
void plrScanAdvanceLocked() {
    while (cursor < cacheCount && plrScanSlots[cursor] == PlrScanSlot::Delivered) ++cursor;
}
void plrScanResetLocked(unsigned count, uint32_t view = kPlrAllChannels) {
    ++plrScanGeneration;
    plrView = {};
    plrView.channels = view;
    cacheCount = count;
    cursor = 0;
    bzero(plrScanSlots, sizeof(plrScanSlots));
    if (!count) {
        plrNamedAt = 0;
        plrForgetAir();
        return;
    }
    const uint64_t now = mach_absolute_time();
    for (unsigned i = 0; i < count; ++i) {
        const auto &row = cache[i];
        if (!(view & plrChannelBit(row.frequency)) ||
            (row.seenAt && !plrRecent(row.seenAt, now, 45000)))
            plrScanSlots[i] = PlrScanSlot::Delivered;
    }
    plrScanAdvanceLocked();
}

// A connected scan must not take the single radio away during DHCP.
// A completed broad request only covers undirected scans. Do not infer
// a named observation from a broad result or a miss.
bool plrCacheCanAnswer(const Ace6tWifiScanRequest &r) {
    const uint64_t now = mach_absolute_time();
    if (linked && plrRecent(plrLinkSince, now, 15000)) return true;
    if (!cacheCount || !r.channels) return false;
    if (r.ssidBytes)
        return linked && !connecting && !joinPending && plrSurveyLink &&
            plrSurveyLink == plrLinkSince && plrSurveyJoin == joinGeneration &&
            r.channels == plrInFlight.channels && r.ssidBytes == plrInFlight.ssidBytes &&
            !memcmp(r.ssid, plrInFlight.ssid, r.ssidBytes) &&
            plrRecent(plrNamedAt, now, 5000);
    const bool single = !(r.channels & (r.channels - 1));
    if ((!linked && single) || plrAirLink != (linked ? plrLinkSince : 0) ||
        plrAirJoin != joinGeneration || connecting || joinPending) return false;
    if (single) {
        const auto index = static_cast<unsigned>(__builtin_ctz(r.channels));
        if (index >= plrAvailableChannels) return false;
        const auto observed = plrLastOne[index];
        if (plrRecent(observed, now, 5000)) {
            for (unsigned i = 0; i < cacheCount; ++i)
                if ((r.channels & plrChannelBit(cache[i].frequency)) &&
                    cache[i].seenAt == observed) return true;
        }
    }
    for (unsigned i = 0; i < plrAvailableChannels; ++i) {
        if ((r.channels & (1u << i)) &&
            !plrRecent(plrLastAir[i], now, linked ? 25000u : 18000u)) return false;
    }
    for (unsigned i = 0; i < cacheCount; ++i)
        if ((r.channels & plrChannelBit(cache[i].frequency)) &&
            plrRecent(cache[i].seenAt, now, 35000)) return true;
    return false;
}
void plrLimitNameLocked(const Ace6tWifiScanRequest &r) {
    if (!r.ssidBytes) return;
    plrView.ssidBytes = r.ssidBytes;
    memcpy(plrView.ssid, r.ssid, r.ssidBytes);
    for (unsigned i = 0; i < cacheCount; ++i) {
        if (!plrMatchesName(cache[i], r))
            plrScanSlots[i] = PlrScanSlot::Delivered;
    }
    plrScanAdvanceLocked();
}

void plrCachedViewLocked(const Ace6tWifiScanRequest &r) {
    plrScanResetLocked(cacheCount, r.channels);
    plrLimitNameLocked(r);
}

// A dynamic scan updates one channel at a time. Keep other channels for
// cache reads and association, without presenting them as newly heard.
// Prefer fresh BSSIDs and retain the most recently refreshed rows first.
void plrScanPublishLocked(const Ace6tWifiBss *rows, unsigned count, int status) {
    unsigned keep = 0;
    plrNamedAt = 0;
    if (status) {
        // Preserve old rows for a later cache query, not as new results.
        keep = cacheCount;
        count = 0;
    } else {
        const auto now = mach_absolute_time();
        const bool broad = (plrSurveyMask & (plrSurveyMask - 1)) != 0;
        const bool directed = scanRunning && plrInFlight.ssidBytes;
        if (directed && linked && plrSurveyJoin == joinGeneration && plrSurveyLink == plrLinkSince) {
            for (unsigned i = 0; i < count; ++i) {
                const auto &row = rows[i];
                if ((plrSurveyMask & plrChannelBit(row.frequency)) &&
                    plrMatchesName(row, plrInFlight) && row.seenAt > plrNamedAt &&
                    plrRecent(row.seenAt, now, 5000)) plrNamedAt = row.seenAt;
            }
        }
        if (scanRunning) {
            if (plrAirLink != plrSurveyLink || plrAirJoin != plrSurveyJoin) plrForgetAir();
            plrAirLink = plrSurveyLink;
            plrAirJoin = plrSurveyJoin;
            for (unsigned i = 0; i < plrAvailableChannels; ++i) {
                if (!(plrSurveyMask & (1u << i))) continue;
                plrLastOne[i] = 0;
                if (!directed) plrLastAir[i] = broad && count ? now : 0;
                if (!linked || broad || directed) continue;
                for (unsigned j = 0; j < count; ++j) {
                    const auto &row = rows[j];
                    if ((plrChannelBit(row.frequency) & (1u << i)) &&
                        row.seenAt > plrLastOne[i] && plrRecent(row.seenAt, now, 5000))
                        plrLastOne[i] = row.seenAt;
                }
            }
        }
        for (unsigned i = 0; i < cacheCount && count + keep < kAce6tWifiMaxBss; ++i) {
            const auto &row = cache[i];
            if (row.seenAt && !plrRecent(row.seenAt, now, 45000)) continue;
            if (plrSurveyMask & plrChannelBit(row.frequency)) {
                // A named result is not a replacement for the whole channel.
                // It does replace the requested name on that channel. A
                // successful empty survey must not replay an older hit.
                if (directed && plrMatchesName(row, plrInFlight)) continue;
                // A wide survey can miss one beacon. Preserve its real age,
                // but never synthesize a fresh sample or extend the expiry.
                if (!directed && !(scanRunning && broad &&
                    plrRecent(row.seenAt, now, 35000))) continue;
            }
            unsigned j = 0;
            while (j < count && memcmp(cache[i].bssid, rows[j].bssid, sizeof(cache[i].bssid))) ++j;
            if (j < count) continue;
            if (keep != i) cache[keep] = cache[i];
            ++keep;
        }
        if (keep && count) memmove(cache + count, cache, keep * sizeof(*cache));
    }
    if (count) memcpy(cache, rows, count * sizeof(*rows));
    plrScanResetLocked(count + keep, status ? 0u : plrSurveyMask);
    if (scanRunning) plrLimitNameLocked(plrInFlight);
    // A failed refresh cannot validate a previous request on its own.
    if (status) plrForgetAir();
}
'''


def adapt(text):
    def replace(before, after):
        nonlocal text
        if text.count(before) != 1:
            raise ValueError('unexpected 22G100 Wi-Fi source at ' + before.splitlines()[0])
        text = text.replace(before, after, 1)

    replace('int ace6t_wifi_net_start(const uint8_t mac[6], unsigned domain)',
            'int ace6t_wifi_net_start(const uint8_t mac[6], unsigned domain, unsigned capacity)')
    replace('    status = ifnet_attach(interface, nullptr);',
            '''    plrAvailableChannels = capacity < kAce6tWifiChannelCount ? capacity : kAce6tWifiChannelCount;
    status = ifnet_attach(interface, nullptr);''')
    replace('    online = radioOn = true;', '''    plrSurvey = PlrSurvey::Live;
    plrSurveyMask = kPlrAllChannels;
    ++plrPowerEpoch;
    online = true;
    radioOn = !plrOffRequested;''')
    replace('        list->count = kAce6tWifiChannelCount;', '        list->count = plrAvailableChannels;')
    anchor = 'uint64_t nextDaemonSample;\n'
    replace(anchor, anchor + COUNTERS + SCAN_STATE + POWER_STATE)
    replace('    kev_post_msg(&event);',
            '    plrWlanRecord(2, int(code), kev_post_msg(&event));')
    replace('        return command == kGet80211 ? getRequest(request) : setRequest(ifp, request);',
            '''        const int type = request.type;
        const bool isSet = command == kSet80211;
        if (isSet && type == Associate) __atomic_fetch_add(&plrJoinRequests, 1, __ATOMIC_RELAXED);
        const int status = isSet ? setRequest(ifp, request) : getRequest(request);
        plrWlanRecord(isSet ? 1u : 0u, type, status);
        return status;''')
    anchor = r'''    IOLog("Ace6t Wi-Fi: link up generation=%u frequency=%u rssi=%d snr=%d\n",
        generation, bss.frequency, bss.rssi, bss.snr);'''
    replace(anchor, anchor + '\n    plrWlanRecord(3, 1, 0);')
    replace('    if (current) postAssociationEvent();',
            '''    plrWlanRecord(3, current ? 2 : 3, status);
    if (current) postAssociationEvent();''')
    anchor = '    IOLockLock(lock);\n    const bool pending = scanPending;'
    replace(anchor, '    plrWlanSnapshot();\n' + anchor)
    # All resets run under the same lock, including cached scan replay,
    # end-of-enumeration, power-off, cache clear, stop and survey replacement.
    if text.count('cacheCount = cursor = 0;') != 3:
        raise ValueError('unexpected Wi-Fi scan reset sites')
    text = text.replace('cacheCount = cursor = 0;', 'plrScanResetLocked(0);')
    replace('if (!current) cursor = 0;', '''if (!current) {
            const auto last = plrView;
            plrScanResetLocked(cacheCount, last.channels);
            plrLimitNameLocked(last);
        }''')
    replace('        plrScanResetLocked(0);\n        IOLockUnlock(lock);\n        return 0;',
            '''        plrScanResetLocked(0);
        if (plrSurvey == PlrSurvey::Live) plrSurvey = PlrSurvey::Cleared;
        IOLockUnlock(lock);
        return 0;''')
    replace('    Ace6tWifiScanRequest scan{};', '''    Ace6tWifiScanRequest scan{};
    if (!request.data || request.data > UINT64_MAX - request.length ||
        request.length < (request.type == Scan ? 0x38u : SHENG_WIFI_SCAN_TYPE + 4u))
        return EINVAL;''')
    replace('    // An ordinary scan request can carry a single SSID. Multiple-scan uses a',
            '''    const int channelStatus = plrReadChannels(request, scan);
    if (channelStatus) return channelStatus;
    // An ordinary scan request can carry a single SSID. Multiple-scan uses a''')
    replace('''        if (!copyin(request.data + 16, &length, sizeof(length)) &&
            length > 0 && length <= sizeof(scan.ssid) && length <= request.length - 20) {
            if (!copyin(request.data + 20, scan.ssid, length))
                scan.ssidBytes = length;
        }''',
            '''        if (copyin(request.data + 16, &length, sizeof(length))) return EFAULT;
        if (length > sizeof(scan.ssid) || length > request.length - 20) return EINVAL;
        if (length && copyin(request.data + 20, scan.ssid, length)) return EFAULT;
        scan.ssidBytes = length;''')
    replace('int readScanResult(const Request &request, bool current = false) {',
            READ_CHANNELS + 'int readScanResult(const Request &request, bool current = false) {')
    replace('''        if (scanType == SHENG_WIFI_SCAN_TYPE_CACHED && cacheCount) {
            cursor = 0;
            // The survey thread emits event 10 after the ioctl has returned.
            if (!scanPending && !scanRunning) cachedScan = scanPending = true;''',
            '''        // Type 3 reads the cache immediately even if empty. A cache
        // lookup must never start a survey or overwrite a queued refresh.
        if (scanType == SHENG_WIFI_SCAN_TYPE_CACHED || !scan.channels) {
            plrCachedViewLocked(scan);
            if (!scanPending && (!scanRunning || plrSurvey == PlrSurvey::PoweredOff))
                cachedScan = scanPending = true;''')
    replace('        request = pendingScan;', '''        request = pendingScan;
        if (plrCacheCanAnswer(request)) {
            plrCachedViewLocked(request);
            cachedScan = scanPending = false;
            const unsigned answers = ++plrCacheAnswers;
            IOLockUnlock(lock);
            IOLog("PLR wlancache v1 served=%u mask=%x\\n", answers, request.channels);
            postEvent(kScanEvent);
            return false;
        }
        plrInFlight = request;
        plrNamedAt = 0;
        plrSurveyJoin = joinGeneration;
        plrSurveyLink = linked ? plrLinkSince : 0;
        plrSurveyMask = request.channels;
        plrSurvey = PlrSurvey::Live;''')
    replace('    if (enabled && !status) {', '''    if (plrSurvey != PlrSurvey::Live) {
        // Do not let an old survey publish after OFF -> ON. A live caller
        // waiting through an explicit cache clear can enumerate an empty view.
        const bool notify = enabled && scanRunning && plrSurvey == PlrSurvey::Cleared;
        scanRunning = false;
        plrSurvey = PlrSurvey::Live;
        IOLockUnlock(lock);
        if (notify) postEvent(kScanEvent);
        return;
    }
    if (scanRunning && (plrSurveyJoin != joinGeneration ||
        plrSurveyLink != (linked ? plrLinkSince : 0))) status = ECANCELED;
    if (enabled && (!status || scanRunning)) plrScanPublishLocked(results, count, status);
    if (enabled && !status) {''')
    replace('''        memcpy(cache, results, count * sizeof(*results));
        cacheCount = count;
        cursor = 0;\n''', '')
    anchor = 'void ace6t_wifi_net_scan_complete(const Ace6tWifiBss *results, unsigned count, int status) {\n'
    replace(anchor, anchor + '''    if (!status && (count > kAce6tWifiMaxBss || (count && !results))) status = EINVAL;
''')
    anchor = '    const auto &bss = current ? connectedBss : cache[index];'
    replace(anchor, '''    if (!request.data || !request.length) {
        IOLockUnlock(lock);
        return EINVAL;
    }
    const uint64_t generation = plrScanGeneration;
    if (!current) {
        while (index < cacheCount && plrScanSlots[index] != PlrScanSlot::Free) ++index;
        if (index >= cacheCount) {
            IOLockUnlock(lock);
            __atomic_fetch_add(&plrScanBusy, 1, __ATOMIC_RELAXED);
            return EAGAIN;
        }
    }
''' + anchor + '''
    if (bss.ssidBytes > sizeof(result.ssid)) {
        IOLockUnlock(lock);
        return EINVAL;
    }
    if (!current) plrScanSlots[index] = PlrScanSlot::Reserved;''')
    replace('    if (!current) ++cursor;\n', '')
    replace('''    if (!status && !current && result.ssid_length)
        __atomic_fetch_add(&resultsRead, 1, __ATOMIC_RELAXED);''',
            '''    if (current) return status;
    IOLockLock(lock);
    if (generation != plrScanGeneration) {
        __atomic_fetch_add(&plrScanStale, 1, __ATOMIC_RELAXED);
    } else if (status || request.length < plrScanReplyBytes) {
        plrScanSlots[index] = PlrScanSlot::Free;
        if (!status) {
            auto *counter = request.length <= offsetof(Result, elements) ? &plrScanShort : &plrScanPrefix;
            __atomic_fetch_add(counter, 1, __ATOMIC_RELAXED);
        }
    } else {
        plrScanSlots[index] = PlrScanSlot::Delivered;
        plrScanAdvanceLocked();
        if (result.ssid_length) __atomic_fetch_add(&resultsRead, 1, __ATOMIC_RELAXED);
    }
    IOLockUnlock(lock);''')
    if text.count('cursor = 0;') != 1 or text.count('++cursor;') != 1:
        raise ValueError('untracked Wi-Fi scan cursor update')
    for indent in ('            ', '                '):
        # Match the complete line with its newline, including the fallback pass.
        candidate = '\n' + indent + 'const auto &candidate = cache[i];'
        replace(candidate, candidate + '\n' + indent +
                'if (!plrRecent(candidate.seenAt, mach_absolute_time(), 45000)) continue;')
    replace('    connectedBss = bss;', '    connectedBss = bss;\n    plrLinkSince = mach_absolute_time();')
    replace('    linked = false;\n    linkInfo = {};', '    linked = false;\n    plrLinkSince = 0;\n    linkInfo = {};')
    return _adapt_data(_adapt_power(text))


READ_CHANNELS = r'''// 22G100 IO80211 sends up to 400 12-byte entries. Only use the intersection
// with our existing passive channel table and the negotiated WMI credit.
// Read in small groups, before taking the lock. A truncated/faulted list
// must not silently turn a single-channel request into a whole-band survey.
int plrReadChannels(const Request &r, Ace6tWifiScanRequest &scan) {
    const unsigned at = r.type == Scan ? SHENG_WIFI_SCAN_ONE_CHANNEL_COUNT
                                       : SHENG_WIFI_SCAN_MULTIPLE_CHANNEL_COUNT;
    static_assert(sizeof(RadioChannel) == SHENG_WIFI_SCAN_CHANNEL_ENTRY, "22G100 channel");
    if (r.length <= at) return 0; // Legacy prefix without a channel count.
    if (r.length < at + 4) return EINVAL;
    uint32_t n;
    if (copyin(r.data + at, &n, sizeof(n))) return EFAULT;
    if (!n) return 0;
    if (n > 400 || n > (r.length - at - 4) / sizeof(RadioChannel)) return EINVAL;
    scan.channels = 0;
    for (unsigned offset = 0; offset < n;) {
        RadioChannel group[16];
        const unsigned take = n - offset < 16 ? n - offset : 16;
        if (copyin(r.data + at + 4 + offset * sizeof(*group), group, take * sizeof(*group))) return EFAULT;
        for (unsigned j = 0; j < take; ++j) {
            const auto &ch = group[j];
            const unsigned bands = ch.flags & (SHENG_WIFI_CHANNEL_2GHZ | SHENG_WIFI_CHANNEL_5GHZ | 0x2000u);
            if (bands != SHENG_WIFI_CHANNEL_2GHZ && bands != SHENG_WIFI_CHANNEL_5GHZ) continue;
            scan.channels |= plrChannelBit(sheng_wifi_channel_mhz(ch.number, ch.flags));
        }
        offset += take;
    }
    scan.channels &= (1u << plrAvailableChannels) - 1u;
    return 0;
}

'''


def _once(text, old, new):
    if text.count(old) != 1:
        raise ValueError('unexpected WPSS source at ' + old.splitlines()[0])
    return text.replace(old, new, 1)


def adapt_header(text):
    text = _once(text, 'int ace6t_wifi_net_start(const uint8_t mac[6], unsigned country);',
                 'int ace6t_wifi_net_start(const uint8_t mac[6], unsigned country, unsigned capacity);')
    text = _once(text, 'void ace6t_wifi_net_stop();',
                 'void ace6t_wifi_net_stop();\nbool ace6t_wifi_net_radio_enabled();\nvoid ace6t_wifi_net_traffic();\n'
                 'unsigned ace6t_wifi_net_rx_retry();\n'
                 'bool ace6t_wifi_net_commit_tx(uint32_t, unsigned, void (*)(void *), void *);')
    return _once(text, 'struct Ace6tWifiScanRequest {', '''// The ioctl, result cache and WMI builder share board table indices.
static_assert(kAce6tWifiChannelCount < 32, "PLR passive channel mask");
constexpr uint32_t kPlrAllChannels = (1u << kAce6tWifiChannelCount) - 1u;
inline uint32_t plrChannelBit(uint32_t mhz) {
    for (unsigned i = 0; i < kAce6tWifiChannelCount; ++i)
        if (kAce6tWifiChannels[i] == mhz) return 1u << i;
    return 0;
}

struct Ace6tWifiScanRequest {
    uint32_t channels = kPlrAllChannels;''')


def adapt_probe(text):
    text = _adapt_receive(text)
    text = _adapt_link(_adapt_rings(_adapt_traffic(_adapt_phy(text))))
    text = _once(text, 'ace6t_wifi_net_start(mac, scanCountry);',
                 'ace6t_wifi_net_start(mac, scanCountry, htc.scanChannelCapacity());')
    text = _once(text, '    if (!frequency || bssid[0] & 1) return false;',
                 '    if (!(filter.channels & plrChannelBit(frequency)) || bssid[0] & 1) return false;')
    text = _once(text, '        uint32_t scan[42] = {scanId,',
                 '''        unsigned selected = 0;
        for (unsigned i = 0; i < count; ++i)
            if (filter.channels & (1u << i)) ++selected;
        if (!selected) return ENOTSUP;
        uint32_t scan[42] = {scanId,''')
    text = _once(text, '0x800011, 0, count, 1};', '0x800011, 0, selected, 1};')
    return _once(text, '''        auto *list = tlv.append(arrayU32, 4 * count);
        for (unsigned i = 0; i < count; ++i) putLittle(list + 4 * i, frequencies[i], 4);''',
                 '''        auto *list = tlv.append(arrayU32, 4 * selected);
        for (unsigned i = 0; i < count; ++i) {
            if (!(filter.channels & (1u << i))) continue;
            putLittle(list, frequencies[i], 4);
            list += 4;
        }''')


# R62: keep user intent separate from transport availability. A worker
# returning an error must never count as a successful Power SET or leave an
# AssociationResult of pending. No automatic restart or automatic association.
POWER_STATE = r'''
// Protected by lock. The initial policy is unchanged. Only a successful user
// request changes it, never a daemon PID change, controller stop or timeout.
bool plrOffRequested;
uint64_t plrPowerEpoch, plrPowerTicket, plrPowerApplied;
uint64_t plrJoinTicket, plrJoinApplied;

uint64_t plrRequestEpoch() {
    IOLockLock(lock);
    const uint64_t n = plrPowerEpoch;
    IOLockUnlock(lock);
    return n;
}
'''


POWER = r'''    if (request.type == Power) {
        uint32_t data[3];
        if (!request.data || request.length < sizeof(data)) return EINVAL;
        IOLockLock(lock);
        const uint64_t ticket = ++plrPowerTicket;
        IOLockUnlock(lock);
        const int status = copyin(request.data, data, sizeof(data));
        if (status) return status;
        // One station. Require a complete, unambiguous radio state.
        if (data[0] != 1 || data[1] != 1 || data[2] > 1) return EINVAL;
        const bool requested = data[2] != 0;
        bool wasLinked = false, wasAssociating = false;
        mbuf_t pending = nullptr;
        IOLockLock(lock);
        if (ticket <= plrPowerApplied || (!online && requested)) {
            const int error = online ? ECANCELED : ENETDOWN;
            IOLockUnlock(lock);
            return error;
        }
        // A newer SET may finish while an older one sleeps in copyin.
        plrPowerApplied = ticket;
        plrOffRequested = !requested;
        if (radioOn == requested) {
            IOLockUnlock(lock);
            return 0;
        }
        ++plrPowerEpoch;
        radioOn = requested;
        if (!radioOn) {
            wasAssociating = joinPending || connecting;
            ++joinGeneration;
            joinPending = connecting = false;
            associationResult = 2;
            bzero(&pendingJoin, sizeof(pendingJoin));
            plrScanResetLocked(0);
            plrSurvey = PlrSurvey::PoweredOff;
            scanPending = cachedScan = false;
            pendingScan = {};
            wasLinked = linked;
            pending = clearLinkLocked();
        }
        const auto generation = joinGeneration;
        IOLockUnlock(lock);
        IOLog("Ace6t Wi-Fi: radio power=%u generation=%u\n", unsigned(requested), generation);
        if (pending) mbuf_freem_list(pending);
        if (wasLinked) {
            postLinkEvent(ifp, false);
            postAssociationDown();
        }
        if (wasAssociating) postAssociationEvent();
        postEvent(kPowerEvent);
        return 0;
    }
'''


STOP = r'''    if (lock) {
        // Stop accepting work before detaching the ifnet. The worker has
        // stopped, so there will be no future scan or join completion.
        IOLockLock(lock);
        const bool wasOn = online && radioOn;
        const bool wasLinked = linked, wasJoining = joinPending || connecting;
        online = radioOn = false;
        ++plrPowerEpoch;
        plrPowerApplied = plrPowerTicket;
        ++joinGeneration;
        joinPending = connecting = false;
        associationResult = 2;
        bzero(&pendingJoin, sizeof(pendingJoin));
        scanPending = cachedScan = scanRunning = false;
        pendingScan = {};
        plrSurvey = PlrSurvey::PoweredOff;
        plrScanResetLocked(0);
        mbuf_t pending = clearLinkLocked();
        IOLockUnlock(lock);
        if (pending) mbuf_freem_list(pending);
        if (wasLinked && interface) {
            postLinkEvent(interface, false);
            postAssociationDown();
        }
        if (wasJoining) postAssociationEvent();
        if (wasOn) postEvent(kPowerEvent);
        __atomic_store_n(&wifiDaemonPid, 0, __ATOMIC_RELAXED);
        IOLog("PLR wlanstop v1 on=%u joining=%u linked=%u\n",
            unsigned(wasOn), unsigned(wasJoining), unsigned(wasLinked));
    }
'''


def _adapt_power(text):
    def block(first, end, new):
        nonlocal text
        at = text.index(first)
        text = _once(text, text[at:text.index(end, at)], new)

    block('    if (request.type == Power) {', '    if (request.type == ScanCacheClear)', POWER)
    block('    if (lock) {\n        ace6t_wifi_net_link_down();', '    if (networkStack &&', STOP)
    # An ioctl may block in copyin. Recheck its epoch before committing.
    text = _once(text, '    if (request.type == Associate) {', '''    if (request.type == Associate) {
        IOLockLock(lock);
        const auto epoch = plrPowerEpoch;
        const auto ticket = ++plrJoinTicket;
        IOLockUnlock(lock);''')
    text = _once(text, '        const bool enabled = online && radioOn;\n        if (enabled) {',
                 '''        const bool enabled = online && radioOn && epoch == plrPowerEpoch && ticket > plrJoinApplied;
        if (enabled) {
            plrJoinApplied = ticket;''')
    text = _once(text, '''        const bool wasAssociating = joinPending || connecting;
        ++joinGeneration;''', '''        const bool wasAssociating = joinPending || connecting;
        plrJoinApplied = plrJoinTicket;
        ++joinGeneration;''')
    text = _once(text, '    Ace6tWifiScanRequest scan{};',
                 '''    const auto epoch = plrRequestEpoch();
    Ace6tWifiScanRequest scan{};''')
    text = _once(text, '    const bool enabled = online && radioOn;\n    if (enabled) {',
                 '''    const bool enabled = online && radioOn && epoch == plrPowerEpoch;
    if (enabled) {''')
    text = _once(text, '    const bool pending = scanPending;',
                 '    const bool pending = online && radioOn && scanPending && !scanRunning;')
    text = _once(text, 'scanning = scanPending || scanRunning;',
                 'scanning = scanPending || (scanRunning && plrSurvey != PlrSurvey::PoweredOff);')
    text = _once(text, '    case Power: {', '''    case Power: {
        if (request.length < 3 * sizeof(uint32_t)) return EINVAL;''')
    text = _once(text, '    const bool current = generation == joinGeneration && online && radioOn;',
                 '''    const bool current = generation == joinGeneration && online && radioOn && connecting;''')
    text = _once(text, '    if (!online || !radioOn || joinGeneration != generation) {',
                 '    if (!online || !radioOn || joinGeneration != generation || !connecting) {')
    text = _once(text, 'bool ace6t_wifi_net_cancelled(uint32_t generation) {',
                 '''bool ace6t_wifi_net_radio_enabled() {
    if (!lock) return false;
    IOLockLock(lock);
    const bool enabled = online && radioOn;
    IOLockUnlock(lock);
    return enabled;
}

bool ace6t_wifi_net_cancelled(uint32_t generation) {''')
    text = _once(text, '            associationResult = 0; // 22G100 IOC 21: pending',
                 '''            connecting = false; // supersede the old generation
            associationResult = 0; // 22G100 IOC 21: pending''')
    text = _once(text, '''    const bool wasLinked = linked;
    mbuf_t pending = clearLinkLocked();''',
                 '''    const bool wasLinked = linked;
    if (wasLinked) associationResult = 2;
    mbuf_t pending = clearLinkLocked();''')
    # Discover a replacement daemon on the existing worker. Process presence
    # is telemetry only. Never use a PID to infer or alter power or link state.
    text = _once(text, '''    if (!__atomic_load_n(&wifiDaemonPid, __ATOMIC_RELAXED) && mach_absolute_time() >= nextDaemonSample) {
        clock_interval_to_deadline(1000, kMillisecondScale, &nextDaemonSample);''',
                 '''    if (mach_absolute_time() >= nextDaemonSample) {
        clock_interval_to_deadline(1000, kMillisecondScale, &nextDaemonSample);
        const auto previous = __atomic_load_n(&wifiDaemonPid, __ATOMIC_RELAXED);
        char current[32]{};
        if (previous) proc_name(int(previous), current, sizeof(current));
        uint32_t found = 0;''')
    text = _once(text, '        proc_iterate(allProcesses | noWait, [](proc_t process, void *) {',
                 '''        if (previous && !strcmp(current, "wifid")) found = previous;
        else proc_iterate(allProcesses | noWait, [](proc_t process, void *context) {''')
    text = _once(text, '''            __atomic_store_n(&wifiDaemonPid, pid, __ATOMIC_RELAXED);
            return 1; // PROC_RETURNED_DONE
        }, nullptr, nullptr, nullptr);''',
                 r'''            *static_cast<uint32_t *>(context) = uint32_t(pid);
            return 1; // PROC_RETURNED_DONE
        }, &found, nullptr, nullptr);
        if (found != previous) {
            __atomic_store_n(&wifiDaemonPid, found, __ATOMIC_RELAXED);
            IOLog("PLR wlandaemon v1 present=%u replaced=%u\n",
                  unsigned(found != 0), unsigned(previous && found));
        }''')
    return text


def _adapt_phy(text):
    # SM8845 WMI mode numbers are shared by VDEV_START and PEER_ASSOC.
    # https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8845/blob/oneplus/sm8845_b_16.0.0_ace_6t/vendor/qcom/opensource/wlan/fw-api/fw/wlan_defs.h#L112-L122
    text = _once(text, 'struct Ace6tPhyPlan {', '''// PLR110 WMI WLAN_PHY_MODE: 11NA for 5 GHz, 11NG for 2.4 GHz.
constexpr uint32_t plrHtMode(uint32_t frequency, uint32_t width) {
    if (frequency >= 5000u) return width == 40u ? 6u : 4u;
    return width == 40u ? 7u : 5u;
}

struct Ace6tPhyPlan {''')
    for old, new in (
        ('p.phyMode = hasVht ? 9u : 7u;', 'p.phyMode = hasVht ? 9u : plrHtMode(bss.frequency, p.bwMhz);'),
        ('p.phyMode = hasVht ? 8u : 5u;', 'p.phyMode = hasVht ? 8u : plrHtMode(bss.frequency, p.bwMhz);'),
        ('p.phyMode = 6u; // MODE_11NG_HT40', 'p.phyMode = plrHtMode(bss.frequency, p.bwMhz); // MODE_11NG_HT40'),
        ('p.phyMode = 4u; // MODE_11NG_HT20', 'p.phyMode = plrHtMode(bss.frequency, p.bwMhz); // MODE_11NG_HT20'),
    ):
        text = _once(text, old, new)
    for wide, narrow in ((7, 5), (6, 4)):
        text = _once(text, f'''                else if (phyPlan.bwMhz == 40u) finalMode = {wide}u;
                else finalMode = {narrow}u;''',
                     '''                else finalMode = plrHtMode(bss.frequency, phyPlan.bwMhz);''')
    return text


# The CE cursor references the last returned frame until the next call.
# Recycle only confirmed, in-range completions. WBM ownership mismatches
# and CE geometry failures are a different class and remain hard errors.
RECEIVE = r'''        out = {};
        const auto release = [&] {
            rxIndex = (rxIndex + 1) % kRxEntries;
            bar.write(pipe.shadow + 4, rxIndex * 4);
            bar.write(pipe.shadow, ((rxIndex + kRxEntries - 1) % kRxEntries) * 2);
            receivedFrame = false;
        };
        if (receivedFrame) release();
        int dataStatus = 0;
        unsigned fault = 0;
        if (!wait(timeoutMs, [&] {
            poll();
            dataStatus = serviceData();
            if (dataStatus) return true;
            const auto head = bar.read(pipe.registers + 0x408) & 0xffff;
            if (head >= kRxEntries * 4 || (head & 3)) {
                fault = 1;
                return true;
            }
            if (head == rxIndex * 4) return false;
            const auto *descriptor = dma.bytes() + pipe.statusMemory + rxIndex * 16;
            invalidateWlanReceive(descriptor, 16);
            const unsigned length = le32(descriptor) >> 16;
            if (!length) return false;
            if (length > pipe.maxBytes || length > pipe.stride) {
                fault = 2;
                return true;
            }
            const auto *frame = dma.bytes() + pipe.buffers + rxIndex * pipe.stride;
            invalidateWlanReceive(frame, length);
            unsigned payload = 0, trailer = 0, reason = 0;
            if (length < kHtcHeader) reason = 1;
            else {
                payload = le16(frame + 2);
                trailer = frame[1] & 2 ? frame[4] : 0;
                if (payload > length - kHtcHeader) reason = 2;
                else if (trailer > payload) reason = 3;
            }
            if (reason) {
                // Do not pass bad headers to a WMI waiter or grant credits
                // for them. Consume this one completion within the original
                // timeout. A zero-time poll still examines at most one slot.
                ++cursor.dropped;
                ++cursor.consecutive;
                if (!(cursor.dropped & (cursor.dropped - 1)))
                    IOLog("PLR wlanrx v1 pipe=%u drop=%u count=%u\n",
                          htt ? 1u : 2u, reason, cursor.dropped);
                release();
                if (cursor.consecutive >= kRxEntries) {
                    fault = 3;
                    return true;
                }
                return false;
            }
            cursor.consecutive = 0;
            out = {frame + kHtcHeader, payload - trailer, length, frame[0]};
            if (trailer) receiveCredits(frame + kHtcHeader + payload - trailer, trailer);
            receivedFrame = true;
            return true;
        })) return ETIMEDOUT;
        if (dataStatus) {
            __atomic_store_n(&refillError, dataStatus, __ATOMIC_RELAXED);
            return dataStatus;
        }
        if (fault) {
            IOLog("PLR wlanrx v1 pipe=%u fault=%u\n", htt ? 1u : 2u, fault);
            return EPROTO;
        }
'''


def _adapt_receive(text):
    text = _once(text, '''    status = scanOnce(filter, total, true);''',
                 '''    // A Power OFF between publication and the initial survey wins.
    if (surveyStage >= 6 && !testSsid[0] && !ace6t_wifi_net_radio_enabled()) status = ECANCELED;
    else status = scanOnce(filter, total, true);''')
    # A transport failure is not a rate rejection. Preserve the original
    # status and do not initiate another association on a broken ring.
    retry = 'if (status && status != ECANCELED && !ace6t_wifi_net_cancelled(activeGeneration))'
    if text.count(retry) != 2:
        raise ValueError('unexpected WPSS retry sites')
    text = text.replace(retry, 'if (status && status != ECANCELED && status != EPROTO && !ace6t_wifi_net_cancelled(activeGeneration))')
    text = _once(text, 'struct RxCursor { unsigned index = 0; bool held = false; };',
                 '''struct RxCursor {
        unsigned index = 0, dropped = 0, consecutive = 0;
        bool held = false;
    };''')
    begin = text.index('        if (receivedFrame) {')
    end = text.index('        if (fwTrace && !htt', begin)
    text = _once(text, text[begin:end], RECEIVE)
    text = _once(text, '''        if (trailer) receiveCredits(frame + kHtcHeader + payload - trailer, trailer);
        receivedFrame = true;
        return 0;''', '        return 0;')
    text = _once(text, '        if (head >= kReturnEntries * 8 || (head & 7)) return EPROTO;',
                 r'''        if (head >= kReturnEntries * 8 || (head & 7)) {
            IOLog("PLR wlanrx v1 pipe=0 fault=1\n");
            return EPROTO;
        }''')
    text = _once(text, '                (flags & 0x800001c0u)) return EPROTO;',
                 r'''                (flags & 0x800001c0u)) {
                IOLog("PLR wlanrx v1 pipe=0 fault=%u\n", index >= kDataCount ? 2u :
                    (address != dma.deviceAddress(dataOffset(index)) ? 3u : 4u));
                return EPROTO;
            }''')
    text = _once(text, '            status = htc.receive(pending, poll, 40);\n            if (status && status != ETIMEDOUT) break;',
                 r'''            status = htc.receive(pending, poll, 40);
            if (status && status != ETIMEDOUT) {
                IOLog("PLR wlanidle v1 status=%d phase=%u\n", status, values[Phase]);
                break;
            }''')
    return text

# R63. The native queue supplies flow advisories, packet ownership and
# scheduling. Keep the radio worker as the sole consumer of the TCL ring.
TXSTART = r'''mbuf_tag_id_t plrWifiTag;
bool plrPressure;
uint32_t plrQueued, plrHeld, plrResumed, plrQueueErr, plrTxStale, plrRxError;
errno_t output(ifnet_t ifp, mbuf_t packet) {
    IOLockLock(lock);
    const bool active = online && radioOn && linked;
    const auto generation = joinGeneration;
    IOLockUnlock(lock);
    if (!active) {
        mbuf_freem_list(packet);
        return ENETDOWN;
    }
    // A packet can be held by ifclassq across a new association. Mark each
    // mbuf, not just the head. Never hold our lock across stack callbacks.
    for (auto m = packet; m; m = mbuf_nextpkt(m)) {
        void *stamp = nullptr;
        int status = mbuf_tag_allocate(m, plrWifiTag, 1, sizeof(generation), MBUF_DONTWAIT, &stamp);
        if (status) {
            __atomic_fetch_add(&plrQueueErr, 1, __ATOMIC_RELAXED);
            mbuf_freem_list(packet);
            return status;
        }
        memcpy(stamp, &generation, sizeof(generation));
    }
    // The stack consumes the entire list, including on error. Forward
    // EQFULL/EQSUSPENDED intact so dlil_output can advise this exact flow.
    int status = ifnet_enqueue(ifp, packet);
    if (status) __atomic_fetch_add(&plrQueueErr, 1, __ATOMIC_RELAXED);
    return status;
}

void plrTxStart(ifnet_t ifp) {
    // Serialized by the ifnet starter thread. Leave the backlog in ifclassq,
    // where per-flow scheduling and feedback still apply. A worker draining
    // the FIFO schedules another start at the low watermark.
    for (unsigned i = 0; i < 2 * kTxQueueLimit; ++i) {
        IOLockLock(lock);
        if (txCount >= kTxQueueLimit) {
            if (!plrPressure) ++plrHeld;
            plrPressure = true;
            IOLockUnlock(lock);
            return;
        }
        IOLockUnlock(lock);
        mbuf_t m = nullptr;
        if (ifnet_dequeue(ifp, &m)) return;
        size_t length = 0;
        void *stamp = nullptr;
        uint32_t generation = 0;
        const bool stamped = !mbuf_tag_find(m, plrWifiTag, 1, &length, &stamp) &&
            length == sizeof(generation) && stamp;
        if (stamped) memcpy(&generation, stamp, sizeof(generation));
        IOLockLock(lock);
        if (!stamped || !linked || !online || !radioOn || joinGeneration != generation) {
            ++plrTxStale;
            IOLockUnlock(lock);
            mbuf_freem(m);
            continue;
        }
        mbuf_setnextpkt(m, nullptr);
        if (txTail) mbuf_setnextpkt(txTail, m);
        else txHead = m;
        txTail = m;
        ++txCount;
        ++plrQueued;
        IOLockUnlock(lock);
    }
    ifnet_start(ifp); // bounded work, including a long run of stale packets
}

void plrTrafficSnapshot() {
    IOLockLock(lock);
    const auto count = txCount, held = plrHeld, resumed = plrResumed;
    const auto queued = plrQueued, stale = plrTxStale;
    IOLockUnlock(lock);
    IOLog("PLR wlanq v1 depth=%u accepted=%u hold=%u resume=%u stale=%u advisory_or_error=%u rxerr=%u\n",
          count, queued, held, resumed, stale, __atomic_load_n(&plrQueueErr, __ATOMIC_RELAXED),
          __atomic_load_n(&plrRxError, __ATOMIC_RELAXED));
}

'''


def _adapt_data(text):
    text = _once(text, 'kTxQueueLimit = 512', 'kTxQueueLimit = 64')
    text = _once(text, 'config.flags = IFNET_INIT_LEGACY | IFNET_INIT_NX_NOAUTO;',
                 'config.flags = IFNET_INIT_NX_NOAUTO;')
    text = _once(text, '    config.output = output;', '''    config.pre_enqueue = output;
    config.start = plrTxStart;
    config.output_sched_model = IFNET_SCHED_MODEL_NORMAL;''')
    text = _once(text, '    int status = ifnet_allocate_extended(&config, &interface);',
                 '''    int status = mbuf_tag_id_find("org.unixnu.plr110.wifi", &plrWifiTag);
    if (status) return status;
    status = ifnet_allocate_extended(&config, &interface);''')
    start = text.index('errno_t output(ifnet_t, mbuf_t packet)')
    text = _once(text, text[start:text.index('void detached(', start)], TXSTART)
    text = _once(text, 'void ace6t_wifi_net_stop() {',
                 '''void ace6t_wifi_net_traffic() { plrTrafficSnapshot(); }

// Only the WPSS worker calls this. The callback performs ONE MMIO write,
// never a stack callback or a wait. Serialize publishing the batch with
// link cancellation. Already published descriptors still belong to HW.
bool ace6t_wifi_net_commit_tx(uint32_t generation, unsigned count,
                             void (*ring)(void *), void *ctx) {
    IOLockLock(lock);
    const bool valid = online && radioOn && linked && generation == joinGeneration;
    if (valid) ring(ctx);
    else plrTxStale += count;
    IOLockUnlock(lock);
    return valid;
}

void ace6t_wifi_net_stop() {''')
    text = _once(text, '    ifnet_event(ifp, event);',
                 '''    ifnet_event(ifp, event);
    ifnet_start(ifp); // drain invalidated generations even if a full FIFO was discarded''')
    text = _once(text, '''        IOLockUnlock(lock);
        if (!packet) return 0;''',
                 '''        const bool resume = plrPressure && txCount <= kTxQueueLimit / 2;
        if (resume) { ++plrResumed; plrPressure = false; }
        IOLockUnlock(lock);
        if (resume) ifnet_start(interface);
        if (!packet) return 0;''')
    # Stop unbounded retries after a series of invalid mbufs. Gate the
    # handoff after copy as well; a power event may have cancelled the link.
    text = _once(text, '''unsigned ace6t_wifi_net_next_tx(uint8_t *frame, unsigned capacity) {
    for (;;) {''', '''unsigned ace6t_wifi_net_next_tx(uint8_t *frame, unsigned capacity) {
    for (unsigned i = 0; i < kTxQueueLimit; ++i) {''')
    text = _once(text, '''        if (copied) return static_cast<unsigned>(bytes);
    }''', '''        if (copied) return static_cast<unsigned>(bytes);
        __atomic_fetch_add(&plrQueueErr, 1, __ATOMIC_RELAXED);
    }
    return 0;''')
    text = _once(text, '    ifnet_input(interface, head, &stats);',
                 '''    if (ifnet_input(interface, head, &stats))
        __atomic_fetch_add(&plrRxError, stats.packets_in, __ATOMIC_RELAXED);''')
    # Retain the single-segment allocation contract of this driver. A failed
    # allocation under pressure can succeed once earlier frames enter DLIL.
    text = _once(text, 'static mbuf_t buildRxMbuf(const uint8_t *frame, unsigned bytes) {',
                 '''static unsigned plrRxRetry;
unsigned ace6t_wifi_net_rx_retry() { return plrRxRetry; }

static mbuf_t buildRxMbuf(const uint8_t *frame, unsigned bytes, bool flush = false) {''')
    text = _once(text, '''    if (mbuf_allocpacket(MBUF_DONTWAIT, bytes, &segments, &packet)) return nullptr;
    auto *header = static_cast<uint8_t *>(mbuf_data(packet));
    memcpy(header, frame, bytes);''',
                 '''    // 14 bytes of Ethernet + 2 bytes of leading space align the IP header.
    constexpr unsigned lead = 2;
    if (mbuf_allocpacket(MBUF_DONTWAIT, bytes + lead, &segments, &packet)) {
        if (!flush || !rxBatchHead) return nullptr;
        ace6t_wifi_net_input_flush();
        if (!__atomic_load_n(&linked, __ATOMIC_ACQUIRE)) return nullptr;
        ++plrRxRetry;
        segments = 1;
        if (mbuf_allocpacket(MBUF_DONTWAIT, bytes + lead, &segments, &packet)) return nullptr;
    }
    auto *header = static_cast<uint8_t *>(mbuf_data(packet)) + lead;''')
    text = _once(text, '    mbuf_pkthdr_setlen(packet, bytes - ETHER_HDR_LEN);',
                 '''    memcpy(header, frame, bytes); // only after mbuf_setdata validated the extent
    mbuf_pkthdr_setlen(packet, bytes - ETHER_HDR_LEN);''')
    text = _once(text, '''    mbuf_t packet = buildRxMbuf(frame, bytes);
    if (!packet) return;
    mbuf_setnextpkt(packet, nullptr);''',
                 '''    mbuf_t packet = buildRxMbuf(frame, bytes, true);
    if (!packet) {
        __atomic_fetch_add(&plrRxError, 1, __ATOMIC_RELAXED);
        return;
    }
    mbuf_setnextpkt(packet, nullptr);''')
    text = _once(text, '    rxBatchBytes += bytes;',
                 '''    rxBatchBytes += bytes;
    if (rxBatchPackets >= 64) ace6t_wifi_net_input_flush();''')
    return text


def _adapt_rings(text):
    # Both software owners run on the one WPSS worker. The TCL descriptor
    # ring and the WBM-returned DMA buffers have distinct lifetimes.
    text = _once(text, '    uint32_t txPending = 0;', '''    uint32_t txPending = 0;
    int plrRxStatus = 0;
    static constexpr unsigned kPlrReoRings = sizeof(kReoDestinations) / sizeof(kReoDestinations[0]);
    struct PlrRxLayout {
        // WCN7750 v1 REO destination. The MS-DU flags are distinct from the
        // first/last MPDU subframe bits and the network layer fragment bits.
        // RX_RING_SELECTION_CFG is 0x680 bytes. A normal Ethernet MTU fits
        // one buffer, including 120 bytes of compact TLVs and all L3 padding.
        static_assert(kPlrReoRings <= 32 && 120 + 3 + 14 + 1500 <= 0x680 &&
                      0x680 <= kDataBytes, "PLR compact receive layout");
        unsigned pending = 0, excluded = 0, raw = 0, frag = 0, drop = 0;
        unsigned chains = 0, pieces = 0, shortChain = 0;
        bool complete(unsigned ring, uint32_t mpdu, uint32_t msdu) {
            const unsigned bit = 1u << ring;
            const bool more = msdu & 0x4u;
            const bool tail = pending & bit;
            if (more && !tail) {
                ++chains;
                if (((msdu >> 3) & 0x3fff) <= 1514) ++shortChain;
            }
            if (more) pending |= bit;
            else pending &= ~bit;
            // No SG reassembly in this Ethernet-only path. Never deliver a
            // first fragment or the end of a previous drain as an Ethernet
            // frame. Repost each buffer through the same ownership ledger.
            const bool scatter = more || tail;
            const bool isRaw = mpdu & 0x2000u;
            const bool fragment = mpdu & (0x100u | 0x4000u);
            const bool discard = msdu & 0x20000u;
            if (!scatter && !isRaw && !fragment && !discard) return true;
            ++excluded;
            pieces += scatter;
            raw += isRaw;
            frag += fragment;
            drop += discard;
            return false;
        }
    } plrLayout;
    struct PlrReturned {
        // One owner, at most one return per DMA buffer across REO and WBM.
        // Only slots below count are initialized. Keep idle polls inexpensive.
        static_assert(kDataCount <= 256, "RX buffer index");
        uint32_t bits[(kDataCount + 31) / 32]{};
        uint8_t order[kDataCount];
        unsigned count = 0, duplicates = 0, wbmHead = 0;
        bool take(unsigned index) {
            auto &word = bits[index / 32];
            const uint32_t mask = 1u << (index % 32);
            if (word & mask) { ++duplicates; return false; }
            word |= mask;
            order[count++] = static_cast<uint8_t>(index);
            return true;
        }
    };''')
    text = _once(text, '    int serviceData() {', '''    int plrReadWbm(PlrReturned &returned) {
        returned.wbmHead = returnTail;''')
    text = _once(text, '''        if (returnTail == head) return 0;
        while (returnTail != head) {
            const auto *entry = dma.bytes() + kReturnRing + returnTail * 4;''', '''
        if (returnTail >= kReturnEntries * 8 || (returnTail & 7u)) return EPROTO;
        returned.wbmHead = head;
        for (unsigned at = returnTail; at != head; at = (at + 8) % (kReturnEntries * 8)) {
            const auto *entry = dma.bytes() + kReturnRing + at * 4;''')
    text = _once(text, '''            // The WBM completion ends device ownership of this buffer.
            postData(index);
            returnTail = (returnTail + 8) % (kReturnEntries * 8);
            __atomic_fetch_add(&refillReturned, 1, __ATOMIC_RELAXED);
        }
        bar.write(ceShadow(20), returnTail); // WBM2SW1 TP, logical 0xa370d4.
        publishRefillHead();
        return 0;
    }''', '''            returned.take(index);
        }
        return 0;
    }

    // An unfinished payload stays off the refill ring even across a new
    // association. It may only be recycled after DONE, never delivered late.
    uint32_t plrDeferred[(kDataCount + 31) / 32]{};
    bool plrHeld(unsigned index) const {
        return (plrDeferred[index / 32] & (1u << (index % 32))) != 0;
    }
    void plrPostReturns(const PlrReturned &returned, unsigned fromReo) {
        bool posted = false;
        for (unsigned i = 0; i < returned.count; ++i) {
            const unsigned index = returned.order[i];
            if (plrHeld(index)) continue;
            postData(index);
            posted = true;
        }
        for (unsigned word = 0; word < (kDataCount + 31) / 32; ++word) {
            for (uint32_t bits = plrDeferred[word]; bits; bits &= bits - 1u) {
                const unsigned bit = static_cast<unsigned>(__builtin_ctz(bits));
                const unsigned index = word * 32 + bit;
                const auto *packet = dma.bytes() + dataOffset(index);
                invalidateWlanReceive(packet, 64);
                if (!(le32(packet + 0x3c) >> 31)) continue;
                plrDeferred[word] &= ~(1u << bit);
                postData(index);
                posted = true;
            }
        }
        if (returnTail != returned.wbmHead) {
            returnTail = returned.wbmHead;
            bar.write(ceShadow(20), returnTail);
        }
        if (posted) publishRefillHead();
        if (returned.count > fromReo)
            __atomic_fetch_add(&refillReturned, returned.count - fromReo, __ATOMIC_RELAXED);
        plrDuplicate += returned.duplicates;
    }

    int plrReoHead(unsigned r, unsigned &head) {
        head = bar.read(kReoDestinations[r].head) & 0xfffff;
        const unsigned tail = reoTails[r];
        return head >= kReoEntries * 8 || tail >= kReoEntries * 8 ||
            ((head | tail) & 7u) ? EPROTO : 0;
    }

    int serviceData() {
        // A CE waiter cannot consume REO (it has no Ethernet callback).
        // Defer concurrent completions to the next combined drain.
        if (!dataEnabled) return 0;
        PlrReturned returned;
        const int rc = plrReadWbm(returned);
        if (rc || !returned.count) return rc;
        if (reoRingCount > kPlrReoRings) return EPROTO;
        for (unsigned r = 0; r < reoRingCount; ++r) {
            unsigned head;
            if (plrReoHead(r, head)) return EPROTO;
            if (head != reoTails[r]) return 0;
        }
        plrPostReturns(returned, 0);
        return 0;
    }''')
    # Keep the pinned packet verification and decryption checks verbatim.
    start = text.index('    int refillData() { return serviceData(); }')
    body = text.index('                    // RX_RING_SELECTION_CFG puts', start)
    end = text.index('                    postData(index);', body)
    stop = text.index('    void sampleReo(', end)
    packet = '\n'.join(line[8:] for line in text[body:end].splitlines())
    text = _once(text, text[start:stop], '''    template <typename Receive>
    int plrDrainRx(Receive receive, const uint8_t *protectedFrom, bool encrypted) {
        // Stage one bounded snapshot. Neither delivery, DMA ownership nor any
        // consumer cursor changes until the last descriptor passes validation.
        PlrReturned returned;
        unsigned heads[kPlrReoRings], packets[2]{};
        uint16_t info[kDataCount];
        auto layout = plrLayout;
        if (reoRingCount > kPlrReoRings) return EPROTO;
        for (unsigned r = 0; r < reoRingCount; ++r) {
            if (plrReoHead(r, heads[r])) return EPROTO;
            const auto &ring = kReoDestinations[r];
            const bool error = !ring.id;
            for (unsigned at = reoTails[r]; at != heads[r]; at = (at + 8) % (kReoEntries * 8)) {
                const auto *descriptor = dma.bytes() + ring.ring + at * 4;
                invalidateWlanReceive(descriptor, 32);
                ++packets[error];
                if (le32(descriptor + 28) & 1u) continue; // link descriptor
                const uint32_t high = le32(descriptor + 4);
                const unsigned index = high >> 12;
                const uint64_t address = le32(descriptor) | (uint64_t(high & 255) << 32);
                if (index >= kDataCount || address != dma.deviceAddress(dataOffset(index)))
                    return EPROTO;
                if (!returned.take(index)) continue;
                const uint32_t msdu = le32(descriptor + 16);
                const unsigned length = (msdu >> 3) & 0x3fff;
                const bool complete = layout.complete(r, le32(descriptor + 8), msdu);
                info[returned.count - 1] = static_cast<uint16_t>(
                    length | (complete ? 0u : 0x4000u) | (error ? 0x8000u : 0u));
            }
        }
        const unsigned fromReo = returned.count;
        const int status = plrReadWbm(returned);
        if (status) return status;
        plrLayout = layout;
        for (unsigned i = 0; i < fromReo; ++i) {
            if ((info[i] & 0x4000u) || plrHeld(returned.order[i])) continue;
            const auto *packet = dma.bytes() + dataOffset(returned.order[i]);
            const unsigned length = info[i] & 0x3fff;
            const bool error = (info[i] & 0x8000u) != 0;
''' + packet + '''
        }
        for (unsigned r = 0; r < reoRingCount; ++r) {
            if (reoTails[r] == heads[r]) continue;
            reoTails[r] = heads[r];
            bar.write(ceShadow(kReoDestinations[r].shadowTail), heads[r]);
        }
        reoPackets[0] += packets[0];
        reoPackets[1] += packets[1];
        plrPostReturns(returned, fromReo);
        return 0;
    }

    int plrReceiveError() const { return plrRxStatus; }
    const PlrRxLayout &plrReceiveLayout() const { return plrLayout; }

    template <typename Receive>
    void receiveEthernet(Receive receive, const uint8_t *protectedFrom = nullptr, bool encrypted = true) {
        plrRxStatus = plrDrainRx(receive, protectedFrom, encrypted);
        if (plrRxStatus) __atomic_store_n(&refillError, static_cast<unsigned>(plrRxStatus), __ATOMIC_RELAXED);
    }

''')
    for name, pad in (('first', 12), ('third', 16)):
        call = 'htc.sampleReo(mac, bss.bssid, ' + name + ');'
        text = _once(text, call, call + '\n' + ' ' * pad + 'if (htc.plrReceiveError()) return htc.plrReceiveError();')
    text = _once(text, '                    values[Command] = htc.reoCounts();',
                 '''                    if (htc.plrReceiveError()) return htc.plrReceiveError();
                    values[Command] = htc.reoCounts();''')
    text = _once(text, '        const auto serviceData = [&]() -> bool {',
                 '''        const auto serviceData = [&]() -> bool {
            if (result) return false;''')
    text = _once(text, '''            ace6t_wifi_net_input_flush();
            (void)htc.refillData();''',
                 '''            if (htc.plrReceiveError()) { result = htc.plrReceiveError(); return false; }
            ace6t_wifi_net_input_flush();''')
    text = _once(text, '            // IPConfiguration may renew an existing lease without DISCOVER/OFFER.',
                 '''            if (result) break;
            // IPConfiguration may renew an existing lease without DISCOVER/OFFER.''')
    text = _once(text, '''                }, &serviceData);
            }''', '''                }, &serviceData);
                if (result) break;
            }''')
    text = _once(text, '''    void sendEthernet(const uint8_t *frame, unsigned length, bool control, unsigned tid = 0, bool flushDoorbell = true) {
        const unsigned slot = txHead / 8, offset = kTxBuffer + slot * kTxSlotBytes;''',
                 '''    // The WPSS worker reserves a descriptor AND a distinct free buffer
    // before dequeue. Neither a TCL tail advance nor a timeout releases DMA.
    unsigned plrCompleted = 0, plrInvalid = 0, plrDuplicate = 0;
    unsigned plrDataSlot(unsigned tail) const {
        static_assert(kTxEntries == 32, "PLR110 pending bitmap");
        if (txHead >= kTxEntries * 8 || (txHead & 7u) ||
            tail >= kTxEntries * 8 || (tail & 7u) ||
            (txHead + 8) % (kTxEntries * 8) == tail) return kTxEntries;
        const uint32_t available = ~txPending;
        // WBM also uses head == tail for empty. Leave a return slot free.
        if (!available || !(available & (available - 1u))) return kTxEntries;
        const unsigned preferred = txHead / 8;
        if (available & (1u << preferred)) return preferred;
        return static_cast<unsigned>(__builtin_ctz(available));
    }
    unsigned plrPending() const {
        unsigned n = 0;
        for (uint32_t bits = txPending; bits; bits &= bits - 1u) ++n;
        return n;
    }
    void sendEthernet(const uint8_t *frame, unsigned length, bool control, unsigned tid = 0,
                      bool flushDoorbell = true, unsigned selected = kTxEntries) {
        // The descriptor position and DMA cookie are independent on wrap.
        const unsigned slot = flushDoorbell && selected == kTxEntries ?
            plrDataSlot(readTclTail()) : selected;
        if (slot >= kTxEntries) return;
        const unsigned offset = kTxBuffer + slot * kTxSlotBytes;''')
    text = _once(text, '''            if (cookie && cookie <= kTxEntries && address == dma.deviceAddress(kTxBuffer + (cookie - 1) * kTxSlotBytes)) {
                txPending &= ~(1u << (cookie - 1));''',
                 '''            if (cookie && cookie <= kTxEntries && (txPending & (1u << (cookie - 1))) &&
                address == dma.deviceAddress(kTxBuffer + (cookie - 1) * kTxSlotBytes)) {
                ++plrCompleted;
                txPending &= ~(1u << (cookie - 1));''')
    text = _once(text, '''            }
            txReturnTail = (txReturnTail + 8) % (kTxEntries * 8);''',
                 '''            } else ++plrInvalid;
            txReturnTail = (txReturnTail + 8) % (kTxEntries * 8);''')
    text = _once(text, '        PlrPath path;', '''        // One radio worker. Keep the bounded flow tables off the kernel stack.
        static PlrPath path;
        path = {};
        unsigned moved = 0;''')
    text = _once(text, '            for (unsigned i = 0; i < kTxEntries && htc.dataTxAvailableWithTail(tclTail); ++i) {',
                 '''            uint64_t ns;
            absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
            const auto nowMs = static_cast<uint32_t>(ns / 1000000u);
            unsigned relocated = 0;
            for (unsigned i = 0; i < kTxEntries; ++i) {
                const auto slot = htc.plrDataSlot(tclTail);
                if (slot >= kTxEntries) break;''')
    text = _once(text, '                htc.sendEthernet(nativePacket, bytes, false, 0, false);',
                 '''                if (slot != (batch.head / 8 + sent) % kTxEntries) ++relocated;
                htc.sendEthernet(nativePacket, bytes, false, 0, false, slot);''')
    text = _once(text, '                __atomic_fetch_add(&nativeTx, sent, __ATOMIC_RELAXED);',
                 '''                moved += relocated;
                __atomic_fetch_add(&nativeTx, sent, __ATOMIC_RELAXED);''')
    text = _once(text, 'path.count(nativePacket, bytes, trace, true);', 'path.count(nativePacket, bytes, trace, true, nowMs);')
    text = _once(text, 'path.count(ether, bytes, trace, false);', 'path.count(ether, bytes, trace, false, nowMs);')
    text = _once(text, '                ace6t_wifi_net_traffic();',
                 r'''                IOLog("PLR wlanflow v1 gen=%u n=%u dns_ok=%u dns_trunc=%u dns_error=%u syn=%u synack=%u bidir=%u port443=%u evict=%u\n",
                    activeGeneration, sample, path.dnsOk, path.dnsTrunc, path.dnsError,
                    path.syn, path.synack, path.bidir, path.port443, path.evicted);
                IOLog("PLR wlanring v1 gen=%u n=%u pending=%u moved=%u completed=%u invalid=%u duplicate=%u rxretry=%u\n",
                    activeGeneration, sample, htc.plrPending(), moved, htc.plrCompleted, htc.plrInvalid,
                    htc.plrDuplicate, ace6t_wifi_net_rx_retry());
                const auto &rx = htc.plrReceiveLayout();
                IOLog("PLR wlanlayout v1 gen=%u n=%u excluded=%u raw=%u frag=%u drop=%u chains=%u pieces=%u short=%u pending=%x\n",
                    activeGeneration, sample, rx.excluded, rx.raw, rx.frag, rx.drop,
                    rx.chains, rx.pieces, rx.shortChain, rx.pending);
                ace6t_wifi_net_traffic();''')
    return text


# Only metadata is counted here. This is independent of the local raw log
# collector and emits no packet payload. Parsed addresses are kept in RAM
# for matching replies within one association.
PATH_STATS = r'''struct PlrPath {
    struct Direction { unsigned arp, ip4, ip6, offnet, dns, tcp, quic; } tx{}, rx{};
    unsigned arpAsk = 0, arpReply = 0, dnsReply = 0;
    unsigned dnsOk = 0, dnsTrunc = 0, dnsError = 0;
    unsigned syn = 0, synack = 0, bidir = 0, port443 = 0, evicted = 0;
    uint32_t target = 0, xid = 0, address = 0, arpMs = 0;
    struct Question {
        uint32_t local, peer, ms;
        uint16_t localPort, id;
        bool used;
    } questions[16]{};
    struct Stream {
        uint32_t peer, ms, localNext, peerNext, payload;
        uint16_t localPort, peerPort;
        bool used, acked;
    } streams[16]{};

    // Outstanding observations only, never a resolver or a TCP endpoint.
    // Bound memory and search time. A new link resets the whole object.
    template<class T, unsigned N>
    T *allocate(T (&items)[N], uint32_t now) {
        T *oldest = items;
        for (auto &item : items) {
            if (!item.used) return &item;
            if (now - item.ms > now - oldest->ms) oldest = &item;
        }
        ++evicted;
        return oldest;
    }
    static uint32_t network32(const uint8_t *p) {
        return (uint32_t(be16(p)) << 16) | be16(p + 2);
    }
    void observeTcp(const uint8_t *t, unsigned bytes, uint32_t peer, bool send, uint32_t now) {
        const unsigned header = (t[12] >> 4) * 4;
        if (header < 20 || header > bytes) return;
        const auto localPort = be16(t + (send ? 0 : 2)), peerPort = be16(t + (send ? 2 : 0));
        if (!localPort || !peerPort) return;
        Stream *s = nullptr;
        for (auto &flow : streams) {
            if (flow.used && now - flow.ms > 30000) flow.used = false;
            if (flow.used && flow.peer == peer && flow.localPort == localPort && flow.peerPort == peerPort)
                s = &flow;
        }
        const auto seq = network32(t + 4), ack = network32(t + 8);
        const unsigned flags = t[13];
        if (send && (flags & 0x17) == 2) {
            if (s && !s->acked && s->localNext == seq + 1u) return; // retransmitted SYN
            if (!s) s = allocate(streams, now);
            *s = {peer, now, seq + 1u, 0, 0, localPort, peerPort, true, false};
            ++syn;
            return;
        }
        if (!s) return;
        if (flags & 4) { s->used = false; return; }
        if (!send && (flags & 0x17) == 0x12 && ack == s->localNext && !s->acked) {
            ++synack;
            s->acked = true;
            s->peerNext = seq + 1u;
            return;
        }
        if (s->acked && (flags & 0x16) == 0x10 && bytes > header) {
            if (send && ack == s->peerNext) {
                const uint32_t offset = seq - s->localNext, length = bytes - header;
                if (offset <= s->payload && offset + length > s->payload &&
                    offset + length < 0x80000000u) s->payload = offset + length;
            }
            // Conservative sample of client-first exchanges. Match the first
            // inbound data sequence and an ACK covering client data.
            if (!send && seq == s->peerNext && ack != s->localNext &&
                ack - s->localNext <= s->payload) {
                ++bidir;
                if (peerPort == 443) ++port443;
                s->used = false;
            }
        }
        if (flags & 1) s->used = false;
    }
    void count(const uint8_t *packet, unsigned n, const DhcpTrace &lease, bool send, uint32_t now = 0) {
        if (n < 14) return;
        if (xid != lease.xid || address != lease.offered) {
            xid = lease.xid; address = lease.offered; target = 0;
            for (auto &q : questions) q.used = false;
            for (auto &s : streams) s.used = false;
        }
        if (target && (target != lease.router || now - arpMs > 10000)) target = 0;
        auto &d = send ? tx : rx;
        const unsigned eth = be16(packet + 12);
        const auto *ip = packet + 14;
        if (eth == 0x806 && n >= 42 && be16(ip) == 1 && be16(ip + 2) == 0x800 &&
            ip[4] == 6 && ip[5] == 4) {
            ++d.arp;
            if (lease.router && lease.offered && lease.seen == 15) {
                if (send && be16(ip + 6) == 1 && le32(ip + 14) == lease.offered &&
                    le32(ip + 24) == lease.router) {
                    target = lease.router;
                    arpMs = now;
                    ++arpAsk;
                }
                if (!send && be16(ip + 6) == 2 && target == lease.router &&
                    le32(ip + 14) == target && le32(ip + 24) == lease.offered &&
                    !memcmp(ip + 8, packet + 6, 6) && !memcmp(ip + 18, packet, 6)) {
                    ++arpReply;
                    target = 0;
                }
            }
            return;
        }
        if (eth == 0x86dd && n >= 54) { ++d.ip6; return; }
        if (eth != 0x800 || n < 34 || (ip[0] >> 4) != 4) return;
        const unsigned ihl = (ip[0] & 15) * 4, len = be16(ip + 2);
        if (ihl < 20 || len < ihl || len > n - 14) return;
        ++d.ip4;
        const auto from = le32(ip + 12), to = le32(ip + 16);
        const auto remote = send ? to : from;
        const bool routed = lease.seen == 15 && lease.mask && lease.offered &&
            (send ? from : to) == lease.offered && ((lease.offered ^ remote) & lease.mask) &&
            (remote & 255) < 224 && (remote & 255);
        if (routed) ++d.offnet;
        if (be16(ip + 6) & 0x3fff) return;
        if (ip[9] == 6 && len >= ihl + 20) {
            ++d.tcp;
            if (routed) observeTcp(ip + ihl, len - ihl, remote, send, now);
            return;
        }
        if (ip[9] != 17 || len < ihl + 8) return;
        const auto *udp = ip + ihl;
        const unsigned bytes = be16(udp + 4);
        if (bytes < 8 || bytes > len - ihl) return;
        if (be16(udp + (send ? 2 : 0)) == 443) ++d.quic; // UDP/443 only
        if (bytes < 20 || be16(udp + (send ? 2 : 0)) != 53) return;
        ++d.dns;
        if (bool(udp[10] & 128) == send || (udp[10] & 0x78)) return;
        const auto local = send ? from : to;
        const auto localPort = be16(udp + (send ? 0 : 2)), id = be16(udp + 8);
        if (!localPort || !local || !remote) return;
        Question *match = nullptr;
        for (auto &q : questions) {
            if (q.used && now - q.ms > 15000) q.used = false;
            if (q.used && q.peer == remote && q.local == local && q.localPort == localPort && q.id == id)
                match = &q;
        }
        if (send) {
            if (!match) match = allocate(questions, now);
            *match = {local, remote, now, localPort, id, true};
        } else if (match) {
            ++dnsReply;
            match->used = false;
            // Header categories only. The system resolver validates the answer.
            if (udp[10] & 2) ++dnsTrunc;
            else if (udp[11] & 15) ++dnsError;
            else if (bytes > 20 && be16(udp + 12) && be16(udp + 14)) ++dnsOk;
        }
    }
};

'''

CONNECTED_SCAN = r'''        unsigned total = 0, bursts = 0;
        int status = 0;
        uint32_t remaining = request.channels & ((1u << count) - 1u);
        const auto began = mach_absolute_time();
        if (!remaining) status = ENOTSUP;
        while (remaining) {
            if (pumpData && ace6t_wifi_net_cancelled(activeGeneration)) { status = ECANCELED; break; }
            auto group = request;
            group.channels = plrTakeChannels(remaining, pumpData != nullptr);
            if (++scanId == 0xb000) scanId = 0xa001;
            ++bursts;
            status = scanOnce(group, total, !pumpData, pumpData, context);
            if (status || !remaining) break;
            // A completed passive burst releases the radio. Give the data
            // path a service window before asking for the next channels.
            uint64_t home;
            clock_interval_to_deadline(90, kMillisecondScale, &home);
            while (mach_absolute_time() < home && !ace6t_wifi_net_cancelled(activeGeneration)) {
                poll();
                pumpData(context);
                IOSleep(1);
            }
        }
        uint64_t elapsed;
        absolutetime_to_nanoseconds(mach_absolute_time() - began, &elapsed);
        IOLog("PLR wlansurvey v1 linked=%u mask=%x directed=%u bursts=%u elapsed_ms=%u status=%d\n",
              unsigned(pumpData != nullptr), request.channels, unsigned(request.ssidBytes != 0),
              bursts, unsigned(elapsed / 1000000), status);
'''


def _adapt_traffic(text):
    text = _once(text, '    uint32_t xid = 0, offered = 0, server = 0, seen = 0;',
                 '''    uint32_t xid = 0, offered = 0, server = 0, seen = 0;
    uint32_t router = 0, mask = 0, dns = 0;''')
    text = _once(text, '        uint32_t type = 0, serverId = 0, requested = 0;',
                 '''        uint32_t type = 0, serverId = 0, requested = 0;
        uint32_t gw = 0, subnet = 0, nameserver = 0;''')
    text = _once(text, '            if (option == 53 && count == 1) type = bootp[at];',
                 '''            if (option == 1 && count == 4) subnet = le32(bootp + at);
            if (option == 3 && count && !(count & 3u)) gw = le32(bootp + at);
            if (option == 6 && count && !(count & 3u)) nameserver = le32(bootp + at);
            if (option == 53 && count == 1) type = bootp[at];''')
    text = _once(text, '                offered = server = 0;',
                 '                offered = server = router = mask = dns = 0;')
    text = _once(text, '                seen |= 8;', '''                seen |= 8;
                router = gw; mask = subnet; dns = nameserver;''')
    text = _once(text, 'using ScanDataPoll = void (*)(const void *);', PATH_STATS + r'''uint32_t plrTakeChannels(uint32_t &remaining, bool connected) {
    uint32_t mask = remaining;
    if (connected) {
        mask = 0;
        for (unsigned i = 0; i < 2 && remaining; ++i) {
            mask |= remaining & (0u - remaining);
            remaining &= remaining - 1;
        }
    } else remaining = 0;
    return mask;
}

using ScanDataPoll = void (*)(const void *);''')
    text = _once(text, '''        uint64_t nextAddressSample = 0, scanReadyAt;
        clock_interval_to_deadline(15000, kMillisecondScale, &scanReadyAt);''',
                 '''        uint64_t nextAddressSample = 0, nextPath = 0;
        unsigned sample = 0;
        PlrPath path;''')
    text = _once(text, '    bool dataTxAvailableWithTail(unsigned tclTail) const {',
                 '''    bool dataTxAvailableWithTail(unsigned tclTail) const {
        if (txHead >= kTxEntries * 8 || (txHead & 7u) ||
            tclTail >= kTxEntries * 8 || (tclTail & 7u)) return false;''')
    text = _once(text, '    void flushTxDoorbell() { bar.write(ceShadow(12), txHead); }',
                 '''    void flushTxDoorbell() { bar.write(ceShadow(12), txHead); }
    struct PlrBatch { unsigned head, pending; };
    PlrBatch plrBegin() const { return {txHead, txPending}; }
    bool plrCommit(PlrBatch before, uint32_t generation, unsigned sent) {
        if (ace6t_wifi_net_commit_tx(generation, sent, [](void *ctx) {
                static_cast<HtcProbe *>(ctx)->flushTxDoorbell();
            }, this)) return true;
        // Only staged descriptors have changed. Never restore a published
        // batch, reuse a previously pending slot or requeue a stale packet.
        txHead = before.head;
        txPending = before.pending;
        return false;
    }''')
    text = _once(text, '            const unsigned tclTail = htc.readTclTail();',
                 '''            if (ace6t_wifi_net_cancelled(activeGeneration)) return false;
            const auto batch = htc.plrBegin();
            const unsigned tclTail = htc.readTclTail();''')
    text = _once(text, '                __atomic_fetch_add(&nativeTx, 1, __ATOMIC_RELAXED);', '')
    text = _once(text, '            if (sent) htc.flushTxDoorbell();',
                 '''            if (sent) {
                if (!htc.plrCommit(batch, activeGeneration, sent)) return false;
                __atomic_fetch_add(&nativeTx, sent, __ATOMIC_RELAXED);
            }''')
    text = _once(text, '            // IPConfiguration may renew an existing lease without DISCOVER/OFFER.',
                 '''            if (ace6t_wifi_net_cancelled(activeGeneration)) { result = ECANCELED; break; }
            // IPConfiguration may renew an existing lease without DISCOVER/OFFER.''')
    text = _once(text, '                trace.observe(nativePacket, bytes, mac, true);',
                 '''                trace.observe(nativePacket, bytes, mac, true);
                path.count(nativePacket, bytes, trace, true);''')
    text = _once(text, '                trace.observe(ether, bytes, mac, false);',
                 '''                trace.observe(ether, bytes, mac, false);
                path.count(ether, bytes, trace, false);''')
    text = _once(text, '                if (!bytes) break;\n                htc.sendEthernet(nativePacket,',
                 '''                if (!bytes || ace6t_wifi_net_cancelled(activeGeneration)) break;
                htc.sendEthernet(nativePacket,''')
    text = _once(text, '                if (be16(ether + 12) == 0x888e) return false;',
                 '''                if (ace6t_wifi_net_cancelled(activeGeneration) || be16(ether + 12) == 0x888e)
                    return false;''')
    text = _once(text, '''            // Keep radio uninterrupted on-channel for 15s after connect so DHCP + Captive Portal + page load fly!
            if (mach_absolute_time() >= scanReadyAt) {''', r'''            if (mach_absolute_time() >= nextPath) {
                clock_interval_to_deadline(sample < 10 ? 2000 : 30000, kMillisecondScale, &nextPath);
                ++sample;
                IOLog("PLR wlanpath v1 gen=%u n=%u dora=%u addr=%u router=%u mask=%u dns=%u arp=%u/%u matched=%u/%u dns53=%u/%u replies=%u\n",
                    activeGeneration, sample, trace.seen, unsigned(observedAddress != 0),
                    unsigned(trace.router != 0), unsigned(trace.mask != 0), unsigned(trace.dns != 0),
                    path.tx.arp, path.rx.arp, path.arpAsk, path.arpReply, path.tx.dns, path.rx.dns, path.dnsReply);
                IOLog("PLR wlanip v1 gen=%u n=%u ip4=%u/%u ip6=%u/%u offnet=%u/%u tcp=%u/%u udp443=%u/%u reject=%u/%u mask=%x\n",
                    activeGeneration, sample, path.tx.ip4, path.rx.ip4, path.tx.ip6, path.rx.ip6,
                    path.tx.offnet, path.rx.offnet, path.tx.tcp, path.rx.tcp, path.tx.quic, path.rx.quic,
                    __atomic_load_n(&nativeRxRejected, __ATOMIC_RELAXED), __atomic_load_n(&nativeRxSeen, __ATOMIC_RELAXED),
                    __atomic_load_n(&nativeRxRejectMask, __ATOMIC_RELAXED));
                ace6t_wifi_net_traffic();
            }
            { // The worker answers queued requests from cache while DHCP settles.''')
    # scanOnce's output count was formerly unconditionally overwritten.
    # Start subsequent bursts with existing rows; never carry results from
    # another caller (association retries also use scanOnce).
    text = _once(text, 'visited = 0, unique = 0, mgmtEvents = 0;',
                 'visited = 0, unique = pumpData ? total : 0, mgmtEvents = 0;')
    text = _once(text, '        uint32_t named = 0;', '''        uint32_t named = 0;
        for (unsigned i = 0; i < unique; ++i) named += scanResults[i].ssidBytes != 0;''')
    text = _once(text, '''        if (++scanId == 0xb000) scanId = 0xa001;
        unsigned total = 0;
        const int status = scanOnce(request, total, !pumpData, pumpData, context);''', CONNECTED_SCAN)
    return text


def _adapt_link(text):
    # The linked worker keeps CE2 (WMI) alive, but HTT also owns an independent
    # destination ring on CE1. Match the negotiated endpoint before parsing.
    # Use the same parser during stats waits, association and regular service.
    text = _once(text, '    uint32_t stationSearch = 0x00f0000f;', '''    static constexpr uint32_t plrUnmappedSearch = 0x00f0000f;
    uint32_t stationSearch = plrUnmappedSearch;''')
    text = _once(text, '        int status = submit(peerCreate, tlv);', '''        int status = htc.plrBeginPeer(poll);
        if (status) return status;
        status = submit(peerCreate, tlv);''')
    a = text.index('    template <typename Poll>\n    int readPeerMap(')
    b = text.index('            if (frame.bytes < 4) continue;', a)
    c = text.index('        }\n        return 0;\n    }', b)
    body = text[b:c]
    if body.count('continue;') != 3 or 'stationSearch =' not in body:
        raise ValueError('unexpected HTT peer indications')
    body = '\n'.join(line[4:] for line in body.replace('continue;', 'return;').splitlines())
    text = text[:a] + '''    void plrHttMessage(const Frame &frame, const uint8_t *bssid) {
        if (!dataEndpoint || frame.endpoint != dataEndpoint) return;
''' + body + '''
    }

    // One HtcProbe spans peer deletion, roaming and retry at lower rates.
    // Go back to the pinned initial search word, not the old AP's AST.
    // Discard already queued indications before peer creation, preserving
    // receive() credit and CE ownership rules, without waiting for a map.
    template <typename Poll>
    int plrBeginPeer(Poll poll) {
        stationSearch = plrUnmappedSearch;
        __atomic_store_n(&testPeerMap, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&testAst, 0, __ATOMIC_RELAXED);
        if (dataEndpoint) {
            Frame old;
            for (unsigned i = 0; i < kRxEntries; ++i) {
                const unsigned dropped = httRx.dropped;
                const int rc = receive(old, poll, 0, true);
                if (rc && rc != ETIMEDOUT) return rc;
                if (rc == ETIMEDOUT && httRx.dropped == dropped) break;
            }
        }
        return 0;
    }

    template <typename Poll>
    int readPeerMap(const uint8_t *bssid, Poll poll, unsigned timeout = 5,
                    unsigned budget = kRxEntries) {
        Frame frame;
        for (unsigned i = 0; i < budget && i < kRxEntries; ++i) {
            const int status = receive(frame, poll, timeout, true);
            if (status) return status == ETIMEDOUT ? 0 : status;
            plrHttMessage(frame, bssid);
''' + text[c:]
    stats = '            if (f.endpoint != dataEndpoint || f.bytes < 16 || f.payload[0] != 0x1c ||'
    text = _once(text, stats, '            plrHttMessage(f, testBssid);\n' + stats)
    # No extra blocking waits on the linked poll. Drain at most four CE1
    # records per turn and service CE1 even during off-channel scan waits.
    text = _once(text, '        unsigned idleSpins = 0;', '''        unsigned idleSpins = 0;
        const auto serviceHtt = [&] {
            if (!result && !ace6t_wifi_net_cancelled(activeGeneration))
                result = htc.readPeerMap(bss.bssid, poll, 0, 4);
        };
        const auto serviceScanData = [&] {
            serviceHtt();
            (void)serviceData();
        };''')
    text = _once(text, '''            if (result) break;
            // IPConfiguration may renew''', '''            serviceHtt();
            if (result) break;
            // IPConfiguration may renew''')
    text = _once(text, '''                scan([](const void *context) {
                    (void)(*static_cast<decltype(&serviceData)>(context))();
                }, &serviceData);''', '''                scan([](const void *context) {
                    (*static_cast<decltype(&serviceScanData)>(context))();
                }, &serviceScanData);''')
    # Clear the compact MSDU_END completion marker during CPU ownership.
    # A stale bit from a previous refill cannot authorize the next frame.
    text = _once(text, '        invalidateWlanReceive(buffer, kDataBytes);', '''        putLittle(buffer + 0x3c, 0, 4);
        cleanWlanDma(buffer, 64);
        invalidateWlanReceive(buffer, kDataBytes);''')
    needle = '                invalidateWlanReceive(packet, 124 + length);'
    text = _once(text, needle, needle + '''
                // A REO indication may beat the final MSDU_END store. Retry
                // complete invalidation before reading padding or any payload.
                for (unsigned retry = 0; retry < 3 && !(le32(packet + 0x3c) >> 31); ++retry)
                    invalidateWlanReceive(packet, 124 + length);
                if (protectedFrom && !error && !(le32(packet + 0x3c) >> 31)) {
                    const unsigned index = returned.order[i];
                    plrDeferred[index / 32] |= 1u << (index % 32);
                    __atomic_fetch_add(&nativeRxSeen, 1, __ATOMIC_RELAXED);
                    __atomic_fetch_add(&nativeRxRejected, 1, __ATOMIC_RELAXED);
                    __atomic_fetch_or(&nativeRxRejectMask, 2u, __ATOMIC_RELAXED);
                    continue;
                }''')
    return text
