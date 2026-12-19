"""Exercise the live reader with synthetic, rotating capture files only."""
from pathlib import Path
import sys
import subprocess as sp
import tempfile
import time

TOOL = Path(__file__).resolve().parents[2] / 'watch-ios-log.py'
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    one, two = root/('a'*16), root/('b'*16)
    one.mkdir()
    two.mkdir()
    log = one/'xnu.log'
    pending = root/'pending'
    pending.write_text(one.name)
    log.write_bytes(b'drop\nkeep\npar')
    dst = root/'filtered'
    cmd = [sys.executable, '-B', str(TOOL), '--out', root, '--color', 'never']
    def wait(target):
        deadline = time.monotonic()+5
        while target not in dst.read_bytes():
            if time.monotonic() >= deadline:
                raise RuntimeError(f'timeout waiting for {target!r}')
            time.sleep(0.03)
    with dst.open('wb') as f:
        child = sp.Popen(cmd + ['-n','2'], stdout=f, stderr=sp.PIPE)
        try:
            wait(b'keep\n')
            with log.open('ab') as out:
                out.write(b'tial\n')
            wait(b'partial\n')
            log.write_bytes(b't\n')
            wait(b'partial\nt\n')
            new = root/'replacement'
            new.write_bytes(b'swapped\nold partial')
            new.replace(log)
            wait(b'swapped\n')
            log = two/'xnu.log'
            log.write_bytes(b'new boot\n')
            pending.write_text(two.name)
            wait(b'new boot\n')
            assert dst.read_bytes() == b'keep\npartial\nt\nswapped\nnew boot\n'
            with log.open('ab') as out:
                for i in range(120):
                    msg = f'FXLOG {i/60:9.3f} wifid[12] scan {i} ' + 'x'*400
                    out.write((msg+'\n').encode())
                    out.flush()
                    time.sleep(1/60)
                out.write(b'FXLOG  3.100 SpringBoard[5] test\nkernel end\n')
            wait(b'kernel end\n')
        finally:
            child.terminate()
            child.wait(timeout=3)
    assert dst.read_bytes().count(b'wifid[12]') == 120
    def replay(*args):
        return sp.check_output(cmd+['--once',*args]).splitlines()
    assert len(replay('--proc','WIFID','--grep','sCAN')) == 120
    assert len(replay('--user')) == 121
    assert len(replay('--proc','wifid,SpringBoard')) == 121
    assert replay('--kernel') == [b'new boot',b'kernel end']
    assert replay('--boot',one.name) == [b'swapped', b'old partial']
    assert replay('-n','0') == []
    pending.unlink()
    assert replay('--kernel') == [b'new boot',b'kernel end']
    print('PASS log replay, filters, split lines, truncation, replacement, pending rotation, 120/120 simulated FXLOG rows')
