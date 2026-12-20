// SPDX-License-Identifier: BSD-2-Clause-Patent
//! PLR110 C.11 only. Verify the static path-selection code and captured
//! file identities. No code from Android is executed.
use std::{
    env, fs,
    path::{Path, PathBuf},
    process::Command,
};
fn verify(file: &Path, sha: &str) {
    let s = Command::new("shasum")
        .args(["-a", "256"])
        .arg(file)
        .output()
        .unwrap();
    assert!(
        sha.len() == 64 && s.status.success() && s.stdout.starts_with(sha.as_bytes()),
        "{file:?}"
    );
}
fn string(data: &[u8], at: usize) -> &str {
    std::str::from_utf8(data[at..].split(|x| *x == 0).next().unwrap()).unwrap()
}
fn insn(bytes: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(bytes[at..at + 4].try_into().unwrap())
}
fn branch(bytes: &[u8], at: usize, op: u32, to: usize) {
    let delta = to as i64 - at as i64;
    assert_eq!(
        insn(bytes, at),
        op | (((delta / 4) as u32) & 0x3ffffff),
        "{at:#x}"
    );
}
fn main() {
    let args: Vec<_> = env::args_os().skip(1).map(PathBuf::from).collect();
    let [stock, route, ctl, sku] = args.as_slice() else {
        panic!("pal-route STOCK AUDIO_ROUTE AUDIO_CTL AUDIO_SKU")
    };
    let read = |base: &Path, file: &str| {
        let table = fs::read_to_string(base.join("SHA256SUMS")).unwrap();
        let digest = table
            .lines()
            .find_map(|line| {
                let (sha, path) = line.split_once("  ")?;
                (path.trim_start_matches("./") == file).then_some(sha)
            })
            .unwrap();
        verify(&base.join(file), digest);
        fs::read_to_string(base.join(file)).unwrap()
    };
    let inputs = read(sku, "inputs.txt");
    let paths = read(sku, "paths.txt");
    let facts = read(ctl, "android.txt");
    assert!(facts
        .lines()
        .any(|x| x == "ro.boot.product.vendor.sku=alor"));
    assert!(read(route, "android.txt").contains("alor-mtp-wcd9378-snd-card"));
    assert!(paths.contains("/proc/audio_config/path: No such file or directory"));
    let lib = |base: &Path, file: &str, sha: &str| {
        let rel = format!("vendor/lib64/{file}");
        assert!(inputs.lines().any(|x| x == format!("{sha}  /{rel}")));
        verify(&base.join(&rel), sha);
        fs::read(base.join(rel)).unwrap()
    };
    let pal = lib(
        route,
        "libar-pal.so",
        "4c9e671c84eb21047da9dc77e47eb853a9255e05defd24100c45ed20fdd617c1",
    );
    let ext = lib(
        stock,
        "libopluspal.so",
        "7a7dac7ef21611276909e567e66a82d967e57e4c95e50db72484556f5285d9cd",
    );
    let audio = lib(
        route,
        "libaudioroute.so",
        "cf544b42c2a72ba360438e2bbc2ce4db3c902af85a7c884847df1a2c74e4ca07",
    );
    for (at, v) in [
        (0x2ec0a, "-"),
        (0x2f588, "snd"),
        (0x2a537, "_"),
        (0x25d96, "ro.boot.product.vendor.sku"),
        (0x2b4b7, "/vendor/etc/audio/sku_"),
        (0x2ce8c, "mixer_paths"),
        (0x21240, "resourcemanager"),
        (0x2e27f, ".xml"),
        (0x290a3, "libopluspal.so"),
    ] {
        assert_eq!(string(&pal, at), v);
    }
    for (at, to) in [
        (0x1b2494, 0x2305d8),
        (0x1b24c0, 0x230f20),
        (0x1b2858, 0x2310a0),
        (0x1b28e8, 0x2310a0),
        (0x1b01a0, 0x2305f0),
        (0x1b0244, 0x2305f0),
        (0x22dcc4, 0x22fcd8),
        (0x22df3c, 0x22fcf0),
    ] {
        branch(&pal, at, 0x94000000, to);
    }
    // Both paths dispatch through mPalIntf, vtable address point + 0x98.
    for (load, call) in [(0x1b2778, 0x1b2794), (0x1b27f4, 0x1b2810)] {
        assert_eq!(
            insn(&pal, load),
            0xf9400000 | ((0x98 / 8) << 10) | (20 << 5) | 8
        );
        assert_eq!(insn(&pal, call), 0xd63f0100);
    }
    let elf =
        PathBuf::from(env::var_os("PLR_CLANG_BIN").expect("source env.sh")).join("llvm-readelf");
    let out = Command::new(elf)
        .args(["-rW"])
        .arg(stock.join("vendor/lib64/libopluspal.so"))
        .output()
        .unwrap();
    assert!(out.status.success());
    assert!(String::from_utf8(out.stdout)
        .unwrap()
        .lines()
        .any(|l| l.starts_with("000000000016c450 ")
            && l.contains("00000000000f2ae4 _ZN12OplusPalIntf14updateFilePath")));
    branch(&ext, 0xf2af8, 0x14000000, 0x167f10);
    branch(&ext, 0x166654, 0x14000000, 0xfdbb8);
    branch(&ext, 0x166644, 0x14000000, 0xfd424);
    for (at, to) in [
        (0xfdc14, 0x167ef8),
        (0xfdc38, 0x16bb40),
        (0xfd47c, 0x168a80),
        (0xfd750, 0x168ab0),
        (0xfd97c, 0x168ab0),
        (0xfda18, 0x168af8),
    ] {
        branch(&ext, at, 0x94000000, to);
    }
    branch(&audio, 0x49e0, 0x94000000, 0x60b8);
    assert_eq!(string(&ext, 0x26957), "/proc/audio_config/path");
    assert_eq!(string(&ext, 0x23dca), "%s%s");
    // Recover the constructor's first root from MOVZ + three MOVKs, not
    // from strings(1). The second root is a 23-byte literal in rodata.
    let mut bits = 0u64;
    for (i, at) in [0x5d65c, 0x5d664, 0x5d66c, 0x5d674].into_iter().enumerate() {
        let w = insn(&ext, at);
        assert_eq!(
            w & 0xffe0001f,
            (if i == 0 { 0xd2800008 } else { 0xf2800008 }) | ((i as u32) << 21)
        );
        bits |= (((w >> 5) & 0xffff) as u64) << (i * 16);
    }
    assert_eq!(&bits.to_le_bytes(), b"/odm/etc");
    assert_eq!(string(&ext, 0x23d42), "/vendor/etc/audio/oplus");
    for name in ["mixer_paths", "resourcemanager"] {
        let o = format!("/odm/etc/{name}.xml");
        let v = format!("/vendor/etc/audio/sku_alor/{name}_alor_mtp_wcd9378.xml");
        for path in [&o, &v] {
            let sha = paths
                .lines()
                .find_map(|line| line.strip_suffix(&format!("  {path}")))
                .unwrap();
            verify(&stock.join(&path[1..]), sha);
        }
        assert!(paths.contains(&format!("absent /vendor/etc/audio/oplus/{name}.xml")));
        println!("base={v}  if OplusPalIntf active and F_OK succeeds -> {o}");
    }
    println!(
        "PASS static C.11 code and snapshot. Runtime library load and stream choice unverified."
    );
}
