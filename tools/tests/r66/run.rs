// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Run from a built, isolated R66 checkout. No hardware access.
//! run ANDROID_C11_SNAPSHOT NEW_SCRATCH [R65_CHECKOUT]
use std::{
    env, fs,
    path::PathBuf,
    process::{Command, Stdio},
};
fn run(c: &mut Command) {
    let rc = c.status().unwrap_or_else(|e| panic!("{c:?} {e}"));
    assert!(rc.success(), "{c:?} {rc}");
}
fn main() {
    let mut args = env::args_os().skip(1).map(PathBuf::from);
    let stock = args
        .next()
        .expect("stock C.11 snapshot")
        .canonicalize()
        .unwrap();
    let tmp = args.next().expect("new scratch path");
    fs::create_dir(&tmp).unwrap();
    let tmp = tmp.canonicalize().unwrap();
    let control = args
        .next()
        .unwrap_or_else(|| "../../r65-scratch/isolated".into())
        .canonicalize()
        .unwrap();
    assert!(args.next().is_none());
    let root = env::current_dir().unwrap();
    let out = root.join("work/full74/out");
    let before = fs::read_to_string(out.join("touch-staged")).unwrap();
    let pending = fs::read_to_string(out.join("pending")).unwrap();
    let id = before.trim();
    assert!(id.len() == 16 && id.bytes().all(|b| b.is_ascii_hexdigit()) && id != pending.trim());
    let tree = "port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree";
    let stage = "build/plr-touch/plr-peripherals";
    let code = root.join("tools/tests/r66");
    let p = root.join("work/venv/bin/python");
    for name in [
        "station",
        "net",
        "dma",
        "motion-audio",
        "console",
        "tfa",
        "vi",
        "mtrk",
    ] {
        let dst = tmp.join(name);
        let edition = if name == "tfa" || name == "console" {
            "2024"
        } else {
            "2021"
        };
        run(Command::new("rustc")
            .args(["--edition", edition, "-Dwarnings"])
            .arg(code.join(format!("{name}.rs")))
            .arg("-o")
            .arg(&dst));
        let mut cmd = Command::new(dst);
        cmd.env("PLR_PROJECT_ROOT", &root)
            .env("PYTHONDONTWRITEBYTECODE", "1")
            .env("PLR_MPSS_CLIENT", "1");
        println!("== {name} {id}");
        let scratch = tmp.join(format!("{name}.work"));
        match name {
            "station" | "tfa" => run(cmd.arg(&root).arg(&scratch).arg(&control)),
            "net" => run(cmd
                .arg(&root)
                .arg(&scratch)
                .arg(root.join(tree).join(stage))
                .arg(control.join(tree).join(stage))),
            "motion-audio" => run(cmd.arg(root.join(tree).join(stage))),
            "console" => run(cmd
                .arg(root.join(tree).join(".cache/xnu-work"))
                .arg(&scratch)),
            "dma" => run(&mut cmd),
            "mtrk" => run(cmd.arg(&stock)),
            "vi" => {
                // Use the project's existing Python FAT/addon reader. No files
                // extracted from the proprietary payload are persisted.
                let mut reader = Command::new(&p)
                    .args(["-B", "-c", EXTRACT, id])
                    .stdout(Stdio::piped())
                    .spawn()
                    .unwrap();
                let result = cmd
                    .arg(&stock)
                    .stdin(Stdio::from(reader.stdout.take().unwrap()))
                    .status()
                    .unwrap();
                assert!(reader.wait().unwrap().success() && result.success());
            }
            _ => unreachable!(),
        }
    }
    assert_eq!(
        fs::read_to_string(out.join("touch-staged")).unwrap(),
        before
    );
    assert_eq!(fs::read_to_string(out.join("pending")).unwrap(), pending);
    println!("PASS {id} eight R66 host suites. No device verdict.");
}
const EXTRACT: &str = r#"
import hashlib,json,pathlib,runpy,sys
assert __debug__
sys.path.insert(0,'port-full74/device/scripts')
import plr_addon_verify
folder=pathlib.Path('work/full74/out')/sys.argv[1]
meta=json.loads((folder/'boot.json').read_bytes())
assert meta['nonce']==folder.name and meta['machine']=='PLR110' and meta['build']=='22G100'
assert hashlib.sha256((folder/'boot.img').read_bytes()).hexdigest()==meta['image_sha256']
payload=runpy.run_path('tools/check-plr-cellular.py')['read_payload'](folder,meta)
files=plr_addon_verify.entries(payload['kernel.macho.gpuaddon'])
for f in ('libtfadsp_sb5_5_tx.so','libtfadsp_sb5_5_rx.so','plr110-vi-graph.bin','plr110-speaker-graph.bin'):
    sys.stdout.buffer.write(files['fw/adsp/'+f])
"#;
