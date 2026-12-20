// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standalone host fixtures for the packaged observer. Never schedule an on-device
// sample, contact LaunchServices, enumerate installed apps or open the console.
#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>
#import <os/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/fsgetpath.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include <assert.h>
#include <string.h>

static int mode;
static const char *selected;
static int statmock(const char *path,struct stat *st)
{
    memset(st,0,sizeof(*st));
    bool app = !strcmp(path,"/Applications");
    bool dir = app || [@(path) hasSuffix:@".app"] || [@(path) hasSuffix:@".appex"];
    if (!dir && mode==3) return -1;
    st->st_mode = dir ? S_IFDIR : S_IFREG;
    st->st_size = 99;
    st->st_ino = strstr(path,"appex") ? 42 : 41;
    st->st_dev = (app || mode==2) ? 1 : 2;
    return 0;
}
static int fsmock(const char *path, struct statfs *fs)
{
    selected = path; memset(fs,0,sizeof(*fs));
    return 0;
}
static ssize_t pathmock(char *path,size_t n,fsid_t *fs,uint64_t ino)
{
    (void)fs; (void)ino;
    if (mode==1) return -1;
    return snprintf(path,n,"%s",mode==4 ? "/unrelated" : selected);
}
#define lstat statmock
#define statfs(p,b) fsmock((p),(b))
#define fsgetpath pathmock
#include "PlrLcsProbe.m"
#undef fsgetpath
#undef statfs
#undef lstat
#include "PlrLogPrivacy.h"

@interface FakeRecord : NSObject
@property(nonatomic,copy) NSString *identifier;
@property(nonatomic,copy) NSString *path;
@property(nonatomic,strong) id owner;
@property(nonatomic,strong) NSArray *children;
@end
static FakeRecord *hostRecord, *extRecord;
static bool lookupExt, lookupHost;
@implementation FakeRecord
+ (id)bundleRecordWithBundleIdentifier:(NSString *)identifier allowPlaceholder:(BOOL)allow error:(NSError **)error
{
    assert(!allow && lookupExt && [identifier isEqualToString:@"com.apple.BarcodeScanner"]);
    lookupHost = true;
    if (!hostRecord) *error = [NSError errorWithDomain:@"test" code:1 userInfo:nil];
    return hostRecord;
}
- (instancetype)initWithBundleIdentifier:(NSString *)identifier error:(NSError **)error
{
    assert(!lookupHost && [identifier isEqualToString:@"com.apple.BarcodeScanner.BSCaptureExtension"]);
    lookupExt = true;
    if (!extRecord) *error = [NSError errorWithDomain:@"test" code:1 userInfo:nil];
    return extRecord;
}
- (id)containingBundleRecord
{
    assert(!lookupHost);
    return self.owner;
}
- (id)applicationExtensionRecords { return self.children; }
- (NSString *)bundleIdentifier { return self.identifier; }
- (NSURL *)URL { return self.path ? [NSURL fileURLWithPath:self.path isDirectory:YES] : nil; }
@end

static struct plr_lcs_row snapshot(void)
{
    lookupExt = lookupHost = false;
    struct plr_lcs_row row = {0};
    plr_lcs_lookup(&plr_lcs_targets[0],[FakeRecord class],[FakeRecord class],&row);
    assert(lookupHost && lookupExt);
    return row;
}

int main(void)
{
    @autoreleasepool {
        const struct plr_lcs_target *t=&plr_lcs_targets[0];
        for (mode = 0; mode < 5; mode++) {
            struct plr_lcs_row row = {0};
            plr_lcs_files(t,&row);
            if (mode==0) assert(row.files==15 && row.path==31 && !row.err);
            if (mode==1) assert(row.files==15 && row.path==16 && row.err==64);
            if (mode==2) assert(row.files==15 && row.path==63 && !row.err);
            if (mode==3) assert(!row.files && row.path==31 && row.err==32);
            if (mode==4) assert(row.files==15 && row.path==21 && !row.err);
        }
        hostRecord=[FakeRecord new];
        hostRecord.path=@(t->hostDir);
        hostRecord.identifier=@(t->hostID);
        extRecord=[FakeRecord new];
        extRecord.path=@(t->extDir);
        extRecord.identifier=@(t->extID);
        extRecord.owner=hostRecord;
        hostRecord.children=@[extRecord];
        struct plr_lcs_row row=snapshot();
        assert(row.ext==4 && row.host==4 && row.parent==4 && row.member==3 && !row.err);
        extRecord.owner=nil;
        row=snapshot();
        assert(row.ext==4 && row.host==4 && row.parent==1 && row.member==3 && !row.err);
        extRecord.path=@"/different/path";
        hostRecord.children=@[];
        row=snapshot();
        assert(row.ext==5 && row.member==1);
        extRecord.identifier=@"other";
        row=snapshot();
        assert(row.ext==2 && row.parent==0);
        hostRecord.children=nil;
        extRecord=hostRecord=nil;
        row=snapshot();
        assert(row.ext==1 && row.parent==0 && row.host==1 && row.member==0 && row.err==6);
        row=(struct plr_lcs_row){0};
        plr_lcs_lookup(t,Nil,Nil,&row);
        assert(row.ext==0 && row.host==0 && row.err==1);
        const char *good="PLR LCS v1 sample=2 item=2 files=15 path=63 ext=5 parent=5 host=5 member=4 err=255";
        assert(plr_lcs_metric(good) && plrLogBody("ace6t-touch-state",good)==good);
        assert(!plr_lcs_metric(NULL) && !plr_lcs_metric("") && !plr_lcs_metric("wrong metric"));
        for (NSString *tail in @[@"\n", @"  ", @" personal", @"0", @" err=0"]) {
            assert(!plr_lcs_metric([[@(good) stringByAppendingString:tail] UTF8String]));
        }
        for (NSArray *invalid in @[@[@"item=2",@"item=3"], @[@"sample=2",@"sample=04"],
                                   @[@"files=15",@"files=16"], @[@"path=63",@"path=64"],
                                   @[@"ext=5",@"ext=6"], @[@"parent=5",@"parent=-1"],
                                   @[@"host=5",@"host=6"], @[@"member=4",@"member=5"],
                                   @[@"err=255",@"err=256"], @[@"err=255",@"err=099"]]) {
            NSString *bad=[@(good) stringByReplacingOccurrencesOfString:invalid[0] withString:invalid[1]];
            assert(!plr_lcs_metric(bad.UTF8String));
        }
        puts("PASS synthetic LS states, parent mismatch, noncanonical paths, no VGET, unavailable API and privacy filtering");
    }
    return 0;
}
