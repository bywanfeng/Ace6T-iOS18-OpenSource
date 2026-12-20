// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic helper-only unit tests. No real LS classes, filesystem queries,
// launchd jobs, console writes or communications with any attached devices.
#include "PlrLcsProbe.m"
#include <assert.h>
#include <float.h>

@interface Fixture : NSObject
@property NSString *name;
@property NSURL *path;
@property NSUUID *key;
@property id children;
@property id owner;
@property BOOL redacted, placeholder, fail;
@property unsigned calls;
@end

static Fixture *eID, *eURL, *eUUID, *hID, *hURL, *member, *urlmember;
static unsigned counter, urlCalls, uuidCalls;
static NSUUID *queried;
static BOOL allowReuse;
static const struct plr_lcs_target *target;
@implementation Fixture
- (instancetype)initWithBundleIdentifier:(NSString *)ident error:(NSError **)error
{
    assert(counter++ == 0 && [ident isEqualToString:@(target->extID)]);
    if (!eID) *error = [NSError errorWithDomain:@"fixture" code:1 userInfo:nil];
    return eID;
}
+ (instancetype)bundleRecordWithBundleIdentifier:(NSString *)name allowPlaceholder:(BOOL)flag error:(NSError **)error
{
    assert(!flag && counter++ == 1 && [name isEqualToString:@(target->hostID)]);
    if (!hID) *error = [NSError errorWithDomain:@"fixture" code:2 userInfo:nil];
    return hID;
}
- (instancetype)initWithURL:(NSURL *)url error:(NSError **)error
{
    assert(counter >= 2 && [url.path isEqualToString:@(target->extDir)]);
    ++urlCalls;
    if (!eURL) *error = [NSError errorWithDomain:@"fixture" code:3 userInfo:nil];
    return eURL;
}
- (instancetype)initWithURL:(NSURL *)url allowPlaceholder:(BOOL)flag error:(NSError **)error
{
    assert(counter >= 2 && !flag && [url.path isEqualToString:@(target->hostDir)]);
    ++urlCalls;
    if (!hURL) *error = [NSError errorWithDomain:@"fixture" code:4 userInfo:nil];
    return hURL;
}
- (instancetype)initWithUUID:(NSUUID *)uuid error:(NSError **)error
{
    assert(counter >= 2 && [uuid isKindOfClass:NSUUID.class]);
    ++uuidCalls;
    queried = uuid;
    if (!eUUID) *error = [NSError errorWithDomain:@"fixture" code:5 userInfo:nil];
    return eUUID;
}
- (NSString *)bundleIdentifier { return self.name; }
- (NSURL *)URL { return self.path; }
- (NSUUID *)uniqueIdentifier { assert(!self.redacted); return self.key; }
- (BOOL)isPlaceholder { return self.placeholder; }
- (BOOL)isRedacted { return self.redacted; }
- (id)containingBundleRecord
{
    ++self.calls;
    if (self == eID && self.calls == 1) assert(counter == 1);
    if (self == eID && self.calls > 1) assert(allowReuse && counter == 2);
    if (self.fail) [NSException raise:@"fixture" format:@"synthetic"];
    return self.owner;
}
- (id)applicationExtensionRecords { ++self.calls; return self.children; }
@end

static Fixture *makeRecord(bool ext)
{
    Fixture *r = [Fixture new];
    r.name = ext ? @(target->extID) : @(target->hostID);
    r.path = [NSURL fileURLWithPath:ext ? @(target->extDir) : @(target->hostDir) isDirectory:YES];
    return r;
}

static void fresh(unsigned index)
{
    target = &plr_lcs_targets[index];
    counter = urlCalls = uuidCalls = 0;
    queried = nil;
    allowReuse = NO;
    hID = makeRecord(false);
    hURL = makeRecord(false);
    eID = makeRecord(true);
    eURL = makeRecord(true);
    eUUID = makeRecord(true);
    member = makeRecord(true);
    urlmember = makeRecord(true);
    Fixture *parent = makeRecord(false);
    NSUUID *key = NSUUID.UUID;
    for (Fixture *x in @[eID, eURL, eUUID, member, urlmember]) {
        x.owner = parent;
        x.key = key;
    }
    hID.children = @[member];
    hURL.children = [NSOrderedSet orderedSetWithObject:urlmember];
}

static struct plr_lcs_detail readWith(double deadline)
{
    struct plr_lcs_seen s = {0};
    struct plr_lcs_row r = {.seen = &s};
    plr_lcs_lookup(target, Fixture.class, Fixture.class, &r);
    assert(counter == 2);
    struct plr_lcs_detail d = plr_lcs_compare(target, Fixture.class, Fixture.class, &s, deadline);
    assert(eID.calls <= (allowReuse ? 2U : 1U) && hID.calls <= 1 && urlCalls <= 2 && uuidCalls <= 1);
    char line[192];
    int n = plr_lcs_detail_format(line, sizeof line, 0, 0, 110000, 110020, d);
    assert(n > 0 && n < 192 && (int)strlen(line) == n && plr_lcs_metric(line));
    assert(!strstr(line, "apple") && !strstr(line, "fixture") && !strstr(line, "/"));
    if (queried) assert(!strstr(line, queried.UUIDString.UTF8String));
    return d;
}

#define SNAP() readWith(DBL_MAX)
int main(void)
{
    @autoreleasepool {
        struct plr_lcs_detail d;
        for (unsigned i=0; i<3; ++i) {
            fresh(i);
            d = SNAP();
            for (unsigned j=0; j<LS_STEP_COUNT; ++j) assert(d.state[j] == LS_PARENT_MATCH);
            assert(d.from == 3 && d.have == 31 && d.same == 31 && !d.errors && queried == member.key);
            assert(eID.calls == 1 && hID.calls == 1 && hURL.calls == 1 && uuidCalls == 1 && urlCalls == 2);
        }
        fresh(0);
        allowReuse = YES;
        hID.children = @[eID];
        d = SNAP();
        assert(d.reuse == 4 && d.same == 31);
        fresh(0);
        eID.owner = nil;
        member.owner = makeRecord(false);
        [member.owner setName:nil];
        eURL.owner = makeRecord(false);
        [eURL.owner setName:@"wrong"];
        eUUID.owner = makeRecord(false);
        [eUUID.owner setRedacted:YES];
        urlmember.owner = makeRecord(false);
        [urlmember.owner setPlaceholder:YES];
        d = SNAP();
        assert(d.state[0] == LS_NO_PARENT && d.state[1] == LS_WRONG_PARENT_ID);
        assert(d.state[2] == LS_NO_PARENT_ID && d.state[3] == LS_PARENT_PLACEHOLDER);
        assert(d.state[4] == LS_PARENT_REDACTED && d.have == 31 && d.same == 31);

        fresh(0);
        member.key = NSUUID.UUID;
        d = SNAP();
        assert(d.from == 3 && d.have == 31 && d.same == 4 && queried == member.key);
        fresh(0);
        eID.name = nil; eURL.name = @"wrong"; hID.children = @[]; hURL = nil;
        d = SNAP();
        assert(d.state[0] == LS_NO_EXT_ID && d.state[1] == LS_WRONG_EXT_ID);
        assert(d.state[2] == LS_NO_MEMBER && d.state[3] == LS_NO_HOST && d.state[4] == LS_NO_UUID);
        assert(!d.from && !d.have && !d.same && !uuidCalls && d.errors == 8);
        fresh(0);
        eID = nil; eURL = nil; hID = nil; eUUID = nil;
        d = SNAP();
        assert(d.state[0] == LS_NO_EXT && d.state[1] == LS_NO_EXT && d.state[2] == LS_NO_HOST);
        assert(d.state[4] == LS_NO_EXT && d.from == 4 && d.have == 8 && d.same == 8 && d.errors == 18);
        fresh(0);
        eID.redacted = eURL.redacted = YES;
        hID.redacted = YES; hURL.placeholder = YES;
        d = SNAP();
        assert(d.state[0] == LS_EXT_REDACTED && d.state[1] == LS_EXT_REDACTED);
        assert(d.state[2] == LS_HOST_REDACTED && d.state[3] == LS_HOST_PLACEHOLDER && !uuidCalls);
        fresh(0);
        hID.name = nil; hURL.name = @"wrong"; eUUID.name = nil;
        d = SNAP();
        assert(d.state[2] == LS_NO_HOST_ID && d.state[3] == LS_WRONG_HOST_ID);
        assert(d.from == 1 && d.state[4] == LS_NO_EXT_ID && d.same == 3);
        fresh(0);
        eID.key = nil;
        hID.children = @[member, member]; hURL.children = nil;
        d = SNAP();
        assert(d.state[2] == LS_BAD_MEMBERS && d.state[3] == LS_NO_MEMBERS);
        assert(d.from == 2 && d.same == 18);
        fresh(0);
        NSMutableArray *many = [NSMutableArray array];
        for (int i=0; i<65; ++i) [many addObject:member];
        hID.children = many; hURL.children = [NSSet setWithObject:urlmember]; eURL.fail = YES;
        d = SNAP();
        assert(d.state[1] == LS_OBSERVER_EXCEPTION && d.state[2] == LS_BAD_MEMBERS);
        assert(d.state[3] == LS_PARENT_MATCH && d.state[4] == LS_PARENT_MATCH);
        fresh(0);
        d = readWith(0);
        for (unsigned j=0; j<LS_STEP_COUNT; ++j) assert(d.state[j] == LS_OVERRUN);
        assert(!uuidCalls && !urlCalls);
        fresh(0);
        struct plr_lcs_seen s = {0};
        d = plr_lcs_compare(target, Nil, Nil, &s, DBL_MAX);
        for (unsigned j=0; j<4; ++j) assert(d.state[j] == LS_API_MISSING);
        assert(d.state[4] == LS_NO_UUID);
        char line[192];
        d = (struct plr_lcs_detail){{21,21,21,21,21},4,31,31,30,31};
        int max = plr_lcs_detail_format(line, sizeof line, 2, 2, ULLONG_MAX, ULLONG_MAX, d);
        assert(max == PLR_LCS_DETAIL_MAX && plr_lcs_metric(line));
        assert(!plr_lcs_detail_metric(NULL));
        const char *basic = "PLR LCS v2 sample=0 item=0 ms=119000 end=120000 bid=5 url=10 "
            "child=10 urlchild=10 uuid=10 src=3 have=31 same=31 reuse=4 err=0";
        assert(plr_lcs_metric(basic));
        for (NSArray *pair in @[
            @[@"sample=0",@"sample=3"], @[@"item=0",@"item=03"],
            @[@"ms=119000",@"ms=-1"], @[@"ms=119000",@"ms=120001"],
            @[@"end=120000",@"end=18446744073709551616"], @[@"bid=5",@"bid=22"],
            @[@"url=10",@"url=-1"], @[@"child=10",@"child=22"],
            @[@"uuid=10",@"uuid=22"], @[@"src=3",@"src=5"], @[@"have=31",@"have=32"],
            @[@"same=31",@"same=32"], @[@"reuse=4",@"reuse=3"], @[@"err=0",@"err=32"],
            @[@"err=0",@"err=0 "], @[@"err=0",@"err=0\n"], @[@"err=0",@"err=0 extra"],
            @[@"err=0",@"err="], @[@"sample=0",@"sample= 0"]
        ]) {
            NSString *bad = [@(basic) stringByReplacingOccurrencesOfString:pair[0] withString:pair[1]];
            assert(!plr_lcs_metric(bad.UTF8String));
        }
        printf("PASS LCS v2 synthetic 3 targets, ID/URL/parent/child/UUID, nil stages, mismatch, redacted, placeholder, bounds, exceptions, deadline. max-line=%d\n",max);
    }
    return 0;
}
