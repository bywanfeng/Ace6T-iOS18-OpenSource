// SPDX-License-Identifier: BSD-2-Clause-Patent
// Run from the checkout after 'source env.sh'. rustc --edition=2021 dma.rs
// Optional argument is a source overlay. No firmware, device or kernel writes.
use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

struct Scratch(PathBuf);
impl Drop for Scratch {
    fn drop(&mut self) {
        if let Err(e) = fs::remove_dir_all(&self.0) {
            eprintln!("scratch cleanup failed {e}");
        }
    }
}

fn pin(paths: &[PathBuf], expected: &str) {
    let mut hash = Command::new("shasum")
        .args(["-a", "256"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .expect("shasum");
    for path in paths {
        let bytes = fs::read(path).unwrap_or_else(|e| panic!("{} {e}", path.display()));
        hash.stdin.as_mut().unwrap().write_all(&bytes).unwrap();
    }
    let out = hash.wait_with_output().unwrap();
    assert!(out.status.success());
    assert_eq!(
        String::from_utf8(out.stdout)
            .unwrap()
            .split_whitespace()
            .next(),
        Some(expected)
    );
}

fn cells(part: &str, field: &str) -> Vec<u32> {
    part.split_once(field)
        .unwrap()
        .1
        .split_once(">;")
        .unwrap()
        .0
        .split_whitespace()
        .map(|s| u32::from_str_radix(s.trim_start_matches("0x"), 16).unwrap())
        .collect()
}

fn check_dt(dt: &Path) -> Vec<String> {
    pin(
        &[dt.to_path_buf()],
        "0d43f123c5a81bd45ce327512caea994635daa6cc6bea59f0e534d1ba57b412b",
    );
    let text = fs::read_to_string(dt).unwrap();
    let smmu = text
        .split_once("apps_smmu: apps-smmu@15000000 {")
        .unwrap()
        .1
        .split_once("};")
        .unwrap()
        .0;
    assert_eq!(cells(smmu, "reg = <"), [0, 0x15000000, 0, 0x100000]);
    assert_eq!(cells(smmu, "#global-interrupts = <"), [1]);
    assert!(!smmu.contains("#pmu-interrupts"));
    let irq = cells(smmu, "\tinterrupts = <");
    assert_eq!(&irq[0..3], &[0, 0x41, 4]);
    assert_eq!(irq.len(), 113 * 3);
    let mut intids = std::collections::BTreeSet::new();
    for line in irq.chunks_exact(3) {
        assert!(line[0] == 0 && line[2] == 4 && line[1] < 988 && intids.insert(line[1] + 32));
    }
    let rules = cells(smmu, "qcom,actlr = <");
    assert_eq!(rules.len() % 3, 0);
    let sid = [
        0x1004, 0x1084, 0x1044, 0x1064, 0x1001, 0x1081, 0x1041, 0x1061,
    ];
    for rule in rules.chunks_exact(3) {
        assert!(sid.iter().all(|id| (id ^ rule[0]) & !rule[1] != 0));
    }
    let tbu = text.split_once("lpass_qtb: lpass_qtb@7b3000 {").unwrap().1;
    assert_eq!(cells(tbu, "qcom,stream-id-range = <"), [0x1000, 0x400]);
    assert_eq!(cells(tbu, "qcom,iova-width = <"), [32]);
    let (before, after) = text
        .split_once("qcom,glink-channels = \"fastrpcglink-apps-dsp\";")
        .unwrap();
    assert!(before[before.len() - 256..].contains("qcom,vmids = <0x16 0x25>;"));
    let rpc = after.split_once("compute-cb@2 {").unwrap().1;
    let pcm = text
        .split_once("msm_audio_ion: qcom,msm-audio-ion {")
        .unwrap()
        .1;
    for (node, expected) in [(rpc, &sid[..4]), (pcm, &sid[4..])] {
        let v = cells(node, "iommus = <");
        assert_eq!(v.len(), 6);
        assert_eq!([v[0], v[3]], [0x23, 0x23]);
        assert!(v[2].is_power_of_two() && v[5].is_power_of_two());
        assert_eq!([v[1], v[1] | v[2], v[4], v[4] | v[5]], expected);
    }
    println!(
        "PASS pinned C.11 APPS SMMU DT interrupts={} ACTLR rules={} audio matches=0 LPASS IOVA=32",
        intids.len(),
        rules.len() / 3
    );
    irq.chunks_exact(3)
        .skip(1)
        .map(|line| (line[1] + 32).to_string())
        .collect()
}

fn run(cmd: &mut Command) {
    let result = cmd.status().unwrap_or_else(|e| panic!("{cmd:?} {e}"));
    assert!(result.success(), "{cmd:?} failed with {result}");
}

fn main() {
    let root = std::env::current_dir().unwrap();
    let mut args = std::env::args_os().skip(1);
    let src = args
        .next()
        .map(|arg| fs::canonicalize(arg).unwrap())
        .unwrap_or_else(|| root.clone());
    assert!(args.next().is_none(), "usage dma [overlay]");
    let irq = check_dt(&root.join("device/live.dts"));
    let pinned = root.join("work/board/pinned");
    let smmu = pinned.join("ArmSmmu4K");
    let ace = pinned.join("UniXNU-ace6t/package");
    let mut files = Vec::new();
    for suffix in ["", "Context", "Audit", "Program", "Streams", "TableMemory"] {
        for ext in ["c", "h"] {
            files.push(smmu.join(format!("ArmSmmu4K{suffix}.{ext}")));
        }
    }
    pin(
        &files,
        "a5407fd85f6507df332c8f8ee209b7eac23809c76b58f085f929e3a40609251b",
    );
    for (file, digest) in [
        (
            "Sm8750Scm.c",
            "c0188ae732cab409f9c9ede33e8017f93dbef0f33e958f9c618e041649f776b3",
        ),
        (
            "Sm8750Scm.h",
            "60e870c543612b5137a8c8ea60dbc4c9fa92e200926576ea54f00e2e172dc92d",
        ),
        (
            "ArmSmmu4KMmio.c",
            "439e6b50a3431c607611aa3b9af1f4f548e53b2fa1c452645a458c0606f7df38",
        ),
        (
            "ArmSmmu4KMmio.h",
            "face552cf67de969e8e741c0195496949f2c62b418d973e4d71a02f18ab83109",
        ),
    ] {
        let dir = if file.starts_with("Arm") { &smmu } else { &ace };
        pin(&[dir.join(file)], digest);
    }
    files.retain(|p| p.extension().is_some_and(|ext| ext == "c"));
    files.push(ace.join("Sm8750Scm.c"));
    let tmp = std::env::temp_dir().join(format!("r66-dma-{}", std::process::id()));
    fs::create_dir(&tmp).expect("unique scratch directory");
    let scratch = Scratch(tmp);
    let tmp = &scratch.0;
    let package = "port-full74/device/package";
    let clang = |compiler: &str, standard: &str| {
        let mut c = Command::new("xcrun");
        c.current_dir(tmp)
            .env("TMPDIR", tmp)
            .env("CLANG_MODULE_CACHE_PATH", tmp.join("cache"))
            .args([
                compiler,
                standard,
                "-O1",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
                "-fno-omit-frame-pointer",
            ]);
        for inc in [
            src.join(package),
            root.join(package),
            ace.clone(),
            smmu.clone(),
        ] {
            c.arg("-I").arg(inc);
        }
        c
    };
    let mut objs = Vec::new();
    for file in &files {
        let obj = tmp.join(file.file_name().unwrap()).with_extension("o");
        run(clang("clang", "-std=c11")
            .arg("-c")
            .arg(file)
            .arg("-o")
            .arg(&obj));
        objs.push(obj);
    }
    let model = root.join("tools/tests/r64/test-domain.cpp");
    let body = fs::read_to_string(&model).unwrap();
    let (prefix, _) = body.split_once("int main(int argc,char **argv)").unwrap();
    let receipt = tmp.join("receipt.cpp");
    fs::write(
        &receipt,
        format!(
            "{}\n{}",
            prefix,
            fs::read_to_string(src.join("tools/tests/r66/dma_receipt.inc")).unwrap()
        ),
    )
    .unwrap();
    for (name, path) in [
        ("dma", src.join("tools/tests/r66/dma.cpp")),
        ("domain", model),
        ("receipt", receipt),
        ("permit", src.join("tools/tests/r66/dma_permit.cpp")),
    ] {
        let bin = tmp.join(name);
        let mut c = clang("clang++", "-std=c++17");
        c.args(["-fno-exceptions", "-fno-rtti"]);
        if name == "domain" {
            c.arg("-DPLR_DOMAIN_LOCAL");
        }
        run(c.arg(path).args(&objs).arg("-o").arg(&bin));
        let mut test = Command::new(bin);
        if name == "permit" {
            test.args(&irq);
        }
        run(test.current_dir(tmp));
    }
}
