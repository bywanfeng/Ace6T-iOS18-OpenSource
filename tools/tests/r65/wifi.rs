// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Run after source env.sh. Reuse the actual r63/r64 extractors, without
//! rewriting their production test fragments. Only scratch files are created.
use std::{env, fs, path::PathBuf, process::Command};
fn run(c: &mut Command) {
    let status = c.status().expect("cannot launch test");
    assert!(status.success(), "{c:?} failed: {status}");
}
fn main() {
    let args: Vec<_> = env::args_os().skip(1).map(PathBuf::from).collect();
    let [source, scratch, staged, control @ ..] = args.as_slice() else {
        panic!("wifi ROOT EMPTY_SCRATCH STAGED_PERIPHERALS [R64_PERIPHERALS]")
    };
    assert!(control.len() <= 1);
    fs::create_dir(scratch).expect("use a new scratch directory");
    let root = source.canonicalize().unwrap().join("tools/tests");
    let temp = scratch.canonicalize().unwrap();
    let python = env::var_os("PLR_PYTHON").expect("source env.sh");
    for (i, dir) in std::iter::once(staged).chain(control.iter()).enumerate() {
        let label = if i == 0 { "candidate" } else { "r64" };
        let tmp = temp.join(label);
        fs::create_dir(&tmp).unwrap();
        let stage = dir.canonicalize().unwrap();
        if i > 0 {
            for (base, name) in [
                (
                    "28a8c19c13da04061ee69a0198f2763adee169e493b720de0bd8f8a3ef0dc20a",
                    "Ace6tWifiNet.cpp",
                ),
                (
                    "ef145fec8d58d4c4a38c2a17e9fb1ee70a4396cbc5b3a4963efe9a7a561cb797",
                    "Ace6tWifiProbe.cpp",
                ),
            ] {
                let sha = Command::new("shasum")
                    .args(["-a", "256"])
                    .arg(stage.join(name))
                    .output()
                    .unwrap();
                assert!(
                    sha.status.success() && sha.stdout.starts_with(base.as_bytes()),
                    "wrong R64 control {name}"
                );
            }
        }
        println!("=== {label} ===");
        run(Command::new(&python)
            .args([
                "-B",
                "-c",
                r#"import pathlib,runpy,sys
tests,tmp,stage=map(pathlib.Path,sys.argv[1:])
runpy.run_path(str(tests/'r63/test-wifi.py'))['check'](stage,tmp,False)
runpy.run_path(str(tests/'r64/test-net.py'))['run'](tmp,stage,False)"#,
            ])
            .args([&root, &tmp, &stage])
            .env("TMPDIR", &tmp)
            .env("CLANG_MODULE_CACHE_PATH", tmp.join("cache"))
            .current_dir(&tmp));
        for (base, marker, test) in [
            ("r61/test-wifi-scan.cpp", "int main() {", "wifi-names"),
            (
                "r64/test-net.cpp",
                "#ifndef ONLY_FLOW\nstatic void tx()",
                "wifi-rx",
            ),
        ] {
            let prefix = fs::read_to_string(root.join(base)).unwrap();
            let prefix = prefix.split_once(marker).expect("check fixture version").0;
            let testcase = fs::read_to_string(root.join(format!("r65/{test}.inc"))).unwrap();
            let file = tmp.join(format!("{test}.cpp"));
            fs::write(&file, format!("{prefix}\n{testcase}")).unwrap();
            let mut compiler = Command::new("xcrun");
            compiler.args([
                "clang++",
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-const-variable",
                "-O1",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
            ]);
            if i > 0 {
                compiler.arg("-DR64_CONTROL");
            }
            let output = tmp.join(test);
            run(compiler
                .arg("-I")
                .arg(&tmp)
                .arg("-I")
                .arg(&stage)
                .arg(&file)
                .arg("-o")
                .arg(&output)
                .env("TMPDIR", &tmp)
                .env("CLANG_MODULE_CACHE_PATH", tmp.join("cache"))
                .current_dir(&tmp));
            run(Command::new(&output).current_dir(&tmp));
        }
    }
    println!("PASS host fixtures only. No radio, IP or internet verdict.");
}
