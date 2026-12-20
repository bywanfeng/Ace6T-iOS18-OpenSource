#!/usr/bin/env python3
"""Exercise refusal before dependency imports or writes; no firmware needed."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

SOURCE = Path(__file__).resolve().parents[2] / 'd74ap'


def run(root, phase):
    return subprocess.run([sys.executable, '-B', str(root/'tools/d74ap/prepare.py'), phase],
                          capture_output=True, text=True)


def scaffold(root):
    kit = root/'tools/d74ap'
    kit.mkdir(parents=True)
    shutil.copyfile(SOURCE/'prepare.py', kit/'prepare.py')


for rel in ('packages', 'work', 'packages/d74ap', 'work/island'):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        scaffold(root)
        target = root/'sentinel'
        target.mkdir()
        (target/'keep').write_text('unchanged')
        link = root/rel
        link.parent.mkdir(parents=True, exist_ok=True)
        link.symlink_to(target, target_is_directory=True)
        result = run(root, 'images')
        assert result.returncode and 'linked output' in result.stderr, result.stderr
        assert list(target.iterdir()) == [target/'keep']
        assert (target/'keep').read_text() == 'unchanged'

for phase, rel in [('images', 'packages/d74ap'), ('pack', 'work/island/policy.json')]:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        scaffold(root)
        interrupted = root/rel
        interrupted.parent.mkdir(parents=True, exist_ok=True)
        interrupted.write_text('sentinel')
        result = run(root, phase)
        assert result.returncode and 'fresh checkout' in result.stderr, result.stderr
        assert interrupted.read_text() == 'sentinel'

# Dependency installation must also reject a linked ancestor, before cloning.
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    scaffold(root)
    shutil.copyfile(SOURCE/'deps.py', root/'tools/d74ap/deps.py')
    (root/'deps').mkdir()
    (root/'deps/manifest.json').write_text('{"repositories": []}')
    target = root/'sentinel'
    target.mkdir()
    (root/'work').symlink_to(target, target_is_directory=True)
    result = subprocess.run([sys.executable, '-B', str(root/'tools/d74ap/deps.py'), '--apply'],
                            capture_output=True, text=True)
    assert result.returncode and 'linked output' in result.stderr, result.stderr
    assert not list(target.iterdir())

print('PASS linked ancestors and interrupted outputs refused; sentinels preserved')
