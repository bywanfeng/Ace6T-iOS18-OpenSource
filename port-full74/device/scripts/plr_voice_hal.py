# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Opt-in original D74 voice plugin for the isolated HAL mount, never re-signed."""
import hashlib
import os
from pathlib import Path
import plistlib
import subprocess
import tempfile

PREFIX = 'audio/BasebandVoice.driver/'
EXECUTABLE = PREFIX + 'BasebandVoice'
FINGERPRINTS = {
    EXECUTABLE: 'af184f553240e4f48a5ad11863e87a236b1268f06b2bc6f451a5c7e53569d95f',
    PREFIX + 'Info.plist': 'ac85ec4640cedb2b7a517b776d6bb12887d3e4d1b991ec5f3f9ece3fea428494',
    PREFIX + '_CodeSignature/CodeResources': '3c727b0f043e463c0227db49cef54c5567715986d08a46c98923c9bb73585e5a',
}


def check(files):
    voice = {k: v for k, v in files.items() if k.startswith(PREFIX)}
    if not voice:
        return False
    if set(voice) != set(FINGERPRINTS):
        raise ValueError('unexpected BasebandVoice bundle layout')
    for key, digest in FINGERPRINTS.items():
        if hashlib.sha256(voice[key]).hexdigest() != digest:
            raise ValueError('BasebandVoice bundle does not match D74AP 22G100')
    info = plistlib.loads(voice[PREFIX+'Info.plist'])
    if (info['CFBundleExecutable'], info['CFBundleIdentifier']) != (
            'BasebandVoice', 'com.apple.WirelessIPC.audio.BasebandVoice'):
        raise ValueError('unexpected voice driver')
    return True


def collect(root):
    from plr_apfs_ro import APFSVolume
    volume = APFSVolume(str(root / 'packages/d74ap/ipsw/22G100/OS.raw.dmg'))
    files = {}
    try:
        for key in FINGERPRINTS:
            node = volume.lookup('/System/Library/Audio/Plug-Ins/HAL/' + key[len('audio/'):])
            if not node or node[1] != 8:
                raise ValueError('missing original D74AP voice driver')
            files[key] = volume.read_file(node[0])
    finally:
        volume.close()
    check(files)
    return files


def extend(root, entries):
    selected = os.environ.get('PLR_VOICE_HAL', '0')
    if selected not in ('0', '1'):
        raise ValueError('PLR_VOICE_HAL must be 0 or 1')
    staged = {k for k, mode, data in entries if k.startswith('audio/')}
    if not staged and selected == '0':
        return
    if 'audio/Ace6tAudio.driver/Ace6tAudio' not in staged or any(
            not k.startswith('audio/Ace6tAudio.driver/') for k in staged):
        raise ValueError('unexpected staged HAL, including stale optional plugins')
    if selected == '1':
        files = collect(root)
        verify_original(files)
        for name, blob in files.items():
            entries.append((name, 0o755 if name == EXECUTABLE else 0o644, blob))


def verify_original(files):
    """Check exact source files, CodeDirectory identity and the full resource seal."""
    if not check(files):
        raise ValueError('missing original D74 voice plugin')
    with tempfile.TemporaryDirectory() as directory:
        for key in FINGERPRINTS:
            path = Path(directory) / key
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(files[key])
        exe = Path(directory) / EXECUTABLE
        exe.chmod(0o755)
        cmd = ['codesign', '--display', '--verbose=4', exe.parent]
        info = subprocess.run(cmd, capture_output=True, text=True, check=True)
        if 'CDHash=' + CDHASH not in info.stderr.splitlines():
            raise ValueError('unexpected D74 voice CodeDirectory')
        subprocess.run(['codesign', '--verify', '--strict', exe.parent], check=True)


CDHASH = 'acfc9b097b02b8292ba307d2efbbd96900712d38'
