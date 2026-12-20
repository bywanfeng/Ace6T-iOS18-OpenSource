// SPDX-License-Identifier: BSD-2-Clause-Patent
//! source env.sh; rustc --edition=2021 tools/tests/r66/station.rs -o "$TMPDIR/station"
//! "$TMPDIR/station" ROOT NEW_SCRATCH [R65_ROOT]
use std::{env,fs,path::{Path,PathBuf},process::Command};
fn run(c: &mut Command) {
    let status=c.status().expect("could not launch");
    assert!(status.success(),"{c:?}: {status}");
}
fn main(){
    let paths:Vec<_>=env::args_os().skip(1).map(PathBuf::from).collect();
    let [root,tmp,control @ ..]=paths.as_slice() else {panic!("station ROOT NEW_SCRATCH [R65_ROOT]")};
    assert!(control.len()<2);
    fs::create_dir(tmp).expect("use a new scratch directory");
    let tmp=tmp.canonicalize().unwrap();
    let python=env::var_os("PLR_PYTHON").expect("source env.sh");
    let root=root.canonicalize().unwrap();
    let test=root.join("tools/tests/r66/station.c");
    let fixture=fs::read_to_string(root.join("tools/tests/r64/test-bootstrap.c")).unwrap();
    let prefix=fixture.split_once("#define dlopen").unwrap().0.replace("#ifdef PLR_LOCAL","");
    fs::write(tmp.join("bootstrap.inc"),prefix).unwrap();
    for version in control.iter().chain(std::iter::once(&root)) {
        let old=version!=&root;
        let name=if old{"R65"}else{"candidate"};
        let base=version.canonicalize().unwrap();
        let pkg=base.join("port-full74/device/package");
        let adapter=base.join("port-full74/device/scripts/plr_station.py");
        if old {
            for (file,sha) in [
                (pkg.join("PlrWifiConfig.c"),"1b6d97327d930b715e2e52720c156809706fab5d789a30f151334d36e898ae84"),
                (pkg.join("PlrStationService.h"),"2e8ce24d375198e20be04ae11baaf646d3052040ba0381e17fdeaf96696b0c0e"),
                (pkg.join("PlrStationRenew.h"),"ca2d325e43035a54f4e1ef6d84f674a7c235ea88d8326bc460c86bd4a851ee70"),
                (adapter.clone(),"0985ed6eb78234a87989aa45da15d324bbda648b10e127783a1889532b5d79bc")] {
                let r=Command::new("shasum").args(["-a","256"]).arg(file).output().unwrap();
                assert!(r.status.success() && r.stdout.starts_with(sha.as_bytes()),"R65 input changed");
            }
        }
        println!("=== {name} ===");
        let configure=|cmd:&mut Command| {
            cmd.env("TMPDIR",&tmp).env("CLANG_MODULE_CACHE_PATH",tmp.join("cache")).current_dir(&tmp);
        };
        let mut py=Command::new(&python);
        configure(&mut py);
        run(py.args(["-B","-c",r#"import pathlib,runpy,sys
adapter,upstream=map(pathlib.Path,sys.argv[1:])
code=runpy.run_path(str(adapter))['adapt_registration'](upstream.read_bytes())
pathlib.Path('Ace6tWifiService.inc').write_text(code)"#])
            .arg(adapter).arg(base.join(Path::new("work/board/pinned/UniXNU-ace6t-ios27/board/package/Ace6tWifiConfig.c"))));
        let mut cc=Command::new("xcrun");
        configure(&mut cc);
        cc.args(["clang","-std=gnu11","-Wall","-Wextra","-Werror","-Wno-unused-function",
                 "-O1","-fsanitize=address,undefined","-fno-sanitize-recover=all"]);
        if old {cc.arg("-DR65");}
        run(cc.arg("-I").arg(&tmp).arg("-I").arg(&pkg).arg(&test)
            .args(["-framework","CoreFoundation","-o",name]));
        let mut child=Command::new(tmp.join(name));
        configure(&mut child);
        run(&mut child);
    }
    println!("PASS station worker, synthetic SC state and simulated clocks only.");
}
