#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline PLR USB log queue and worker checks. No USB port or device is opened.

--objects also builds the real pinned DWC3/PLR units in a private directory.
--tsan runs the same threaded fixture under ThreadSanitizer as a second check.
"""
import argparse
import hashlib
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tarfile
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
KIT = ROOT/'port-full74/device/package'
TREE = ROOT/'port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree'
ARCHIVE = ROOT/'work/full74/evidence/community-log/qcom-usb.tgz'
PIN = 'QcomXnuUsbDebug-de6d7548cf85f7c4f10eee3d6936790eb30bf97d/'


def fixture(folder, tsan):
    assert hashlib.sha256(ARCHIVE.read_bytes()).hexdigest() == '244cd899dc6270c5dc868b24a6cd6244aba0ad8f27008184be840ca46a95a844'
    with tarfile.open(ARCHIVE, 'r:gz') as package:
        header = package.extractfile(PIN+'kernel/QcomUsbBuffer.h').read()
        (folder/'QcomUsbBuffer.h').write_bytes(header)
        backend = package.extractfile(PIN+'kernel/QcomXnuUsbDebug.c').read().decode()
        formatting = backend[backend.index('static char *append_text('):
                             backend.index('/* Small in-band accounting records')]
        assert 'static char *append_decimal(' in formatting
        assert b'#define DWC3_TX_BYTES 16384u' in package.extractfile(PIN+'usb/Dwc3.h').read()
        assert b'#define EP_BUFFER_BYTES 4096u' in package.extractfile(PIN+'usb/Dwc3.c').read()
    source=(KIT/'PlrUsbLog.c').read_text()
    body=source[source.index('#include "QcomUsbBuffer.h"'):source.index('#include "PlrUsbBackend.inc"')]
    service=source[source.index('static struct plr_usb_notice_state'):source.index('void plr_usb_poll_stop(void)\n{')]
    assert 'plr_usb_interval_ms(' in service and 'clock_interval_to_deadline(delay,NSEC_PER_MSEC' in source
    assert service.count('poll_owned(')==service.count('backlog_drain_owned();')==1
    assert not any(t in body+service for t in ('daif','printf(', 'kalloc', 'thread_block(', 'while (','ml_set_interrupts'))
    (folder/'queue.inc').write_text(body)
    (folder/'service.inc').write_text(formatting+service)
    for sanitizer in ['address,undefined']+(['thread'] if tsan else []):
        subprocess.run([os.environ.get('CC','clang'), '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-pthread', '-fsanitize='+sanitizer,'-fno-sanitize-recover=all','-I',folder,
                        HERE/'test-usb-log.c','-o',folder/'host'], check=True)
        subprocess.run([folder/'host'], check=True, timeout=40)


def objects(tree, folder):
    # Use the current PLR source and generated XNU recipe. Do not invoke the
    # normal BoardArchive constructor, which creates a shared output directory.
    sys.dont_write_bytecode=True
    os.environ.update(PLR_PROJECT_ROOT=str(ROOT),UNIXNU_XNU_ARCH='arm64e',UNIXNU_IOS_VERSION='18.6')
    sys.path.insert(0,str(tree/'scripts'))
    import plr_build
    plr_build.kit=KIT
    build=runpy.run_path(str(ROOT/'port-full74/device/scripts/plr_usblog.py'))['build_log']
    board=plr_build.BoardArchive.__new__(plr_build.BoardArchive)
    board.out=folder
    board.records=[]
    board.objects=[]
    board.includes=[folder,tree/'build/storage-abi/include',tree/'.cache/xnu-work/osfmk',KIT]
    build(board)
    backend=(folder/'PlrUsbBackend.inc').read_text()
    assert backend.count('plr_backlog_append(')==1 and 'plr_backlog_consume(' not in backend
    assert 'loss_notice_owned(' not in backend and 'static char *append_decimal(' in backend
    assert 'soc_usb_buffer_write(' not in backend and 'soc_usb_buffer_drain(' not in backend
    assert {f.name for f in board.objects}=={'Dwc3.o','QcomUsbDmaDomain.o','PlrUsbInspect.o','PlrUsbLog.o'}
    obj=folder/'PlrUsbLog.o'
    assert all(s in obj.read_bytes() for s in (b'QCOM USB LOSS overflow=', b'PLR usbq v1 pending='))
    defs=subprocess.check_output(['nm','-gUj',obj],text=True).splitlines()
    assert '_plr_usb_write' in defs and '_plr_usb_poll_stop' in defs and '_plr_usb_panic' in defs
    print('PASS PLR USB arm64e 4 units, PlrUsbLog.o',obj.stat().st_size,plr_build.sha(obj))


def main():
    if not __debug__:
        raise SystemExit('Tests require Python assertions')
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--objects',action='store_true')
    parser.add_argument('--tsan',action='store_true')
    parser.add_argument('--tree',type=Path,default=TREE)
    opts=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='plr-usb-') as temp:
        folder=Path(temp).resolve()
        fixture(folder, opts.tsan)
        if opts.objects:
            objects(opts.tree.resolve(), folder/'objects')


if __name__=='__main__':
    main()
