#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build PLR110 Turnip Stage 2 (arm64e-apple-ios18.0) into work/full74/addon-stage/.

Adapts UniXNU build-turnip-darwin.py, build-adreno-metal-bridge.py, and
build-adreno-metal-plugin.py without modifying any pinned upstream checkouts:
  - Uses Adreno740/NativeAdrenoABI.h (StatusPage, no SubmitManifest negotiation)
  - Uses work/turnip/mesa (pinned 85fda3b3 + 36 recorded patches)
  - Copies work/turnip/metal2vulkan (pinned 87a869f7) -> work/turnip/metal2vulkan-work
    and applies the 15 recorded patches from work/ios18/AdrenoMetal-bfb49d4/bridge/patches
  - Targets arm64e-apple-ios18.0 with MinimumOSVersion=18.0
  - Runs llvm-objcopy PAC renames, RustPacBoundary.c, rust-pac-rewrite.py, strip -x,
    macho-self-bind-weak-imports.py, and 4 KiB ad-hoc codesign
  - Stages NativeAdrenoMetal.bundle + NativeAdrenoMetal.publish into
    work/full74/addon-stage/addons/ and writes work/full74/addon-stage/turnip-trust.json
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
UNIXNU = ROOT / 'port-full74/UniXNU'
TURNIP_DIR = ROOT / 'work/turnip'
TOOLCHAIN = TURNIP_DIR / 'toolchain'
MESA_SRC = TURNIP_DIR / 'mesa'
M2V_PIN_SRC = TURNIP_DIR / 'metal2vulkan'
M2V_WORK = TURNIP_DIR / 'metal2vulkan-work'
ADRENO_METAL = ROOT / 'work/ios18/AdrenoMetal-bfb49d4'
GOP_SRC = ROOT / 'work/ios18/GopFramebuffer-96c1834'
METAL_PATCH_DIR = ROOT / 'port-full74/device/patches/adrenometal'
METAL_PATCHES = (
    '0001-quartzcore-sites-per-dyld-shared-cache.patch',
    'zz-backboardd-diag-and-no-dup2.patch',
    'plr-d74-a829.patch',
    'plr-icon-cpu.patch',
    'plr-interaction-time.patch',
    'plr-portrait-reflection.patch',
    'plr-async-pipelines.patch',
    'plr-wifi-ui.patch',
)
ADRENO_PM4 = TURNIP_DIR / 'AdrenoPM4'
ABI_DIR = ROOT / 'work/turnip/Adreno740'
STAGE_DIR = ROOT / 'work/full74/addon-stage'
NDK_SHADER_TOOLS = Path.home() / 'Library/Android/sdk/ndk/30.0.16248370/shader-tools/darwin-x86_64'

MESA_PIN = '85fda3b36405bcaea8bffc64aa4f2651dc90770d'
PM4_PIN = '282606b528b2595bc4274ea7490b62b323f35a5f'
TRIPLE_CLANG = 'arm64e-apple-ios18.0'
TRIPLE_RUST = 'arm64e-apple-ios'

BRIDGE_PATCHES = (
    '0001-runtime-phase1-observation.patch',
    '0002-runtime-obs5-correlation-and-fusion.patch',
    '0003-runtime-opt-b1-dynamic-feedback-loop.patch',
    '0004-runtime-obs3-manifest-and-inv-im.patch',
    '0005-runtime-opt-fe-state-dedup.patch',
    '0006-runtime-opt-pf-pass-fusion.patch',
    '0007-runtime-opt-fb-inpass.patch',
    '0008-runtime-m4-6-safety-cpuprof-ic3.patch',
    '0009-runtime-m4-7-cpu-ic3-dontcare.patch',
    '0010-runtime-m4-8-impw-seed-skip-and-over-gpu-gen.patch',
    '0011-runtime-m4-8-obs3-fast-reject.patch',
    '0012-runtime-m6-wired-memory-reclaim.patch',
    '0013-runtime-m49-over-seed-audit-fixes.patch',
    '0014-runtime-m65-compact-descriptor-pool-and-slabs.patch',
    '0096-consumer-worker-start.patch',
)

PAC_RENAMES = {
    '_pthread_create': '_nmb_pac_pthread_create',
    '__tlv_atexit': '_nmb_pac_tlv_atexit',
    '_atexit': '_nmb_pac_atexit',
    '___cxa_atexit': '_nmb_pac_cxa_atexit',
    '__dyld_register_func_for_add_image': '_nmb_pac_dyld_register_func_for_add_image',
    '__Unwind_Backtrace': '_nmb_pac_Unwind_Backtrace',
    '_dlsym': '_nmb_pac_dlsym',
}


def read(cmd):
    return subprocess.check_output([str(c) for c in cmd], text=True).strip()


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def build_env() -> dict:
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(('IR3_', 'FD_MESA_', 'NIR_', 'MESA_SHADER_', 'TU_'))}
    extra_paths = [
        TOOLCHAIN / 'venv/bin',
        TOOLCHAIN / 'bison/bin',
        TOOLCHAIN / 'glslang/bin',
        TOOLCHAIN / 'llvm/bin',
        NDK_SHADER_TOOLS,
        Path.home() / '.cargo/bin',
    ]
    env['PATH'] = ':'.join(str(p) for p in extra_paths if p.is_dir()) + ':' + env.get('PATH', '')
    return env


def check_macho_arm64e(path: Path) -> None:
    hdr = path.read_bytes()[:16]
    magic, cputype, subtype = struct.unpack_from('<III', hdr, 0)
    assert (magic, cputype, subtype & 0xffffff) == (0xfeedfacf, 0x100000c, 2), (
        f'{path}: expected arm64e Mach-O, got {(hex(magic), hex(cputype), subtype & 0xffffff)}'
    )


def sign_4k(path: Path, identifier: str) -> str:
    subprocess.run([
        'codesign', '--force', '--sign', '-', '--pagesize', '4096',
        '--identifier', identifier, str(path),
    ], check=True)
    subprocess.run(['codesign', '--verify', '--strict', str(path)], check=True)
    detail = subprocess.run(
        ['codesign', '--display', '--verbose=4', str(path)],
        capture_output=True, text=True, check=True,
    ).stderr
    m = re.search(r'^CDHash=([0-9a-f]{40})$', detail, re.M)
    assert m, f'{path}: missing CDHash in codesign output:\n{detail}'
    assert re.search(r'^Page size=4096$', detail, re.M), f'{path}: signature page size != 4096'
    return m.group(1)


def build_turnip(env: dict, sdk: str, reuse: bool) -> tuple[Path, dict]:
    assert read(['git', '-C', ABI_DIR, 'rev-parse', 'HEAD']) == '18384cb4f5ed73538c05c16ee5e66b8015f39028', 'Adreno740 pin mismatch'
    assert read(['git', '-C', MESA_SRC, 'rev-parse', 'HEAD']) == MESA_PIN, 'Mesa pin mismatch'
    out = TURNIP_DIR / 'build-ios18/mesa-plr110'
    lib = out / 'src/freedreno/vulkan/libvulkan_freedreno.dylib'
    profile_path = out / 'builtin-build-profile.json'

    find = lambda tool: read(['xcrun', '--sdk', 'iphoneos', '--find', tool])
    flags = ['-target', TRIPLE_CLANG, '-isysroot', sdk, '-fstack-protector-strong']
    cross = TURNIP_DIR / 'build-ios18/mesa-tu-ios18.cross'
    cross.parent.mkdir(parents=True, exist_ok=True)
    cross.write_text(
        '[binaries]\n'
        f'c = {find("clang")!r}\n'
        f'cpp = {find("clang++")!r}\n'
        f'objc = {find("clang")!r}\n'
        f'ar = {find("ar")!r}\n'
        f'strip = {find("strip")!r}\n'
        "pkg-config = '/usr/bin/false'\n"
        "[host_machine]\n"
        "system = 'darwin'\n"
        "cpu_family = 'aarch64'\n"
        "cpu = 'arm64'\n"
        "endian = 'little'\n"
        "[properties]\n"
        "needs_exe_wrapper = true\n"
        "[built-in options]\n"
        + ''.join(f'{k} = {flags!r}\n' for k in (
            'c_args', 'cpp_args', 'objc_args', 'c_link_args', 'cpp_link_args', 'objc_link_args'
        ))
    )

    options = [
        '-Dgallium-drivers=', '-Dvulkan-drivers=freedreno', '-Dfreedreno-kmds=darwin',
        '-Dtu-darwin-abi-dir=' + str(ABI_DIR), '-Dplatforms=macos', '-Dglx=disabled',
        '-Degl=disabled', '-Dgbm=disabled', '-Dopengl=false', '-Dgles1=disabled',
        '-Dgles2=disabled', '-Dllvm=disabled', '-Dshared-glapi=disabled',
        '-Dxmlconfig=disabled', '-Dshader-cache=enabled', '-Dtools=',
        '-Dbuild-tests=false', '-Dvideo-codecs=', '-Dvulkan-layers=',
        '-Dlibunwind=disabled', '-Dlmsensors=disabled', '-Dvalgrind=disabled',
        '-Dexpat=disabled', '-Dzstd=disabled', '-Dbuildtype=release', '-Db_ndebug=true',
    ]
    source_diff = subprocess.check_output(['git', '-C', str(MESA_SRC), 'diff', 'HEAD', '--binary'])
    untracked = subprocess.check_output(
        ['git', '-C', str(MESA_SRC), 'ls-files', '--others', '--exclude-standard', '-z']
    ).split(b'\0')
    source_extras = {
        name.decode(): sha256(MESA_SRC / name.decode())
        for name in untracked if name and (MESA_SRC / name.decode()).is_file()
    }
    darwin = Path("src/freedreno/vulkan/tu_knl_darwin.cc")
    src = (MESA_SRC / darwin).read_text()
    anchor = "      device->dev_id.gpu_id = 740;"
    assert src.count(anchor) == 1 and '0x44030a20' not in src, 'recheck Mesa chip table'
    src = src.replace(anchor, anchor + """
   else if (info->chip_id == 0x44030a20)
      device->dev_id.gpu_id = 829;""")
    profile = dict(
        darwin_sha256=hashlib.sha256(src.encode()).hexdigest(),
        mesa_revision=MESA_PIN,
        target='ios18',
        source_diff_sha256=hashlib.sha256(source_diff).hexdigest(),
        extra_sources=source_extras,
        compiler=read([find('clang++'), '--version']),
        options=options,
        abi_header_sha256=sha256(ABI_DIR / 'NativeAdrenoABI.h'),
    )
    source_id = hashlib.sha256(
        json.dumps(profile, sort_keys=True, separators=(',', ':')).encode()
    ).hexdigest()
    build_id = hashlib.sha256(
        json.dumps(dict(
            mesa_revision=MESA_PIN,
            source_diff_sha256=profile['source_diff_sha256'],
            darwin_sha256=profile['darwin_sha256'],
            extra_sources=source_extras,
        ), sort_keys=True).encode()
    ).hexdigest()[:40]
    if reuse and lib.is_file() and profile_path.is_file():
        cached = json.loads(profile_path.read_text())
        if (cached.get("source_id") == source_id and cached.get("lib_sha256") == sha256(lib)
                and " T _vk_icdGetInstanceProcAddr" in read(["nm", "-gU", lib])):
            print(f"REUSE Turnip: {lib}")
            return lib, cached

    # Keep Meson's source path stable while replacing only the generated copy.
    stage = out.parent / "mesa-plr110-src"
    if stage.is_dir():
        shutil.rmtree(stage)
    shutil.copytree(MESA_SRC, stage, symlinks=True, ignore=shutil.ignore_patterns(".git", "__pycache__"))
    (stage / darwin).write_text(src)
    options += [
        '-Dtu-builtin-source-id=' + source_id,
        '-Dtu-builtin-pack-header=',
        '-Dtu-build-id=' + build_id,
    ]
    out.mkdir(parents=True, exist_ok=True)
    profile_obj = dict(source_id=source_id, profile=profile, embedded_pack_sha256=None, builtin_pack_required=False)

    meson_env = dict(env, CC=find('clang'), CXX=find('clang++'), CFLAGS='', CXXFLAGS='', CPPFLAGS='', LDFLAGS='')
    meson_bin = str(TOOLCHAIN / 'venv/bin/meson')
    ninja_bin = str(TOOLCHAIN / 'venv/bin/ninja')
    cfg_log = TURNIP_DIR / 'build-ios18/mesa-configure.log'
    if (out / 'build.ninja').exists():
        cmd = [meson_bin, 'setup', '--reconfigure', '--clearcache', str(out), str(stage),
               '--wrap-mode=nodownload', '--cross-file', str(cross), *options]
    else:
        cmd = [meson_bin, 'setup', str(out), str(stage),
               '--wrap-mode=nodownload', '--cross-file', str(cross), *options]
    print('Configuring Turnip (arm64e-apple-ios18.0)...')
    with cfg_log.open('w') as f:
        r = subprocess.run(cmd, env=meson_env, stdout=f, stderr=subprocess.STDOUT)
    if r.returncode:
        raise SystemExit('Turnip configure failed:\n' + '\n'.join(cfg_log.read_text().splitlines()[-30:]))

    bld_log = TURNIP_DIR / 'build-ios18/mesa-build.log'
    print('Building Turnip with ninja -j6...')
    with bld_log.open('w') as f:
        r = subprocess.run([ninja_bin, '-C', str(out), '-j6'], env=meson_env, stdout=f, stderr=subprocess.STDOUT)
    if r.returncode:
        lines = [l for l in bld_log.read_text().splitlines() if ': error:' in l or 'fatal error:' in l or l.startswith('FAILED:')]
        raise SystemExit('Turnip build failed:\n' + '\n'.join(lines[-40:] or bld_log.read_text().splitlines()[-40:]))

    assert lib.is_file(), f'missing {lib}'
    syms = subprocess.check_output(['nm', '-gU', str(lib)], text=True)
    assert ' T _vk_icdGetInstanceProcAddr' in syms, 'Turnip missing vk_icdGetInstanceProcAddr'
    print(f'PASS Turnip: {lib} ({lib.stat().st_size} B)')
    profile_obj['lib_sha256'] = sha256(lib)
    profile_path.write_text(json.dumps(profile_obj, indent=2) + '\n')
    return lib, profile_obj


def prepare_m2v_work(m2v_pin: str) -> str:
    patch_dir = ADRENO_METAL / 'bridge/patches'
    patches = [patch_dir / name for name in BRIDGE_PATCHES]
    for p in patches:
        assert p.is_file(), f'missing bridge patch: {p}'

    assert read(['git', '-C', M2V_PIN_SRC, 'rev-parse', 'HEAD']) == m2v_pin, 'metal2vulkan pin mismatch'
    assert not read(['git', '-C', M2V_PIN_SRC, 'status', '--porcelain']), 'metal2vulkan pin checkout is dirty'

    if not M2V_WORK.is_dir():
        print('Cloning clean local copy work/turnip/metal2vulkan-work...')
        subprocess.run(['git', 'clone', '--no-hardlinks', str(M2V_PIN_SRC), str(M2V_WORK)], check=True)
        subprocess.run(['git', '-C', str(M2V_WORK), 'checkout', '--detach', m2v_pin], check=True)
    assert read(['git', '-C', M2V_WORK, 'rev-parse', 'HEAD']) == m2v_pin, 'metal2vulkan-work HEAD mismatch'

    def tree_after(steps):
        idx = TURNIP_DIR / 'build-bridge-ios18/.git-index'
        idx.parent.mkdir(parents=True, exist_ok=True)
        idx.unlink(missing_ok=True)
        genv = dict(os.environ, GIT_INDEX_FILE=str(idx))
        subprocess.run(['git', '-C', str(M2V_WORK), 'read-tree', 'HEAD'], env=genv, check=True)
        for step in steps:
            subprocess.run(['git', '-C', str(M2V_WORK), *step], env=genv, check=True)
        tree = subprocess.check_output(['git', '-C', str(M2V_WORK), 'write-tree'], env=genv, text=True).strip()
        idx.unlink(missing_ok=True)
        return tree

    states = [tree_after([['apply', '--cached', str(p)] for p in patches[:i]]) for i in range(len(patches) + 1)]
    current = tree_after([['add', '-A']])
    if current not in states:
        raise SystemExit('metal2vulkan-work differs from pinned HEAD plus bridge patch prefix')
    start_idx = states.index(current)
    for p in patches[start_idx:]:
        print(f'Applying bridge patch {p.name}...')
        subprocess.run(['git', '-C', str(M2V_WORK), 'apply', str(p)], check=True)
    final_tree = tree_after([['add', '-A']])
    assert final_tree == states[-1], 'metal2vulkan-work patch result mismatch'
    subprocess.run([
        sys.executable, str(UNIXNU / 'scripts/check-metal-runtime-interface.py'),
        '--source', str(M2V_WORK), '--bridge', str(ADRENO_METAL / 'bridge'),
    ], check=True)
    return final_tree


def build_bridge(env: dict, m2v_pin: str, reuse: bool) -> tuple[Path, dict]:
    state_tree = prepare_m2v_work(m2v_pin)
    out = TURNIP_DIR / 'build-bridge-ios18'
    out.mkdir(parents=True, exist_ok=True)
    final = out / 'libadreno_metal_bridge.a'
    meta_path = out / 'libadreno_metal_bridge.a.json'

    llvm_as = TOOLCHAIN / 'llvm/bin/llvm-as'
    assert llvm_as.is_file(), f'missing {llvm_as}'
    assert re.search(r'LLVM version (?:2[1-9]|[3-9]\d)\.', read([llvm_as, '--version'])), 'need LLVM >= 21'

    fixtures = {
        'runtime_examples': M2V_WORK / 'crates/metal2vulkan-validation/fixtures/public/examples/runtime_examples.ll',
        'function_constant': M2V_WORK / 'crates/metal2vulkan-validation/fixtures/public/kernel_function_constant_gate_fold.ll',
        'scanout': ADRENO_METAL / 'shaders/scanout_convert.ll',
        'ycbcr': ADRENO_METAL / 'shaders/ycbcr_convert.ll',
    }
    airs = {}
    for key, src in fixtures.items():
        dst = out / (key + '.air')
        subprocess.run([str(llvm_as), str(src), '-o', str(dst)], check=True)
        airs[key] = dst

    manifest = out / 'Cargo.toml'
    manifest.write_text('\n'.join([
        '[package]',
        'name = "adreno-metal-bridge"',
        'version = "0.1.0"',
        'edition = "2024"',
        'rust-version = "1.98"',
        '[workspace]',
        '[lib]',
        'crate-type = ["staticlib"]',
        'path = ' + json.dumps(str(ADRENO_METAL / 'bridge/NativeMetalBridge.rs')),
        '[dependencies]',
        'metal2vulkan = { path = ' + json.dumps(str(M2V_WORK / 'crates/metal2vulkan')) + ', features = ["ash"] }',
        'metal2vulkan-runtime = { path = ' + json.dumps(str(M2V_WORK / 'crates/metal2vulkan-runtime')) + ' }',
        'libc = "0.2"',
        'sha2 = { version = "0.10", features = ["asm"] }',
        '[profile.release]',
        'panic = "unwind"',
        'debug = 1',
        'lto = "fat"',
        'codegen-units = 1',
        '',
    ]))

    runtime_id = hashlib.sha256((m2v_pin + '\n' + state_tree).encode()).hexdigest()[:32]
    component_id = read(['git', '-C', ADRENO_METAL, 'rev-parse', 'HEAD'])
    identity = dict(
        target='ios18',
        translator=m2v_pin,
        source_tree=state_tree,
        component=component_id,
        runtime=runtime_id,
        manifest=hashlib.sha256(
            manifest.read_text().replace(str(M2V_WORK), '<translator>').replace(str(ADRENO_METAL), '<adreno>').encode()
        ).hexdigest(),
        inputs={
            **{f'bridge/{p.name}': sha256(p) for p in sorted((ADRENO_METAL / 'bridge').glob('*.rs'))},
            **{k: sha256(p) for k, p in fixtures.items()},
        },
    )

    if reuse and final.is_file() and meta_path.is_file():
        rec = json.loads(meta_path.read_text())
        if rec.get('identity') == identity and rec.get('sha256') == sha256(final):
            print(f'REUSE Bridge: {final} ({final.stat().st_size} B)')
            return final, identity

    cargo_path = shutil.which('cargo', path=env['PATH']) or str(Path.home() / '.cargo/bin/cargo')
    target_dir = TURNIP_DIR / 'm2v-target'
    cenv = dict(
        env,
        NMB_COMPONENT_ID=component_id,
        NMB_RUNTIME_ID=runtime_id,
        NMB_FIXTURE_AIR=str(airs['runtime_examples']),
        NMB_FC_AIR=str(airs['function_constant']),
        NMB_SCANOUT_AIR=str(airs['scanout']),
        NMB_YCBCR_AIR=str(airs['ycbcr']),
        IPHONEOS_DEPLOYMENT_TARGET='18.0',
        RUSTC_BOOTSTRAP='1',
    )
    cargo_cmd = [
        cargo_path, '+1.98.0', '-Z', 'build-std=std,panic_unwind',
        'build', '--release', '--manifest-path', str(manifest),
        '--target', TRIPLE_RUST, '--target-dir', str(target_dir),
    ]
    log = out / 'build-ios18.log'
    print('Building metal2vulkan Rust bridge (arm64e-apple-ios, +1.98.0, fat LTO)...')
    with log.open('w') as f:
        r = subprocess.run(cargo_cmd, env=cenv, stdout=f, stderr=subprocess.STDOUT, timeout=7200)
    if r.returncode:
        raise SystemExit('Metal bridge build failed:\n' + log.read_text()[-6000:])

    built = target_dir / TRIPLE_RUST / 'release/libadreno_metal_bridge.a'
    assert built.is_file(), f'missing {built}'
    shutil.copyfile(built, final)
    digest = sha256(final)
    meta_path.write_text(json.dumps(dict(identity=identity, sha256=digest), indent=2) + '\n')
    print(f'PASS Bridge: {final} ({final.stat().st_size} B), runtime={runtime_id}')
    return final, identity


def generate_smoke_header(env: dict, smoke_dir: Path) -> None:
    smoke_dir.mkdir(parents=True, exist_ok=True)
    lines = [
        '// Generated by build-plr-turnip.py from AdrenoMetal-bfb49d4/shaders; do not edit.',
        '#pragma once',
        '#include <stdint.h>',
    ]
    for source in sorted((ADRENO_METAL / 'shaders').glob('smoke_*')):
        spv = smoke_dir / (source.name + '.spv')
        subprocess.run([
            'glslangValidator', '-V', '--target-env', 'vulkan1.1',
            '-o', str(spv), str(source),
        ], env=env, check=True)
        data = spv.read_bytes()
        assert len(data) >= 20 and len(data) % 4 == 0, f'bad SPIR-V size for {source}'
        assert struct.unpack_from('<I', data, 0)[0] == 0x07230203, f'bad SPIR-V magic for {source}'
        words = struct.unpack(f'<{len(data) // 4}I', data)
        name = 'kSpv_' + source.name.replace('.', '_')
        lines.append(f'static const uint32_t {name}[] = {{')
        for i in range(0, len(words), 8):
            lines.append('    ' + ', '.join(f'0x{w:08x}' for w in words[i:i + 8]) + ',')
        lines.append('};')
    (smoke_dir / 'NativeTurnipShaders.h').write_text('\n'.join(lines) + '\n')


def build_plugin(env: dict, sdk: str, turnip_src: Path, turnip_profile: dict, bridge_lib: Path, bridge_id: dict) -> dict:
    assert read(['git', '-C', ADRENO_PM4, 'rev-parse', 'HEAD']) == PM4_PIN, 'AdrenoPM4 pin mismatch'
    out = TURNIP_DIR / 'build-plugin-ios18'
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    bundle = out / 'NativeAdrenoMetal.bundle'
    bundle.mkdir(parents=True)

    stage_root = out / 'src-stage'
    metal_src = stage_root / 'AdrenoMetal'
    gop_src = stage_root / 'GopFramebuffer'
    shutil.copytree(ADRENO_METAL, metal_src, ignore=shutil.ignore_patterns('.git', 'tools'))
    gop_src.mkdir(parents=True)
    for hdr in ('NativeGOPWire.h', 'NativeHalfCodes.h'):
        shutil.copyfile(GOP_SRC / hdr, gop_src / hdr)
    for p in METAL_PATCHES:
        subprocess.run(
            ['patch', '-p1', '--batch', '--fuzz=0', '-i', str(METAL_PATCH_DIR / p)],
            cwd=metal_src, stdin=subprocess.DEVNULL, check=True,
        )

    smoke_dir = out / 'turnip-smoke'
    generate_smoke_header(env, smoke_dir)

    source_hash = hashlib.sha256()
    for path in sorted(metal_src.rglob('*')):
        if (path.is_file() and '.git' not in path.parts
                and path.relative_to(metal_src).parts[0] != 'tools'
                and path.suffix in ('.h', '.mm', '.cpp', '.rs', '.patch')):
            source_hash.update(str(path.relative_to(metal_src)).encode())
            source_hash.update(path.read_bytes())
    metal_build_id = source_hash.hexdigest()

    uuid_text = read(['xcrun', 'dwarfdump', '--uuid', turnip_src])
    m_uuid = re.search(r'UUID:\s+([0-9a-fA-F-]{36})', uuid_text)
    assert m_uuid, f'no Mach-O UUID in {turnip_src}'
    turnip_uuid = m_uuid.group(1).replace('-', '').lower()

    build_meta = dict(
        metal_source_sha256=metal_build_id,
        target='ios18',
        component=bridge_id['component'],
        bridge_component=bridge_id['component'],
        runtime=bridge_id['runtime'],
        turnip=turnip_profile,
        turnip_uuid=turnip_uuid,
        cache_build=bridge_id['runtime'] + '-' + turnip_uuid,
    )
    (bundle / 'gpu-build.json').write_text(json.dumps(build_meta, indent=2) + '\n')

    base = [
        'xcrun', 'clang', '-target', TRIPLE_CLANG, '-isysroot', sdk,
        '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-fstack-protector-strong',
        '-DNATIVE_METAL_BUILD_ID="' + metal_build_id + '"',
    ]

    objcopy = TOOLCHAIN / 'llvm/bin/llvm-objcopy'
    pac_bridge = out / 'libadreno_metal_bridge_pac.a'
    subprocess.run([
        str(objcopy), *[f'--redefine-sym={a}={b}' for a, b in PAC_RENAMES.items()],
        str(bridge_lib), str(pac_bridge),
    ], check=True)

    vk_inc = MESA_SRC / 'include'
    boundary = out / 'RustPacBoundary.o'
    subprocess.run([
        *base, '-std=c11', '-I', str(vk_inc),
        '-c', str(metal_src / 'bridge/RustPacBoundary.c'), '-o', str(boundary),
    ], env=env, check=True)

    pm4 = out / 'AdrenoPM4.o'
    subprocess.run([
        *base, '-std=c11', '-c', str(ADRENO_PM4 / 'AdrenoPM4.c'), '-o', str(pm4),
    ], env=env, check=True)

    exe = bundle / 'NativeAdrenoMetal'
    map_file = out / 'NativeAdrenoMetal.map'
    print('Linking NativeAdrenoMetal (arm64e-apple-ios18.0)...')
    subprocess.run([
        'xcrun', 'clang++', *base[2:], '-std=c++17', '-fobjc-arc', '-Wno-deprecated-declarations', '-bundle',
        '-I', str(ABI_DIR), '-I', str(ADRENO_PM4), '-I', str(vk_inc), '-I', str(smoke_dir),
        '-x', 'objective-c++',
        str(metal_src / 'NativeAdrenoMetalPlugin.mm'),
        str(metal_src / 'NativeBridgeMetalFrontend.mm'),
        '-x', 'none', str(pm4), str(pac_bridge), str(boundary),
        '-Wl,-map,' + str(map_file), '-Wl,-dead_strip',
        '-lobjc', '-framework', 'Foundation', '-framework', 'Metal', '-framework', 'IOSurface',
        '-o', str(exe),
    ], env=env, check=True)

    subprocess.run([
        sys.executable, str(UNIXNU / 'scripts/rust-pac-rewrite.py'),
        str(exe), str(map_file), 'libadreno_metal_bridge_pac.a',
    ], env=env, check=True)
    subprocess.run(['strip', '-x', str(exe)], check=True)

    # Remove any linker-emitted dSYM inside bundle BEFORE signing
    for dsym in bundle.glob('*.dSYM'):
        shutil.rmtree(dsym)

    turnip_dst = bundle / 'libvulkan_freedreno.dylib'
    shutil.copyfile(turnip_src, turnip_dst)
    turnip_dst.chmod(0o755)
    subprocess.run(['strip', '-x', str(turnip_dst)], check=True)
    subprocess.run([
        sys.executable, str(UNIXNU / 'scripts/macho-self-bind-weak-imports.py'), str(turnip_dst),
    ], check=True)

    (bundle / 'Info.plist').write_bytes(plistlib.dumps(dict(
        CFBundleIdentifier='org.blu-sharky.NativeAdrenoMetal',
        CFBundleExecutable='NativeAdrenoMetal',
        CFBundlePackageType='BNDL',
        CFBundleVersion='1',
        CFBundleShortVersionString='1',
        NSPrincipalClass='NativeAdrenoMetalDevice',
        MinimumOSVersion='18.0',
    ), fmt=plistlib.FMT_XML))

    turnip_cdhash = sign_4k(turnip_dst, 'org.blu-sharky.turnip')
    plugin_cdhash = sign_4k(bundle, 'org.blu-sharky.NativeAdrenoMetal')
    check_macho_arm64e(turnip_dst)
    check_macho_arm64e(exe)

    stage_addons = STAGE_DIR / 'addons'
    stage_addons.mkdir(parents=True, exist_ok=True)
    stage_bundle = stage_addons / 'NativeAdrenoMetal.bundle'
    if stage_bundle.exists():
        shutil.rmtree(stage_bundle)
    shutil.copytree(bundle, stage_bundle)
    subprocess.run(['codesign', '--verify', '--strict', str(stage_bundle)], check=True)
    (stage_addons / 'NativeAdrenoMetal.publish').write_text('1\n')

    trust = {
        'target': 'ios18',
        'triple': TRIPLE_CLANG,
        'minimum_os_version': '18.0',
        'cdhashes': {
            'NativeAdrenoMetal': plugin_cdhash,
            'libvulkan_freedreno.dylib': turnip_cdhash,
        },
        'sizes': {
            'NativeAdrenoMetal': exe.stat().st_size,
            'libvulkan_freedreno.dylib': turnip_dst.stat().st_size,
        },
        'turnip_uuid': turnip_uuid,
        'runtime_id': bridge_id['runtime'],
    }
    trust_path = STAGE_DIR / 'turnip-trust.json'
    trust_path.write_text(json.dumps(trust, indent=2) + '\n')
    print(
        f'PASS NativeAdrenoMetal.bundle staged -> {stage_bundle}\n'
        f'  NativeAdrenoMetal:          {exe.stat().st_size} B, CDHash={plugin_cdhash}\n'
        f'  libvulkan_freedreno.dylib:  {turnip_dst.stat().st_size} B, CDHash={turnip_cdhash}'
    )
    return trust


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reuse-turnip', action='store_true')
    parser.add_argument('--reuse-bridge', action='store_true')
    args = parser.parse_args()

    env = build_env()
    sdk = read(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'])
    m2v_pin = json.loads((UNIXNU / 'scripts/data/gpu-metal-vulkan-inputs.json').read_text())['translator']['commit']
    print(f'Using SDK: {sdk} | target: {TRIPLE_CLANG}')

    turnip_src, turnip_profile = build_turnip(env, sdk, args.reuse_turnip)
    bridge_lib, bridge_id = build_bridge(env, m2v_pin, args.reuse_bridge)
    build_plugin(env, sdk, turnip_src, turnip_profile, bridge_lib, bridge_id)
    return 0


if __name__ == '__main__':
    sys.exit(main())
