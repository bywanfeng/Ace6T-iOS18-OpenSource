// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Offline comparison of the R64 A829 runtime and the proposed staging scripts.
//! Run from isolated root with env.sh sourced. No device access.
use std::{env, fs, path::Path, process::Command};
fn output(c: &mut Command) -> String {
    let o = c.output().expect("launch tool");
    if !o.status.success() {
        eprintln!(
            "{}{}",
            String::from_utf8_lossy(&o.stdout),
            String::from_utf8_lossy(&o.stderr)
        );
        panic!("{c:?} failed");
    }
    String::from_utf8(o.stdout).unwrap()
}
fn read(p: &Path) -> String {
    fs::read_to_string(p).unwrap_or_else(|e| panic!("{} {e}", p.display()))
}
fn digest(p: &Path) -> String {
    output(Command::new("shasum").args(["-a", "256"]).arg(p))
        .split_whitespace()
        .next()
        .unwrap()
        .to_string()
}
fn extract<'a>(s: &'a str, begin: &str, end: &str) -> &'a str {
    assert_eq!(s.matches(begin).count(), 1);
    let body = &s[s.find(begin).unwrap()..];
    &body[..body.find(end).unwrap()]
}
fn main() {
    let iso = fs::canonicalize(env::args_os().nth(1).expect("gpu_gate R64_ISOLATED")).unwrap();
    let project = env::current_dir().unwrap();
    let here = project.join("tools/tests/r65");
    let root = env::temp_dir().join(format!("plr-ab-{}", std::process::id()));
    fs::create_dir(&root).unwrap();
    let ar = iso.join("work/full74/out/5b4bb2b509bdb505/source/A829");
    let tree = iso.join("port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree");
    let build = tree.join("build/plr-touch");
    let scripts = project.join("port-full74/device/scripts");
    let leaf = iso.join("tools/tests/r60/test-leaf-clean.py");
    let retry = iso.join("tools/tests/r61/test-display-retry.cpp");
    let fixture = leaf.with_extension("cpp");
    for (p, h) in [
        (
            ar.join("Ace6tA829Buffers.h"),
            "bff957c6b7a3769f3217451545aa6c6bceda0296fc3e2a945b4f090189e20e3d",
        ),
        (
            ar.join("Ace6tA829GmuDdr.cpp"),
            "47aede9870c98373493ec0acc7939421b8636c61da5494b593692beb0ad56428",
        ),
        (
            leaf.clone(),
            "4fcf1d70c8723de553c17fe6c8fc2fea4cee3a104036370090932aa2a994aa5d",
        ),
        (
            retry.clone(),
            "ceea40cf18eb3c24bca83fefd154cb3f65b497685878965420fc34efdeb8c7fc",
        ),
        (
            fixture.clone(),
            "4353bb99f35ba193ca5c50f5d2414c7a907d76ad5648cd7c126685b51d31d713",
        ),
        (
            scripts.join("plr_a829.py"),
            "c8cc2fad668072bd17039b6a5149c062663ea12a494e5305c9bf5abc33baa950",
        ),
        (
            scripts.join("plr_presenter.py"),
            "12d54fe66086e9ac3b42e2a8da658e60d5c82dd1cc9ae2bc8ffbaddfdf096401",
        ),
    ] {
        assert_eq!(digest(&p), h, "{} changed", p.display());
    }
    let run = |script: &str, d: &Path| {
        let mut c = Command::new("python3");
        c.env(
            "PYTHONPATH",
            env::join_paths([scripts.clone(), tree.join("scripts")]).unwrap(),
        )
        .env("PYTHONDONTWRITEBYTECODE", "1")
        .env("UNIXNU_XNU_ARCH", "arm64e")
        .env("UNIXNU_IOS_VERSION", "18.6")
        .env("PLR_PROJECT_ROOT", &iso)
        .env("TMPDIR", &root)
        .env("CLANG_MODULE_CACHE_PATH", root.join("cache"))
        .args(["-B", "-c", script])
        .arg(&leaf)
        .arg(d)
        .arg(&build)
        .current_dir(&root);
        output(&mut c)
    };
    let mut previous = String::new();
    for split in [false, true] {
        let label = if split { "split" } else { "r64" };
        let folder = root.join(label);
        fs::create_dir(&folder).unwrap();
        for f in fs::read_dir(&ar).unwrap().map(|x| x.unwrap().path()) {
            if matches!(
                f.extension().and_then(|x| x.to_str()),
                Some("cpp" | "h" | "hpp")
            ) {
                fs::copy(&f, folder.join(f.file_name().unwrap())).unwrap();
            }
        }
        // Use the project's actual staged source adapters, compiler recipe and
        // host shim. No Python implementation of the A/B or lock experiment.
        if split {
            // Run only the DDR generation block from the pinned adapter. The
            // complete board build also requires Git and emits firmware.
            let adapter = read(&scripts.join("plr_a829.py"));
            let ddr_step = extract(
                &adapter,
                "    ddr=dest/'Ace6tA829GmuDdr.cpp'",
                "    records=(project/'work/collect.log')",
            );
            run(
                &format!(
                    r#"import sys,runpy,plr_presenter
from plr_a829 import *
from pathlib import Path
leaf=runpy.run_path(sys.argv[1])
dest=Path(sys.argv[2])
b=dest/'Ace6tA829Buffers.h'
b.write_text(plr_presenter.adapt(b.name,leaf['reference'](b.name)))
r=dest/'Ace6tA829GmuDdr.cpp'
expected=prepare_client_segments(r.read_text())
shutil.copyfile(leaf['ORIGINAL']/r.name,r)
def stage_ddr():
{ddr_step}
stage_ddr()
assert expected==r.read_text()"#
                ),
                &folder,
            );
            println!("PASS pinned DDR staging matches R64 + client segment change");
        }
        run("import runpy,sys,pathlib;runpy.run_path(sys.argv[1])['hostshim'](pathlib.Path(sys.argv[2]))",&folder);
        let device = read(&folder.join("Ace6tA829GmuDdr.cpp"));
        let begin = extract(
            &device,
            "    if (!runtimeGate) return kIOReturnNotReady;",
            "    uint32_t context = 0, timestamp = 0;",
        );
        let gmu="    auto *gmu = reinterpret_cast<volatile uint32_t *>(runtimeGmu->getVirtualAddress());";
        assert_eq!(begin.matches(gmu).count(), 1);
        fs::write(folder.join("submit-prefix.inc"), begin.replace(gmu, "")).unwrap();
        let time = extract(
            &device,
            "    times[7] = mach_absolute_time();",
            "    ++runtimeCosts.submits;",
        );
        fs::write(folder.join("submit-timing.inc"), time).unwrap();
        let original = read(&fixture).replace("int main() {", "static void referencePixels() {");
        let marker = "        const uint64_t run=pagesPerRun*4096;";
        assert_eq!(original.matches(marker).count(), 1);
        let compile = |file: &Path, name: &str| {
            let target = folder.join(name);
            output(
                Command::new("xcrun")
                    .args([
                        "clang++",
                        "-std=c++17",
                        "-O2",
                        "-Wall",
                        "-Wextra",
                        "-Werror",
                        "-Wno-unused-parameter",
                        "-Wno-unused-function",
                        "-pthread",
                        "-fsanitize=address,undefined",
                        "-fno-sanitize-recover=all",
                        "-DCANDIDATE=1",
                        "-DPRIOR=0",
                    ])
                    .arg(format!("-DSPLIT={}", split as u8))
                    .arg("-I")
                    .arg(&folder)
                    .arg("-I")
                    .arg(iso.join("port-full74/device/package"))
                    .arg("-I")
                    .arg(iso.join("work/board/pinned/UniXNU-ace6t-ios27/board/package"))
                    .arg("-x")
                    .arg("c++")
                    .arg(file)
                    .arg("-o")
                    .arg(&target)
                    .env("TMPDIR", &root)
                    .env("CLANG_MODULE_CACHE_PATH", root.join("cache"))
                    .current_dir(&folder),
            );
            output(
                Command::new(target)
                    .current_dir(&folder)
                    .env("TMPDIR", &root),
            )
        };
        fs::write(
            folder.join("DisplayFixture.inc"),
            original.replace(marker, &format!("        probeRun(base,offset);\n{marker}")),
        )
        .unwrap();
        println!(
            "{label}:\n{}",
            compile(&here.join("gate_fixture.inc"), "gate")
        );
        fs::write(folder.join("DisplayFixture.inc"), original).unwrap();
        let rows = compile(&retry, "retry");
        assert!(rows.contains("PASS 20 retry cases"));
        if split {
            assert_eq!(previous, rows)
        } else {
            previous = rows;
        }
        println!(
            "PASS 20 existing R61 retry cases + R60 cache, alias, geometry and pixel coverage"
        );
    }
    let report = run(
        r#"import sys,runpy,os
from pathlib import Path
from kernel_target import check_object
leaf=runpy.run_path(sys.argv[1])
d,b=map(Path,sys.argv[2:])
baseline,candidate=[leaf['compile_units'](b,d/n,os.environ.copy()) for n in ('r64','split')]
for unit in baseline:
    x,w=baseline[unit]
    y,v=candidate[unit]
    check_object(y,unit)
    assert v<=w and leaf['symbols'](x,False)==leaf['symbols'](y,False)
    p=d/'r64'/(unit+'.o')
    q=d/'split'/(unit+'.o')
    p.write_bytes(x)
    q.write_bytes(y)
    slots=0
    for s in leaf['symbols'](x,True):
        if s.startswith('__ZTV') and not s.endswith('MetaClass'):
            a=leaf['METHODS']['dispatch'](p,s)
            assert a==leaf['METHODS']['dispatch'](q,s)
            slots+=len(a)
    print(unit, len(y), 'warnings',v,'imports identical','virtual slots',slots)"#,
        &root,
    );
    println!("22G100 arm64e host compilation only:\n{report}");
    for f in [
        "Ace6tA829Buffers.h",
        "Ace6tA829GmuDdr.cpp",
        "Ace6tA829GmuDdr.cpp.o",
        "PlrA829.cpp.o",
        "PlrA829UserClient.cpp.o",
    ] {
        println!("{} {f}", digest(&root.join("split").join(f)));
    }
}
