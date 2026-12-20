// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only 22G100 comparison for the three built-in secure capture extensions.
// Runs in the existing mobile touch helper, never in SpringBoard or lsd.
// There is no launch, registration, database rebuild, or permission change.
#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>
#import <os/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/fsgetpath.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include "PlrLcsMetric.h"

@interface NSObject (PlrLcsLookup)
+ (id)bundleRecordWithBundleIdentifier:(NSString *)identifier allowPlaceholder:(BOOL)allow error:(NSError **)error;
- (instancetype)initWithBundleIdentifier:(NSString *)identifier error:(NSError **)error;
- (id)containingBundleRecord;
- (NSString *)bundleIdentifier;
- (NSURL *)URL;
- (id)applicationExtensionRecords;
@end

struct plr_lcs_target {
    const char *hostID, *extID, *hostDir, *extDir, *files[4];
};

#define LCS_HOST(app) "/Applications/" app ".app"
#define LCS_EXT(app,ext) LCS_HOST(app) "/Extensions/" ext ".appex"
#define LCS_ITEM(app,ext,hostID,extID) {hostID,extID,LCS_HOST(app),LCS_EXT(app,ext), \
    {LCS_HOST(app) "/Info.plist",LCS_HOST(app) "/" app,LCS_EXT(app,ext) "/Info.plist",LCS_EXT(app,ext) "/" ext}}
static const struct plr_lcs_target plr_lcs_targets[] = {
    LCS_ITEM("BarcodeScanner","BarcodeScannerCaptureExtension","com.apple.BarcodeScanner",
             "com.apple.BarcodeScanner.BSCaptureExtension"),
    LCS_ITEM("Camera","LockScreenCamera","com.apple.camera","com.apple.camera.lockscreen"),
    LCS_ITEM("Magnifier","MagnifierExtension","com.apple.Magnifier","com.apple.Magnifier.MagnifierExtension"),
};
#undef LCS_ITEM
#undef LCS_EXT
#undef LCS_HOST

struct plr_lcs_seen {
    id ext, parent, host, members;
    bool hostAPI;
};

struct plr_lcs_row {
    struct plr_lcs_seen *seen;
    unsigned files, path, ext, parent, host, member, err;
};

enum {
    LCS_NO_API = 1, LCS_EXT_ERROR = 2, LCS_HOST_ERROR = 4, LCS_NO_SELECTOR = 8,
    LCS_OBSERVER_EXCEPTION = 16, LCS_STAT_ERROR = 32, LCS_VGET_ERROR = 64, LCS_LATE = 128
};

// One two-bit pair per directory. A path returned by fsgetpath is never
// printed or handed back to the filesystem. Only fixed known names are read.
static unsigned plr_lcs_roundtrip(const char *dir, struct stat *before, unsigned *err)
{
    struct statfs fs;
    struct stat after;
    char path[1024] = {0};
    if (statfs(dir, &fs) || fsgetpath(path, sizeof path, &fs.f_fsid, before->st_ino) <= 0) {
        *err |= LCS_VGET_ERROR;
        return 0;
    }
    if (strncmp(path, dir, sizeof path)) return 1;
    if (lstat(dir, &after) || after.st_dev != before->st_dev || after.st_ino != before->st_ino)
        return 2;
    return 3;
}

static void plr_lcs_files(const struct plr_lcs_target *t, struct plr_lcs_row *row)
{
    struct stat st, app, ext;
    for (unsigned i = 0; i < 4; ++i) {
        if (lstat(t->files[i], &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0)
            row->files |= 1u << i;
    }
    if (row->files != 15) row->err |= LCS_STAT_ERROR;
    if (lstat(t->hostDir, &app) || !S_ISDIR(app.st_mode) ||
        lstat(t->extDir, &ext) || !S_ISDIR(ext.st_mode)) {
        row->err |= LCS_STAT_ERROR;
        return;
    }
    row->path = plr_lcs_roundtrip(t->hostDir, &app, &row->err);
    row->path |= plr_lcs_roundtrip(t->extDir, &ext, &row->err) << 2;
    if (app.st_dev == ext.st_dev) row->path |= 16;
    if (lstat("/Applications", &st)) row->err |= LCS_STAT_ERROR;
    else if (st.st_dev == app.st_dev) row->path |= 32;
}

// 0 unavailable, 1 nil, 2 wrong/missing identifier, 3 ID only, 4 ID and
// literal URL match, 5 ID matches but the reported file URL differs.
static unsigned plr_lcs_match(id record, NSString *expected, const char *dir, unsigned *err)
{
    if (!record) return 1;
    if (![record respondsToSelector:@selector(bundleIdentifier)]) {
        *err |= LCS_NO_SELECTOR;
        return 0;
    }
    if (![[record bundleIdentifier] isEqualToString:expected]) return 2;
    if (![record respondsToSelector:@selector(URL)]) return 3;
    NSURL *url = [record URL];
    if (![url isFileURL]) return 3;
    return [[url path] isEqualToString:[NSString stringWithUTF8String:dir]] ? 4 : 5;
}

static unsigned plr_lcs_member(id host, NSString *extID, unsigned *err, struct plr_lcs_seen *seen)
{
    if (![host respondsToSelector:@selector(applicationExtensionRecords)]) {
        *err |= LCS_NO_SELECTOR;
        return 0;
    }
    id items = [host applicationExtensionRecords];
    if (seen) seen->members = items;
    if (!items) return 1;
    if (!([items isKindOfClass:[NSArray class]] || [items isKindOfClass:[NSSet class]] ||
          [items isKindOfClass:[NSOrderedSet class]]) || [items count] > 64) return 4;
    for (id child in items) {
        if (![child respondsToSelector:@selector(bundleIdentifier)]) return 4;
        if ([[child bundleIdentifier] isEqualToString:extID]) return 3;
    }
    return [items count] == 0 ? 1 : 2;
}

// Compare the lookup paths independently. Resolve the extension's parent
// before asking for the host directly to avoid pre-warming the host query.
static void plr_lcs_lookup(const struct plr_lcs_target *t, Class extClass, Class hostClass,
                           struct plr_lcs_row *row)
{
    NSString *extID = [NSString stringWithUTF8String:t->extID];
    NSString *hostID = [NSString stringWithUTF8String:t->hostID];
    if ([extClass instancesRespondToSelector:@selector(initWithBundleIdentifier:error:)]) {
        NSError *error = nil;
        id ext = [[extClass alloc] initWithBundleIdentifier:extID error:&error];
        if (row->seen) row->seen->ext = ext;
        if (error) row->err |= LCS_EXT_ERROR;
        row->ext = plr_lcs_match(ext, extID, t->extDir, &row->err);
        if (row->ext >= 3) {
            if ([ext respondsToSelector:@selector(containingBundleRecord)]) {
                id parent = [ext containingBundleRecord];
                if (row->seen) row->seen->parent = parent;
                row->parent = plr_lcs_match(parent, hostID, t->hostDir, &row->err);
            } else row->err |= LCS_NO_SELECTOR;
        }
    } else row->err |= LCS_NO_API;
    if ([hostClass respondsToSelector:@selector(bundleRecordWithBundleIdentifier:allowPlaceholder:error:)]) {
        NSError *error = nil;
        id host = [hostClass bundleRecordWithBundleIdentifier:hostID allowPlaceholder:NO error:&error];
        if (row->seen) {
            row->seen->hostAPI = true;
            row->seen->host = host;
        }
        if (error) row->err |= LCS_HOST_ERROR;
        row->host = plr_lcs_match(host, hostID, t->hostDir, &row->err);
        if (row->host >= 3) row->member = plr_lcs_member(host, extID, &row->err, row->seen);
    } else row->err |= LCS_NO_API;
}

static void plr_lcs_output(char *line, int n)
{
    int fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0) {
        line[n] = '\n';
        ssize_t sent = write(fd, line, (size_t)n + 1);
        close(fd);
        if (sent >= 0) return; // never duplicate a partial record
        line[n] = '\0';
    }
    os_log(OS_LOG_DEFAULT, "%{public}s", line);
}

static void plr_lcs_emit(unsigned sample, unsigned item, struct plr_lcs_row row)
{
    char line[128];
    int n = snprintf(line, sizeof line, PLR_LCS_METRIC, sample, item, row.files, row.path,
                     row.ext, row.parent, row.host, row.member, row.err);
    if (n <= 0 || (size_t)n >= sizeof line || !plr_lcs_metric(line)) return;
    plr_lcs_output(line, n);
}

// v2 only inspects records in this mobile helper. No registering, launching,
// database repair or transport of IDs. Keep every v1 lookup and emission first.
@interface NSObject (PlrLcsCompare)
- (instancetype)initWithURL:(NSURL *)url error:(NSError **)error;
- (instancetype)initWithURL:(NSURL *)url allowPlaceholder:(BOOL)allow error:(NSError **)error;
- (instancetype)initWithUUID:(NSUUID *)uuid error:(NSError **)error;
- (NSUUID *)uniqueIdentifier;
- (BOOL)isRedacted;
- (BOOL)isPlaceholder;
@end

enum plr_lcs_step {
    LS_BY_ID, LS_BY_URL, LS_MEMBER_ID, LS_MEMBER_URL, LS_BY_UUID, LS_STEP_COUNT
};
enum plr_lcs_state {
    LS_API_MISSING, LS_NO_EXT, LS_NO_EXT_ID, LS_WRONG_EXT_ID, LS_EXT_REDACTED,
    LS_NO_PARENT, LS_NO_PARENT_ID, LS_WRONG_PARENT_ID, LS_PARENT_REDACTED,
    LS_PARENT_PLACEHOLDER, LS_PARENT_MATCH, LS_NO_MEMBER, LS_BAD_MEMBERS,
    LS_NO_HOST, LS_WRONG_HOST_ID, LS_HOST_REDACTED, LS_HOST_PLACEHOLDER,
    LS_OBSERVER_EXCEPTION, LS_OVERRUN, LS_NO_UUID, LS_NO_HOST_ID, LS_NO_MEMBERS,
    LS_CHILD_SELECTED // private intermediate only, not a successful chain
};
struct plr_lcs_detail {
    unsigned state[LS_STEP_COUNT], from, have, same, reuse, errors;
};

static unsigned plr_lcs_find_child(id host, id members, bool cached, NSString *hostID,
                                   NSString *extID, id *found)
{
    if (!host) return LS_NO_HOST;
    if (![host respondsToSelector:@selector(isRedacted)] ||
        ![host respondsToSelector:@selector(bundleIdentifier)]) return LS_API_MISSING;
    if ([host isRedacted]) return LS_HOST_REDACTED;
    NSString *hostName = [host bundleIdentifier];
    if (!hostName) return LS_NO_HOST_ID;
    if (![hostName isEqualToString:hostID]) return LS_WRONG_HOST_ID;
    if (![host respondsToSelector:@selector(isPlaceholder)]) return LS_API_MISSING;
    if ([host isPlaceholder]) return LS_HOST_PLACEHOLDER;
    if (![host respondsToSelector:@selector(applicationExtensionRecords)]) return LS_API_MISSING;
    if (!cached) members = [host applicationExtensionRecords];
    if (!members) return LS_NO_MEMBERS;
    if (!([members isKindOfClass:[NSArray class]] || [members isKindOfClass:[NSSet class]] ||
          [members isKindOfClass:[NSOrderedSet class]]) || [members count] > 64) return LS_BAD_MEMBERS;
    id child = nil;
    for (id candidate in members) {
        if (![candidate respondsToSelector:@selector(bundleIdentifier)]) return LS_BAD_MEMBERS;
        if (![[candidate bundleIdentifier] isEqualToString:extID]) continue;
        if (child) return LS_BAD_MEMBERS;
        child = candidate;
    }
    *found = child;
    return child ? LS_CHILD_SELECTED : LS_NO_MEMBER; // caller must still verify parent
}

static unsigned plr_lcs_chain(id ext, id parent, bool cached, NSString *extID,
                              NSString *hostID, NSUUID **key)
{
    if (!ext) return LS_NO_EXT;
    if (![ext respondsToSelector:@selector(isRedacted)] ||
        ![ext respondsToSelector:@selector(bundleIdentifier)]) return LS_API_MISSING;
    if ([ext isRedacted]) return LS_EXT_REDACTED;
    NSString *name = [ext bundleIdentifier];
    if (!name) return LS_NO_EXT_ID;
    if (![name isEqualToString:extID]) return LS_WRONG_EXT_ID;
    if ([ext respondsToSelector:@selector(uniqueIdentifier)]) {
        id value = [ext uniqueIdentifier];
        if ([value isKindOfClass:[NSUUID class]]) *key = value;
    }
    if (![ext respondsToSelector:@selector(containingBundleRecord)]) return LS_API_MISSING;
    if (!cached) parent = [ext containingBundleRecord];
    if (!parent) return LS_NO_PARENT;
    if (![parent respondsToSelector:@selector(isRedacted)] ||
        ![parent respondsToSelector:@selector(bundleIdentifier)]) return LS_API_MISSING;
    if ([parent isRedacted]) return LS_PARENT_REDACTED;
    NSString *parentName = [parent bundleIdentifier];
    if (!parentName) return LS_NO_PARENT_ID;
    if (![parentName isEqualToString:hostID]) return LS_WRONG_PARENT_ID;
    if (![parent respondsToSelector:@selector(isPlaceholder)]) return LS_API_MISSING;
    return [parent isPlaceholder] ? LS_PARENT_PLACEHOLDER : LS_PARENT_MATCH;
}

static struct plr_lcs_detail plr_lcs_compare(const struct plr_lcs_target *target,
        Class extClass, Class appClass, const struct plr_lcs_seen *seen, double cutoff)
{
    NSString *extID = @(target->extID), *hostID = @(target->hostID);
    struct plr_lcs_detail result = {0};
    NSUUID *keys[LS_STEP_COUNT] = {nil};
    for (unsigned i = 0; i < LS_STEP_COUNT; ++i) {
        if (NSProcessInfo.processInfo.systemUptime > cutoff) {
            result.state[i] = LS_OVERRUN;
            continue;
        }
        @try {
            id ext = nil;
            NSError *error = nil;
            if (i == LS_BY_ID) {
                if (![extClass instancesRespondToSelector:@selector(initWithBundleIdentifier:error:)])
                    continue;
                ext = seen->ext;
            } else if (i == LS_BY_URL) {
                if (![extClass instancesRespondToSelector:@selector(initWithURL:error:)]) continue;
                NSURL *url = [NSURL fileURLWithPath:@(target->extDir) isDirectory:YES];
                ext = [[extClass alloc] initWithURL:url error:&error];
            } else if (i == LS_MEMBER_ID || i == LS_MEMBER_URL) {
                id host = seen->host;
                if (i == LS_MEMBER_URL) {
                    if (![appClass instancesRespondToSelector:@selector(initWithURL:allowPlaceholder:error:)])
                        continue;
                    NSURL *url = [NSURL fileURLWithPath:@(target->hostDir) isDirectory:YES];
                    host = [[appClass alloc] initWithURL:url allowPlaceholder:NO error:&error];
                } else if (!seen->hostAPI) continue;
                if (error) result.errors |= 1u << i;
                unsigned found = plr_lcs_find_child(host, seen->members, i == LS_MEMBER_ID,
                                                     hostID, extID, &ext);
                if (found != LS_CHILD_SELECTED) {
                    result.state[i] = found;
                    continue;
                }
            } else {
                // Use a matching built-in extension's actual typed UUID only.
                // No fabricated UUID, placeholder lookup, string conversion or persistence.
                const unsigned priority[] = { LS_MEMBER_ID, LS_BY_ID, LS_BY_URL, LS_MEMBER_URL };
                for (unsigned j = 0; j < sizeof priority / sizeof priority[0]; ++j) {
                    if (keys[priority[j]]) { result.from = priority[j] + 1; break; }
                }
                if (!result.from) { result.state[i] = LS_NO_UUID; continue; }
                if (![extClass instancesRespondToSelector:@selector(initWithUUID:error:)]) continue;
                ext = [[extClass alloc] initWithUUID:keys[result.from - 1] error:&error];
            }
            if (error) result.errors |= 1u << i;
            // A repeated LS object can acquire a weak parent as an effect of looking
            // up its host in this helper. Flag reuse of the initial extension object.
            if (ext && i != LS_BY_ID && ext == seen->ext) result.reuse |= 1u << i;
            NSUUID *key = nil;
            result.state[i] = plr_lcs_chain(ext, seen->parent, i == LS_BY_ID, extID, hostID, &key);
            keys[i] = key;
            if (key) result.have |= 1u << i;
        } @catch (NSException *e) {
            (void)e; // exceptions from this helper's own observation only
            result.state[i] = LS_OBSERVER_EXCEPTION;
        }
    }
    if (result.from) {
        for (unsigned i = 0; i < LS_STEP_COUNT; ++i) {
            if ([keys[i] isEqual:keys[result.from - 1]]) result.same |= 1u << i;
        }
    }
    return result;
}

static int plr_lcs_detail_format(char *line, size_t capacity, unsigned sample, unsigned item,
                                  unsigned long long ms, unsigned long long end,
                                  struct plr_lcs_detail d)
{
    return snprintf(line, capacity, PLR_LCS_DETAIL,
                    sample, item, ms, end, d.state[0], d.state[1], d.state[2], d.state[3],
                    d.state[4], d.from, d.have, d.same, d.reuse, d.errors);
}

static void plr_lcs_detail_emit(unsigned sample, unsigned item, double start, struct plr_lcs_detail d)
{
    char line[PLR_LCS_DETAIL_MAX + 1];
    int n = plr_lcs_detail_format(line, sizeof line, sample, item, (unsigned long long)(start * 1000),
        (unsigned long long)(NSProcessInfo.processInfo.systemUptime * 1000), d);
    if (n > 0 && (size_t)n < sizeof line && plr_lcs_detail_metric(line)) plr_lcs_output(line, n);
}

static void plr_lcs_sample(unsigned sample, double deadline)
{
    @autoreleasepool {
        // Only these 22G100 classes and selectors. Unavailability is observable.
        static dispatch_once_t once;
        dispatch_once(&once, ^{
            if (!NSClassFromString(@"LSApplicationExtensionRecord") || !NSClassFromString(@"LSBundleRecord")) {
                // Keep this system framework loaded for all pending samples.
                (void)dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices",
                             RTLD_LAZY | RTLD_LOCAL);
            }
        });
        Class ext = NSClassFromString(@"LSApplicationExtensionRecord");
        Class host = NSClassFromString(@"LSBundleRecord");
        for (unsigned i = 0; i < sizeof plr_lcs_targets / sizeof plr_lcs_targets[0]; ++i) {
            @autoreleasepool {
                struct plr_lcs_seen seen = {0};
                struct plr_lcs_row row = {.seen = &seen};
                const double started = NSProcessInfo.processInfo.systemUptime;
                const struct plr_lcs_target *item = &plr_lcs_targets[i];
                plr_lcs_files(item, &row);
                @try {
                    plr_lcs_lookup(item, ext, host, &row);
                } @catch (NSException *exception) {
                    // Local observation only. No exception from the observed
                    // processes is intercepted and no exception text is logged.
                    (void)exception;
                    row.err |= LCS_OBSERVER_EXCEPTION;
                }
                if (NSProcessInfo.processInfo.systemUptime > deadline + 8.0) row.err |= LCS_LATE;
                plr_lcs_emit(sample, i, row);
                if (!(row.err & LCS_OBSERVER_EXCEPTION)) {
                    @try {
                        struct plr_lcs_detail d = plr_lcs_compare(item, ext,
                            NSClassFromString(@"LSApplicationRecord"), &seen, deadline + 8.0);
                        plr_lcs_detail_emit(sample, i, started, d);
                    } @catch (NSException *e) {
                        (void)e;
                        struct plr_lcs_detail d = {0};
                        for (unsigned k = 0; k < LS_STEP_COUNT; ++k) d.state[k] = LS_OBSERVER_EXCEPTION;
                        plr_lcs_detail_emit(sample, i, started, d);
                    }
                }
            }
        }
    }
}

void plr_lcs_schedule(void);
void plr_lcs_schedule(void)
{
    static unsigned int queued;
    if (__atomic_exchange_n(&queued, 1u, __ATOMIC_RELAXED)) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        @autoreleasepool {
            if (getuid() != 501 || geteuid() != 501) return;
            dispatch_queue_t q = dispatch_queue_create("org.unixnu.lcs.observer",
                dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0));
            const unsigned offsets[] = {110, 130, 179};
            const double start = NSProcessInfo.processInfo.systemUptime;
            for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
                double deadline = start + offsets[i];
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)offsets[i] * NSEC_PER_SEC),
                               q, ^{ plr_lcs_sample(i, deadline); });
            }
        }
    });
}
