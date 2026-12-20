#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Isolated host and arm64e checks for C11 Memshare. No I/O beyond private inputs and a temporary build."""
import argparse
import ctypes
import json
from pathlib import Path
import re
import runpy
import struct
import subprocess as sp
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
PKG = ROOT/'port-full74/device/package'
OFFLINE = '-DPLR_C11_MEMSHARE_OFFLINE=1'


def build_target(folder, recipe):
    if not recipe:
        resolved = json.loads((ROOT/'port-full74/resolved.json').read_text())
        recipe = Path(resolved['output'])/'tree/build/plr-touch/build.json'
    records = json.loads(recipe.read_text())['records']
    assert not any('PlrC11Memshare' in str(row) for row in records)
    clang = Path(sp.check_output(['xcrun', '--find', 'clang'], text=True).strip())
    objects = []
    for source, language, template in [(PKG/'PlrC11Memshare.c', '-xc', '/QcomMdt.c'),
                                       (HERE/'test-c11-memshare-caller.cpp', '-xc++', '/PlrBattery.cpp')]:
        record, = [row for row in records if row.get('source', '').endswith(template)]
        cmd = [str(Path(record['recipe']).parent) if a == '.' else a for a in record['args']]
        assert cmd[1] == language and cmd[3] == '-o' and cmd.count('-o') == 1 and '-c' in cmd
        assert cmd[cmd.index('-arch')+1] == 'arm64e'
        assert not any(a.startswith(('-M', '-fmodule', '-serialize', '-save', '-fprofile',
                                     '-fcoverage', '-index', '-emit', '@', '-fplugin', '-MJ'))
                       for a in cmd)
        assert Path(cmd[0]).resolve() == clang.resolve()
        cmd += [OFFLINE, '-I'+str(PKG), '-Werror', '-Wframe-larger-than=1024']
        obj = folder/(source.stem+'.o')
        cmd[2], cmd[4] = str(source), str(obj)
        sp.run(cmd, cwd=folder, check=True)
        objects.append(obj)
    cpp_imports = sp.check_output(['xcrun', 'nm', '-u', objects[1]], text=True).split()
    assert all('_plr_ms_'+k in cpp_imports for k in ('bind', 'begin', 'finish', 'invalidate'))
    combined = folder/'memshare-partial.o'
    sp.run(['xcrun', 'ld', '-r', '-arch', 'arm64e', '-platform_version', 'ios', '18.6', '18.6',
            '-o', combined, *objects], cwd=folder, check=True)
    external = set(sp.check_output(['xcrun', 'nm', '-u', combined], text=True).split())
    assert external <= {'___stack_chk_fail', '___stack_chk_guard', '_bzero', '_memcpy', '_memset'}, external
    symbols = sp.check_output(['xcrun', 'nm', combined], text=True)
    assert ' _plr_ms_cpp_contract' in symbols
    for suffix in ('bind', 'begin', 'finish', 'invalidate'):
        assert ' T _plr_ms_'+suffix in symbols
    print('PASS separate arm64e iOS 18.6 C/C++ partial link, remaining imports', sorted(external))


def c11_codec(resources, test_library):
    """Only the vendor's pure QMI encode/decode functions and EI tables.
    Kernel context, modem handlers, allocator, IPC and SCM are never entered.
    """
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC, UC_HOOK_CODE
    from unicorn.arm64_const import (
        UC_ARM64_REG_X0 as X0, UC_ARM64_REG_X1 as X1, UC_ARM64_REG_X2 as X2, UC_ARM64_REG_X3 as X3,
        UC_ARM64_REG_X4 as X4, UC_ARM64_REG_SP as SP, UC_ARM64_REG_LR as LR, UC_ARM64_REG_PC as PC,
        UC_ARM64_REG_SP_EL0 as SP_EL0)
    common = resources['COMMON']
    mods = common['stock_modules'](common['DEFAULT_IMAGE'],resources['MODULES'])
    resources['memshare_modules'](mods)
    sec = common['section']
    helper, heap = mods['qmi_helpers.ko'],mods['heap_mem_ext_v01.ko']
    text = sec(helper,b'.text')
    syms = list(struct.iter_unpack('<IBBHQQ',sec(helper,b'.symtab')))
    strings = sec(helper,b'.strtab')
    names = [strings[s[0]:].split(b'\0',1)[0].decode() for s in syms]
    code = {names[i]:s[4:] for i,s in enumerate(syms) if s[5]}
    assert code['qmi_encode']==(0x264,0x494) and code['qmi_decode']==(0x750,0x4b8)
    assert code['qmi_response_type_v01_ei']==(0x470,0x60)
    calls = {at:names[info>>32] for at,info,_ in struct.iter_unpack('<QQq',sec(helper,b'.rela.text'))
             if info & 0xffffffff == 283}
    names = sec(heap,b'.strtab')
    schemas = {names[s[0]:].split(b'\0',1)[0].decode():s[4] for s in
               struct.iter_unpack('<IBBHQQ',sec(heap,b'.symtab')) if s[3]==3 and s[5]}

    binary, table, scratch, stack, thread = 0x10000, 0x20000, 0x30000, 0x40000, 0x50000
    stop = binary+0xf00
    data = bytearray(sec(heap,b'.data'))
    for off,_,_ in struct.iter_unpack('<QQq',sec(heap,b'.rela.data')):
        struct.pack_into('<Q',data,off,table if off in (0x238,0x298) else table+0x800)
    machine = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    machine.mem_map(binary,4096,UC_PROT_READ|UC_PROT_EXEC)
    machine.mem_map(table,4096,UC_PROT_READ)
    machine.mem_map(scratch,4096,UC_PROT_READ|UC_PROT_WRITE)
    machine.mem_map(stack,16384,UC_PROT_READ|UC_PROT_WRITE)
    machine.mem_map(thread,4096,UC_PROT_READ)
    machine.mem_write(table,bytes(data))
    machine.mem_write(table+0x800,sec(helper,b'.rodata')[0x470:0x4d0])
    for key in ('qmi_decode','qmi_encode'):
        entry,n = code[key]
        machine.mem_write(binary+entry,text[entry:entry+n])

    def step(uc, address, size, unused):
        off = address-binary
        assert size == 4 and (0x264<=off<0x6f8 or 0x750<=off<0xc08)
        if off not in calls:
            return
        assert calls[off]=='memcpy', (hex(off),calls[off])
        dst,src,n = (uc.reg_read(x) for x in (X0,X1,X2))
        assert 0<n<=16 and all(any(base<=p and p+n<=base+extent
                                    for base,extent in [(scratch,4096),(stack,16384)]) for p in (dst,src))
        uc.mem_write(dst,bytes(uc.mem_read(src,n)))
        uc.reg_write(LR,address+4)
        uc.reg_write(PC,address+4)
    machine.hook_add(UC_HOOK_CODE,step)

    def codec(schema,body):
        # Pure EI interpreter at nesting level 1, no vendor allocators.
        assert 0<len(body)<=32
        machine.mem_write(scratch,bytes(4096))
        machine.mem_write(scratch,body)
        for mode,dst,src,limit in [('qmi_decode',scratch+2048,scratch,len(body)),
                                   ('qmi_encode',scratch+256,scratch+2048,64)]:
            for reg,val in [(X0,table+schemas[schema]),(X1,dst),(X2,src),(X3,limit),(X4,1),
                            (SP,stack+16384),(SP_EL0,thread),(LR,stop)]:
                machine.reg_write(reg,val)
            machine.emu_start(binary+code[mode][0],stop,count=12000)
            assert machine.reg_read(PC)==stop and machine.reg_read(X0)==len(body), (mode,schema,machine.reg_read(X0))
        assert bytes(machine.mem_read(scratch+256,len(body)))==body
        return bytes(machine.mem_read(scratch+2048,1048))

    lib = ctypes.CDLL(str(test_library))
    vector = lib.ms_vector
    vector.argtypes = [ctypes.c_uint,ctypes.c_void_p,ctypes.c_void_p]
    vector.restype = None
    for idx in range(30):
        a,b = ctypes.create_string_buffer(39),ctypes.create_string_buffer(37)
        vector(idx,a,b)
        client = (1,5,6,7,8)[idx//6]
        base = 0xe0000000+(idx//6)*0x800000
        op = (0x24,0x22,0x23)[idx%3]
        success = idx%6<3
        for tag,buf,role in [(0,a,'req'),(2,b,'resp')]:
            flag,txn,msg,n = struct.unpack_from('<BHHH',buf.raw)
            assert (flag,txn,msg)==(tag,0x2324,op) and 0<n<=len(buf)-7
            schema = ('query_size','alloc_generic','free_generic')[idx%3]
            abi = codec('mem_'+schema+'_'+role+'_msg_data_v01_ei',buf.raw[7:7+n])
            if tag==0:
                if op==0x22:
                    assert struct.unpack_from('<4IBB',abi)==(8193,client,0,0x80403020,1,1)
                elif op==0x23:
                    assert struct.unpack_from('<I4xQI',abi)==(1,base,8193)
                    assert struct.unpack_from('<B3xIB3xI',abi,1032)==(1,client,1,0)
                else:
                    assert struct.unpack_from('<IB3xI',abi)==(client,1,0)
            else:
                assert struct.unpack_from('<HH',abi)==((0,0) if success else (1,2 if op==0x22 else 3))
                if not success or op==0x23:
                    assert not any(abi[4:])
                elif op==0x22:
                    assert struct.unpack_from('<B3xIB3xI4xQI',abi,4)==(1,0x80403020,1,1,base,8193)
                else:
                    assert struct.unpack_from('<B3xI',abi,4)==(1,4096)
    print('PASS 60 synthetic SDUs, C11 QMI decode and encode each verified with real EI tables')


def verify_exclusions(resources):
    """Compare the guarded low DDR union to both C11 trees plus the Mu table."""
    board = resources['BOARD']
    excluded = set()
    for name,digest in board['TREES'].items():
        tree = ROOT/name
        assert resources['sha256'](tree.read_bytes()).hexdigest()==digest
        excluded.update(board['board_tree'](tree))
    mu = ROOT/'work/full74/uefi/mu/Platforms/OnePlus/macanPkg/Library/MemoryMapLib/MemoryMapLib.c'
    intervals = [(int(a,16),int(n,16)) for a,n in re.findall(
        r'\{"[^"]+",\s*(0x[\da-fA-F]+),\s*(0x[\da-fA-F]+),\s*(?:AddMem|NoHob),',mu.read_text())
        if 0x80000000<=int(a,16)<1<<32]
    excluded.update(intervals)
    assert len(intervals)==48 and len(excluded)==77
    union = []
    for base,n in sorted(excluded):
        if union and base<=union[-1][1]:
            union[-1][1] = max(base+n,union[-1][1])
        else:
            union.append([base,base+n])
    arr = (PKG/'PlrC11Memshare.c').read_text().split('reserved[] = {',1)[1].split('};',1)[0]
    actual = [(int(a,16),int(n,16)) for a,n in re.findall(r'\{(0x[\da-f]+),\s*(0x[\da-f]+)\}',arr)]
    assert len(actual)==16 and actual==[(a,b-a) for a,b in union]
    print('PASS 77 low DDR exclusions merged into 16 blocked intervals')


def main():
    if not __debug__:
        raise SystemExit('Tests require Python assertions')
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--local',action='store_true',help='C11 DTBs, Mu map, vendor_boot, Unicorn 2, lz4 and dtc required')
    p.add_argument('--target',action='store_true',help='isolated arm64e compile and partial link with trusted local C recipe')
    p.add_argument('--recipe',type=Path)
    args = p.parse_args()
    if args.recipe and not args.target:
        p.error('--recipe requires --target')
    with tempfile.TemporaryDirectory(prefix='plr-ms-') as temp:
        folder = Path(temp)
        base = ['clang','-std=c11','-Wall','-Wextra','-Wshadow','-Wconversion','-Werror','-Wpedantic',
                '-O2','-I'+str(PKG)]
        source = PKG/'PlrC11Memshare.c'
        rejected = sp.run([*base,'-fsyntax-only',source],cwd=folder,capture_output=True,text=True)
        assert rejected.returncode and 'isolated to explicit offline builds' in rejected.stderr
        srcs = [source,HERE/'test-c11-memshare.c']
        exe = folder/'check'
        sp.run([*base,OFFLINE,'-fsanitize=address,undefined','-fno-sanitize-recover=all',*srcs,'-o',exe],
               cwd=folder,check=True)
        sp.run([exe],cwd=folder,check=True)
        if args.local:
            sp.run([*base,OFFLINE,'-DPLR_VECTOR_ONLY=1','-shared','-fPIC',*srcs,'-o',folder/'vectors.so'],
                   cwd=folder,check=True)
            resources = runpy.run_path(str(ROOT/'tools/tests/r60/test-c11-resources.py'))
            verify_exclusions(resources)
            c11_codec(resources,folder/'vectors.so')
        if args.target:
            build_target(folder,args.recipe)
    print('No live leases, ownership changes, IPC, device access or hardware integration')


if __name__=='__main__':
    main()
