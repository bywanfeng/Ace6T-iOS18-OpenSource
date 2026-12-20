// SPDX-License-Identifier: BSD-2-Clause-Patent
// Invoke the real template initializer with a memory-only preference sink.
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

typedef int proc_t;
#ifndef NODEV
#define NODEV ((dev_t)-1)
#endif
static int uid, global_rc, language_rc, earlier_rc, calls;
static int proc_getpid(proc_t p) { return p; }
static int vfs_context_current(void) { return uid; }
static int kauth_cred_getuid(int cred) { return cred; }
static int vfs_context_ucred(int ctx) { return ctx; }

static int plr_write_ram_pref(proc_t p, dev_t disk, const char *path,
    const char *xml, int size, uid_t owner, gid_t group, bool replace) {
    assert(p == 1 && disk == 23 && size == (int)strlen(xml));
    if (strstr(path, "assistant")) {
        assert(!strcmp(path, "/private/var/mobile/Library/Preferences/com.apple.assistant.backedup.plist"));
        assert(owner == 501 && group == 501 && !replace);
        assert(strstr(xml, "<key>Session Language</key><string>zh-CN</string>"));
        ++calls;
        return language_rc;
    }
    if (strstr(path, "purplebuddy.plist")) return earlier_rc;
    if (replace) {
        assert(owner == 501 && strstr(xml,"<string>zh-Hans-CN</string>"));
        assert(strstr(xml,"<key>AppleLocale</key><string>zh_CN</string>"));
        return global_rc;
    }
    return 0;
}

#include "seed.inc"

static void attempt(int g, int lang, int earlier, int expected, unsigned count, int writes) {
    unsigned n = 99;
    calls = 0; global_rc = g; language_rc = lang; earlier_rc = earlier;
    assert(plr_seed_skip_setup(1,23,&n) == expected && n == count && calls == writes);
}

int main(void) {
    attempt(0, 0, 0, 0, 9 + NEW, NEW);
    attempt(EEXIST, 0, 0, 0, 8, 0);
    attempt(0, EEXIST, 0, 0, 9, NEW);
    attempt(EIO, 0, 0, EIO, 5, 0);
    attempt(0, 0, EROFS, EROFS, 0, 0);
    attempt(0, EIO, 0, NEW ? EIO : 0, 9, NEW);
    attempt(0, ENOSPC, 0, NEW ? ENOSPC : 0, 9, NEW);
#if NEW
    calls = 0;
    assert(plr_seed_session_language(0,23) == EACCES);
    assert(plr_seed_session_language(8,23) == EACCES);
    assert(plr_seed_session_language(1,NODEV) == EACCES);
    uid = 501;
    assert(plr_seed_session_language(1,23) == EACCES && !calls);
#endif
    printf("R%d fresh mobile Session Language writes=%d. Existing, mismatched, and short-write paths checked.\n",62+NEW,NEW);
}
