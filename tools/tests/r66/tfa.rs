// SPDX-License-Identifier: BSD-2-Clause-Patent
// Offline only. Usage: tfa ROOT EMPTY_OUTPUT_DIR [R65_ROOT]
use std::{
    env, fs,
    path::{Path, PathBuf},
    process::Command,
};
fn run(cmd: &mut Command) {
    assert!(cmd.status().unwrap().success(), "{cmd:?}");
}
fn load(d: &Path, n: &str) -> String {
    fs::read_to_string(d.join(n)).unwrap()
}
fn main() {
    let mut args = env::args_os().skip(1);
    let root = PathBuf::from(args.next().unwrap()).canonicalize().unwrap();
    let temp = PathBuf::from(args.next().unwrap());
    fs::create_dir(&temp).unwrap();
    let tmp = temp.canonicalize().unwrap();
    let scripts = root.join("port-full74/device/scripts");
    let pkg = root.join("port-full74/device/package");
    let pin = root.join("work/board/pinned");
    let board = pin.join("UniXNU-ace6t-ios27/board");
    let ace = board.join("package");
    let test = root.join("tools/tests/r66");
    let cache = root.join("work/plr110-fw-cache");
    let stage = tmp.join("stage");
    let set = |name: &str, text: &str| fs::write(tmp.join(name), text).unwrap();
    run(Command::new("python3")
        .arg("-B")
        .arg(scripts.join("plr_peripherals.py"))
        .arg("--stage-only")
        .arg(&stage)
        .arg("--ace")
        .arg(&ace)
        .env("PLR_PROJECT_ROOT", &root)
        .stdout(std::process::Stdio::null()));
    run(Command::new("python3")
        .arg("-B")
        .arg(board.join("scripts/export-ace6t-tfa-profile.py"))
        .arg(cache.join("tfa/tfa98xx.cnt"))
        .arg(tmp.join("profile"))
        .arg("--binary"));
    let hal = load(&board, "hal/Ace6tAudioPlugIn.c");
    set(
        "mix.inc",
        &hal[hal.find("static inline int16_t toS16(").unwrap()
            ..hal.find("static OSStatus EndIOOperation(").unwrap()],
    );
    let service = load(&stage, "Ace6tAudioService.cpp");
    let service = &service[service.find("IOReturn request(").unwrap()..];
    set(
        "service.inc",
        &format!(
            "{}\n{}",
            &service[..service.find("\n}\n}").unwrap() + 2],
            &service[service
                .find("extern \"C\" bool plr_audio_stage_period")
                .unwrap()..]
        ),
    );
    let rig = load(&test, "../r64/test-play.cpp");
    set("rig.inc", rig.split_once("void normal()").unwrap().0);
    for name in [
        "PlrTfaBoard.cpp",
        "PlrTfaPair.hpp",
        "PlrTfaBoard.hpp",
        "PlrAdspGrant.hpp",
    ] {
        assert_eq!(load(&pkg, name), load(&stage, name));
    }
    for name in ["Ace6tSmemBus.h", "PlrTfaI2c.h", "kern/clock.h"] {
        fs::create_dir_all(tmp.join(name).parent().unwrap()).unwrap();
        set(name, "// RAM fixture only\n");
    }
    let timing = load(&stage, "PlrTfaI2c.h");
    let cold = load(&ace, "Ace6tGpioI2c.h");
    assert!(cold.contains("kHalfPeriodUs = 8;"));
    assert!(timing.contains("kHalfPeriodUs = 4;"));
    assert!(timing.contains("IODelay(2);"));
    // 45 data/ACK cycles, two starts and a stop. No MMIO, stretch or scheduling costs.
    for half in [8, 4] {
        let floor = 12 * (45 * (2 * half + 2) + 3 * (3 * half + 2));
        assert_eq!(floor > 10000, half == 8);
        println!("Pair health 12 reads, requested delay floor {floor}us, half-period {half}us");
    }
    set("board.inc", &load(&stage, "PlrTfaBoard.cpp"));
    let mut objs = Vec::new();
    let cc = |cpp: bool| {
        let mut c = Command::new("xcrun");
        if cpp {
            c.args(["clang++", "-std=c++17", "-fno-exceptions", "-fno-rtti"]);
        } else {
            c.args(["clang", "-std=c11"]);
        }
        c.args([
            "-O1",
            "-g",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-fno-sanitize-recover=all",
        ]);
        c.arg("-I")
            .arg(&tmp)
            .arg("-I")
            .arg(&ace)
            .arg("-I")
            .arg(pin.join("ArmSmmu4K"));
        c.current_dir(&tmp);
        c
    };
    for src in [
        stage.join("QcomGlink.c"),
        ace.join("Adsp/ShengGpr.c"),
        test.join("../r62/test-audio-hal.c"),
    ] {
        let obj = tmp.join(src.file_stem().unwrap()).with_extension("o");
        run(cc(false).arg("-c").arg(&src).arg("-o").arg(&obj));
        objs.push(obj);
    }
    run(cc(true)
        .arg("-I")
        .arg(&pkg)
        .arg(test.join("tfa.cpp"))
        .args(&objs)
        .arg("-o")
        .arg(tmp.join("test")));
    run(Command::new(tmp.join("test"))
        .arg(cache.join("tfa"))
        .arg(tmp.join("profile")));
    let prev = args.next().map(PathBuf::from);
    let dsp = load(&test, "../r64/test-dsp.cpp");
    let source = dsp.split_once("int main(").unwrap().0.to_owned()
        + r#"
int main(int argc,char **argv) {
    assert(argc==3);cache=argv[1];
    setup(false);tick();
    assert(d.state==Transport::NoOwner && !d.rpc.sent && !maint);
    domain::owner=&proof;
    tick();
    bool prior=!strcmp(argv[2],"old");
    unsigned missed=0;
    for (unsigned changed=0;changed<256;++changed) {
        for (unsigned active=0;active<256;++active) {
            SpeakerFeedback f{};
            f.session=11;
            const uint8_t get[]={0,0x80,0x8d,0};
            uint8_t reply[]={0,0,uint8_t(changed),0,0,uint8_t(active),0xff,0xff};
            const unsigned flagged=((changed|active)>>1)&3u;
            const unsigned expect=prior?((changed>>1)&3u):flagged;
            const bool accepted=f.ingest(11,1,get,sizeof get,0,reply,sizeof reply);
            assert(accepted==!expect && f.faults==expect);
            missed+=accepted && flagged;
            memset(reply,0,sizeof reply);
            assert(f.ingest(11,2,get,sizeof get,0,reply,sizeof reply)==!expect);
            assert(f.faults==expect && !f.invalid);
        }
    }
    assert(missed==(prior?12288u:0u));
    printf("C11 00808d %s missed active faults in %u of 65536 byte pairs\n",argv[2],missed);
    printf("late grant %s rpc_tx=%u maintenance=%u\n",argv[2],d.rpc.sent,maint);
    if (prior) assert(!d.rpc.sent && !maint);
    else {
        assert(d.rpc.sent==1 && maint && d.state==Transport::Starting);
        setup(false);tick();domain::owner=&proof;rpc->rcid++;tick();
        assert(d.state==Transport::Lost && !d.rpc.sent);
        setup(false);tick();domain::owner=&proof;link.broken=1;tick();
        assert(d.state==Transport::Lost && !d.rpc.sent);
    }
    return 0;
}
"#;
    set("late.cpp", &source);
    for (label, dir) in [("new", Some(root)), ("old", prev)] {
        if let Some(base) = dir {
            run(cc(true)
                .arg("-I")
                .arg(
                    base.canonicalize()
                        .unwrap()
                        .join("port-full74/device/package"),
                )
                .arg("-Wno-unused-function")
                .arg(tmp.join("late.cpp"))
                .args(&objs[0..2])
                .arg("-o")
                .arg(tmp.join(format!("late-{label}"))));
            run(Command::new(tmp.join(format!("late-{label}")))
                .arg(&cache)
                .arg(label));
        }
    }
}
