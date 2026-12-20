#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Test the actual xnu-work service-exit body. All outputs stay in scratch."""
import argparse
import hashlib
import json
import os
import runpy
from pathlib import Path
import subprocess as sp
import tempfile

HERE = Path(__file__).resolve().parent
DEFAULT = HERE.parents[2] / 'port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree'
REL = 'osfmk/kern/exception.c'


def build(tree, dst, patch):
    recipe = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/osfmk/DEVELOPMENT/exception.o.json'
    r = json.loads(recipe.read_text().strip().rstrip(','))
    src = tree / '.cache/xnu-work' / REL
    assert src.resolve() == Path(r['file']).resolve()
    tmp = dst / REL
    tmp.parent.mkdir(parents=True)
    tmp.write_bytes(src.read_bytes())
    original = tmp.read_bytes()
    def apply(flag):
        sp.run(['patch', '-p1', '-F', '0', flag, '-i', str(patch)], cwd=dst,
               check=True, stdin=sp.DEVNULL)
    if b'PLR BBabort v1 ' in original:
        apply('-R')
    before = tmp.read_text()
    apply('-N')
    after = tmp.read_text()
    if b'PLR BBabort v1 ' in original:
        assert original == tmp.read_bytes()
    insert = ''.join(row[1:] for row in patch.read_text().splitlines(True)
                     if row.startswith('+') and not row.startswith('+++'))
    assert after.count(insert) == 1 and after.replace(insert, '') == before
    assert insert.count('backtrace_user(') == 1
    assert not any(s in insert for s in ('copyin', 'copyout', 'plr_sb_notes', 'crash_info', 'get_user'))
    args = r['arguments']
    assert args[2] == r['file'] and args[3] == '-o' and args.count('-o') == 1
    assert not {'-MJ','-MF','-MD','-MMD'}.intersection(args)
    obj = dst / 'exception.o'
    args[2], args[4] = str(tmp), str(obj)
    args += ['-iquote', str(src.parent)]
    sp.run(args, cwd=r['directory'], check=True)
    data = obj.read_bytes()
    assert data[:4] == b'\xcf\xfa\xed\xfe'
    assert all(s in data for s in (b'PLR BBabort v1 ', b'PLR BBpc v1 ', b'PLR SBpc ', b'PLR backboardd BUS ', b'  PC'))
    print('PASS zero-fuzz patch and arm64e object', len(data), hashlib.sha256(data).hexdigest())
    return after



def exercise(src, dst):
    def cut(start, end):
        i = src.index(start)
        return src[i:src.index(end, i)]
    fields = cut('static const char *const plr_service_names[]', 'static void\nplr_print_sb_abort(')
    old = cut('static void\nplr_print_exit(', '/* The syscall stub')
    body = cut('void plr_record_service_exit(const char *,', 'void plr_replay_stop(void);')
    harness = r"""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <pthread.h>
typedef struct fixture_task { uint64_t mach_header_vm_address; unsigned task_shared_region_slide; } *task_t;
static task_t current_task(void) {
    static struct fixture_task fixture={0x100100000ULL,0xc000};
    return &fixture;
}
typedef int arm_saved_state_t;
#define current_thread() NULL
#define find_user_regs(t) ((arm_saved_state_t*)NULL)
#define is_saved_state64(ss) false
#define get_saved_state_pc(ss) 0ULL
#define get_saved_state_reg(ss, r) 0
#define BTUINFO_INIT {0,0}
#define BTI_TRUNCATED 2u
struct backtrace_user_info {int btui_error; unsigned btui_info;};
static unsigned wanted, calls8, calls32, notes, traps;
static int error;
static unsigned backtrace_user(uintptr_t *bt, unsigned max, void *ctl, struct backtrace_user_info *inf) {
    assert(!ctl && (max==8 || max==32));
    __atomic_fetch_add(max==8 ? &calls8 : &calls32,1u,__ATOMIC_RELAXED);
    if(max==32) { inf->btui_error=error; inf->btui_info=error||wanted>max?BTI_TRUNCATED:0; }
    unsigned n=wanted>max?max:wanted;
    for (unsigned i=0;i<max;++i) bt[i]=i<n?0x180000000UL+4*i:0xbad;
    return n;
}
static void plr_sb_trap(unsigned pid) {assert(pid==45); ++traps;}
static void plr_sb_notes(unsigned pid,unsigned slide) {
    assert(pid>=50 && pid<54 && slide==0xc000);
    ++notes;
}
void plr_display_summary(void) {}
""" + fields + old + r"""
static void plr_print_sb_abort(const struct plr_abort_record *rec) {
    assert(rec->pid==50+notes && rec->slide==0xc000);
}
""" + body + r"""
static void *race(void *arg) {
    plr_record_service_exit("backboardd",(unsigned)(uintptr_t)arg,SIGABRT);
    return NULL;
}
int main(int argc,char **argv) {
    assert(argc==4);
    wanted=atoi(argv[1]); error=atoi(argv[2]); int mode=atoi(argv[3]);
    if (mode==2) {
        plr_record_service_exit("backboardd",31,SIGBUS);
        pthread_t t[16];
        for (uintptr_t i=0;i<16;++i) assert(!pthread_create(&t[i],NULL,race,(void *)(i+10)));
        for (unsigned i=0;i<16;++i) assert(!pthread_join(t[i],NULL));
        assert(calls32==1&&calls8==1&&!notes);
        return 0;
    }
    if (mode) {
        plr_record_service_exit("backboardd",31,SIGBUS);
        plr_record_service_exit("backboardd",32,SIGKILL);
        plr_record_service_exit("backboardd2",34,SIGABRT);
        plr_record_service_exit("SpringBoard",45,SIGTRAP);
        for(unsigned j=0;j<5;++j) plr_record_service_exit("SpringBoard",50+j,SIGABRT);
        assert(calls32==4&&notes==4&&traps==1&&calls8==2);
    }
    plr_record_service_exit("backboardd",62,SIGABRT);
    plr_record_service_exit("backboardd",63,SIGABRT);
    assert(calls32==(mode?5:1)&&calls8==(mode?2:1)&&notes==(mode?4:0));
    return 0;
}
"""
    file = dst/'harness.c'
    file.write_text(harness)
    binary = dst/'harness'
    sp.run(['xcrun','clang','-std=c11','-Wall','-Wextra','-Werror','-pthread','-O1',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all',file,'-o',binary],check=True)
    wire = runpy.run_path(str(HERE.parents[2]/'work/full74/plrlogprivacy.py'))
    cases = [(0,14,0), (5,14,0), (8,0,0), (31,0,0), (32,0,0), (33,0,0), (33,0,1), (33,0,2)]
    for count, err, mode in cases:
        raw = sp.check_output([binary,str(count),str(err),str(mode)])
        transport = wire['Filter'](local_ui=True)
        restored = b''.join(transport.push(raw[i:i+7]) for i in range(0,len(raw),7)) + transport.finish()
        assert restored==raw and not transport.masked
        lines = restored.decode('ascii').splitlines()
        header, = [line for line in lines if line.startswith('PLR BBabort ')]
        n = min(32,count)
        pid = int(header.split('pid=')[1].split()[0])
        assert (10<=pid<26) if mode==2 else (pid==62)
        assert header == (f'PLR BBabort v1 pid={pid} sig=6 base=100100000 cacheSlide=c000 '
                          f'n={n} err={err} trunc={int(bool(err or count>32))}')
        pcs = [f'{0x180000000 + 4*i:x}' for i in range(n)]
        expected = [f'PLR BBpc v1 pid={pid} i={i} ' + ' '.join((pcs+['0']*3)[i:i+4])
                    for i in range(0,n,4)]
        assert [ln for ln in lines if ln.startswith('PLR BBpc ')] == expected
        legacy, = [ln for ln in lines if ln.startswith('PLR backboardd pid=')]
        if mode==1:
            assert 'pid=31 sig=10 ' in legacy
        elif mode==0:
            assert lines[0] == 'PLR backboardd pid=62 sig=6 base=100100000 cacheSlide=c000'
            assert lines[1] == '  PC'+''.join(' '+x for x in pcs[:4])
            if n>4:
                assert lines[2] == '    '+' '.join(pcs[4:8])
        assert not any('bad' in ln for ln in lines)
    print('PASS ASan/UBSan eight cases including zero/partial/error, truncation, old PC, independent process slots, synchronized winner')


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--tree', type=Path, default=DEFAULT)
    cli.add_argument('--patch', type=Path, default=HERE.parents[2]/'port-full74/device/patches/xnu/plr-backboard-abort.patch')
    opts = cli.parse_args()
    with tempfile.TemporaryDirectory(prefix='test-', dir=HERE) as d:
        dst = Path(d)
        os.environ.update(TMPDIR=d, CLANG_MODULE_CACHE_PATH=str(dst/'cache'))
        src = build(opts.tree.resolve(), dst, opts.patch.resolve())
        exercise(src, dst)


if __name__ == '__main__':
    main()
