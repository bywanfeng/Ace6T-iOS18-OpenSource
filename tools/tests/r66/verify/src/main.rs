// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Offline R66 audit. Run in the R66 isolated root after the inherited extraction checks.
//! This command never stages, boots or submits an image and only writes to stdout.
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{
    fs,
    io::{self, BufReader},
    path::Path,
    process::Command,
};
fn apple(tool: &str, args: &[&str]) -> Vec<u8> {
    let r = Command::new("xcrun").arg(tool).args(args).output().unwrap();
    assert!(
        r.status.success(),
        "{tool} {}",
        String::from_utf8_lossy(&r.stderr)
    );
    r.stdout
}
fn symbols(file: &Path, opts: &str) -> String {
    String::from_utf8(apple("nm", &[opts, file.to_str().unwrap()])).unwrap()
}
const TREE: &str = "port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch";
const PENDING: &str = "9cd56ad020ba9e18";
const R65: &str = "160eee43b59a87e4";
const R62: &str = "f4aff8b5186474d0";
fn digest(s: impl AsRef<Path>) -> String {
    let file =
        fs::File::open(s.as_ref()).unwrap_or_else(|e| panic!("{} {e}", s.as_ref().display()));
    let mut h = Sha256::new();
    io::copy(&mut BufReader::new(file), &mut h).unwrap();
    format!("{:x}", h.finalize())
}
fn pin(p: impl AsRef<Path>, v: &str) {
    assert_eq!(digest(p.as_ref()), v, "{}", p.as_ref().display());
}
fn data(p: impl AsRef<Path>) -> Value {
    serde_json::from_reader(fs::File::open(p).unwrap()).unwrap()
}
fn pointer(p: &Path, name: &str) -> String {
    let id = fs::read_to_string(p.join(name)).unwrap();
    let id = id.trim();
    assert!(id.len() == 16 && id.bytes().all(|c| c.is_ascii_hexdigit()));
    id.to_string()
}
fn image(p: &Path, id: &str, sha: &str) -> Value {
    let base = p.join(id);
    let meta = data(base.join("boot.json"));
    for (field, val) in [
        ("nonce", id),
        ("image_sha256", sha),
        ("machine", "PLR110"),
        ("donor", "D74AP"),
        ("build", "22G100"),
    ] {
        assert_eq!(meta[field], val, "{field}");
    }
    let path = base.join("boot.img");
    assert_eq!(meta["image_bytes"], path.metadata().unwrap().len());
    pin(path, sha);
    meta
}
fn main() {
    let out = Path::new("work/full74/out");
    let id = pointer(out, "touch-staged");
    assert!(![R65, "5b4bb2b509bdb505", R62, PENDING, "24ba9d8c4507be2b"].contains(&id.as_str()));
    let old = Path::new("../../r65-scratch/isolated/work/full74/out");
    let main = Path::new("../../../work/full74/out");
    for dir in [out, old] {
        assert_eq!(pointer(dir, "pending"), PENDING);
    }
    assert_eq!(pointer(old, "touch-staged"), R65);
    for name in ["touch-staged", "pending"] {
        assert_eq!(pointer(main, name), R62);
    }
    image(
        main,
        R62,
        "412623a6f89556627c36a141e290ff3117afc5164e6d133ba6fd7cacabb4f010",
    );
    image(
        old,
        R65,
        "174df8cd1cb20b9d8732dbb3b912978352ba3a3018e843f2acefe737636be016",
    );
    let pending_sha = "b50970f7bc14c9c42a2fb094fe6e79ce3a86a12d238b05c6acea36417a7e7cfa";
    for dir in [out, old] {
        image(dir, PENDING, pending_sha);
    }
    let root = out.join(&id);
    let ar = root.join("source");
    for file in ["submitted.json", "xnu.log", "xnu-usb.json"] {
        assert!(!root.join(file).exists());
    }
    let audit = root.join("r64-checks.json");
    let mut m = data(&audit);
    assert_eq!(m["boot"], id);
    assert_eq!(m["release"], "R64");
    assert_eq!(m["prior_pending"], PENDING);
    let boot = image(out, &id, m["sha256"].as_str().unwrap());
    assert_eq!(m["image_bytes"], boot["image_bytes"]);
    assert_eq!(m["image_bytes"], 184717312);
    assert_eq!(m["kernel_sha256"], boot["kernel"]);
    assert_eq!(m["loader"]["driver"]["sha256"], boot["darwinboot"]);
    for f in [
        "submitted",
        "playback_enabled",
        "recording_enabled",
        "auto_start",
        "installed_abm",
        "installed_mpss_firmware",
        "active_modem_client",
        "cellular_log_filter",
    ] {
        assert_eq!(m[f], false, "{f}");
    }
    for f in ["audio_memory_owner", "audio_dma", "speaker_unmute"] {
        assert_eq!(m["r64"][f], false);
    }
    assert_eq!(m["hardware"], "untested");
    assert_eq!(m["capture"], "absent");
    assert_eq!(m["local_raw"], true);
    assert_eq!(m["unresolved_kernel_symbols"], 0);
    assert_eq!(m["addon"]["files"], 116);
    assert_eq!(m["addon"]["cdhashes"], 8);
    assert!(m["addon"]["bytes"].as_u64().unwrap() <= 43007120);
    let pins = [
        (
            "scripts/plr_a829.py",
            "c8cc2fad668072bd17039b6a5149c062663ea12a494e5305c9bf5abc33baa950",
        ),
        (
            "scripts/plr_presenter.py",
            "12d54fe66086e9ac3b42e2a8da658e60d5c82dd1cc9ae2bc8ffbaddfdf096401",
        ),
        (
            "scripts/plr_wifi.py",
            "d2ccb3c5920d937f212849f4db0775a42f0581c9aee937cc4e826a636de1157a",
        ),
        (
            "package/PlrSpeakerProtection.hpp",
            "e535e78c1c4c8112436419da96598db9157b1ece93eecbc8897215b67042ab97",
        ),
    ];
    for (key, hash) in pins {
        if !m["bound_source_sha256"][key].is_null() {
            assert_eq!(m["bound_source_sha256"][key], hash);
        }
        m["bound_source_sha256"][key] = json!(hash);
    }
    assert_eq!(
        m["host"]["plrprogress.py"],
        "13143f89637a4bda58612369c4d87950a21d95dbe4799ac52f9d9d3a87e6ae1f"
    );
    let frozen = data("../coord/frozen.json");
    let extra = [
        "package/PlrAdspDma.hpp",
        "package/PlrAdspDmaXnu.cpp",
        "package/PlrAdspPermit.hpp",
        "package/PlrAdspPermitXnu.cpp",
        "package/PlrMotion.cpp",
        "package/PlrMotionHostTest.cpp",
        "package/PlrTfaPair.hpp",
        "package/PlrTfaBoard.hpp",
        "package/PlrTfaBoard.cpp",
        "scripts/build-plr-touch.py",
        "patches/xnu/plr-console-long.patch",
    ];
    for key in extra {
        let h = &frozen[format!("port-full74/device/{key}")];
        assert_eq!(h.as_str().unwrap().len(), 64);
        assert!(m["bound_source_sha256"][key].is_null());
        m["bound_source_sha256"][key] = h.clone();
    }
    let mut total = 0;
    for sec in ["bound_source_sha256", "readers", "host"] {
        for (key, h) in m[sec].as_object().unwrap() {
            let (src, saved) = match (sec, key.as_str()) {
                ("readers", _) => (Path::new("tools").join(key), ar.join("tools").join(key)),
                ("host", _) => (Path::new("work/full74").join(key), ar.join(key)),
                (_, "verify.py") => (Path::new("port-full74").join(key), ar.join(key)),
                (_, "volatile/Group.cpp") => {
                    (Path::new("src/volumes/Group.cpp").into(), ar.join(key))
                }
                (_, k) if k.starts_with("volatile/") => {
                    (Path::new("work/island/driver").join(&k[9..]), ar.join(key))
                }
                _ => (
                    Path::new("port-full74/device").join(key),
                    ar.join("device").join(key),
                ),
            };
            for file in [src, saved] {
                pin(file, h.as_str().unwrap());
            }
            total += 1;
        }
    }
    assert_eq!(total, 101 + extra.len());
    let b = Path::new(TREE);
    let recipe = data(b.join("build.json"));
    let mut staged = json!({});
    for (f, h) in [
        (
            "Ace6tA829Buffers.h",
            "bbbd8b6f718b02cdc5f8033a9578dc8b0713a8f4708e31308df0eae1cc98a99a",
        ),
        (
            "Ace6tA829GmuDdr.cpp",
            "31968f60284e25768de16827ac015a7e67e2afdedea7e6c53b21bfef5a2d0405",
        ),
        (
            "Ace6tWifiNet.cpp",
            "5e8d026c53424a9d05383f159d9ac9a03ffcdffc179d4796509f09a6956cec86",
        ),
        (
            "Ace6tWifiProbe.cpp",
            "cb77cf6e4a17264d93f3584386be2c98281f675ef1f41f233554b8461144a3fc",
        ),
        ("PlrSpeakerProtection.hpp", pins[3].1),
    ] {
        if f.starts_with("Ace6tA829") {
            pin(ar.join("A829").join(f), h);
            pin(b.join("plr-a829").join(f), h);
        } else {
            pin(b.join("plr-peripherals").join(f), h);
            assert_eq!(recipe["checks"]["peripherals"]["adapted"][f], h);
        }
        staged[f] = json!(h);
    }
    for name in [
        "PlrTfaI2c.h",
        "PlrTfaPair.hpp",
        "PlrTfaBoard.hpp",
        "PlrTfaBoard.cpp",
        "PlrAdspDma.hpp",
        "PlrAdspDmaXnu.cpp",
        "PlrAdspPermit.hpp",
        "PlrAdspPermitXnu.cpp",
        "PlrMotion.cpp",
        "PlrAdspGrant.hpp",
        "PlrAudioRuntime.hpp",
        "PlrAdspTransport.hpp",
        "PlrPlayback.hpp",
        "Ace6tAdsp.cpp",
    ] {
        let h = &recipe["checks"]["peripherals"]["adapted"][name];
        pin(b.join("plr-peripherals").join(name), h.as_str().unwrap());
        if name == "PlrTfaI2c.h" {
            assert_eq!(
                h,
                "76af75eb880ed607a0c045fe71b3c8711500f646fa1b73fdb804096c58ef4e37"
            );
        } else if name.starts_with("Plr") {
            assert_eq!(h, &m["bound_source_sha256"][format!("package/{name}")]);
        }
        staged[name] = h.clone();
    }
    let native = data("port-full74/native.json");
    let native_path = Path::new(native["native"].as_str().unwrap());
    pin(native_path, native["sha256"].as_str().unwrap());
    let lib = b.join("libPlrTouch.a");
    let lib_sha = recipe["archive"].as_str().unwrap();
    pin(&lib, lib_sha);
    assert_eq!(native["archives"]["PlrTouch"]["sha256"], lib_sha);
    let mut objects = json!({});
    for name in [
        "Ace6tAdsp.o",
        "Ace6tAudioService.late.o",
        "PlrAdspDmaXnu.o",
        "PlrAdspPermitXnu.o",
        "PlrMotion.o",
        "PlrTfaBoard.o",
        "Ace6tWifiNet.late.o",
        "Ace6tWifiProbe.o",
        "ArmSmmu4KAudit.o",
        "ArmSmmu4KTableMemory.o",
        "ArmSmmu4KMmio.o",
    ] {
        let obj = b.join(name);
        let h = recipe["objects"][name].as_str().unwrap();
        pin(&obj, h);
        let raw = fs::read(obj).unwrap();
        let member = apple("ar", &["p", lib.to_str().unwrap(), name]);
        assert!(
            member.starts_with(&raw)
                && (member.len() == raw.len()
                    || (member.len() == raw.len().next_multiple_of(8)
                        && member[raw.len()..].iter().all(|c| *c == b'\n'))),
            "{name}"
        );
        objects[name] = json!(h);
    }
    let kernel = symbols(native_path, "-gUj");
    let caller = symbols(&b.join("Ace6tAdsp.o"), "-guj");
    let tfa = symbols(&b.join("PlrTfaBoard.o"), "-guj");
    let permit = symbols(&b.join("PlrAdspPermitXnu.o"), "-guj");
    for (owner, required) in [
        (
            &caller,
            &[
                "_plr_tfa_stage",
                "_plr_tfa_join",
                "_plr_tfa_end",
                "_plr_adsp_dma_boot",
                "_plr_adsp_dma_matches",
                "_plr_adsp_dma_withdraw",
            ][..],
        ),
        (
            &tfa,
            &[
                "_plr_adsp_dma_pcm",
                "_plr_adsp_dma_clean",
                "_plr_audio_complete_period",
                "_plr_audio_stage_period",
            ][..],
        ),
    ] {
        for name in required {
            assert!(
                owner.lines().any(|line| line == *name) && kernel.lines().any(|line| line == *name),
                "{name}"
            );
        }
    }
    for name in [
        "_plr_console_write_long",
        "_plr_adsp_permit_begin",
        "_plr_adsp_permit_end",
        "_plr_usb_console_attached",
        "_ace6t_audio_publish",
    ] {
        assert!(kernel.lines().any(|line| line == name), "{name}");
    }
    let imports = symbols(&lib, "-guj");
    for required in [
        "_plr_adsp_dma_matches",
        "_plr_adsp_dma_bind",
        "_armcpu_spi_attach",
        "_armcpu_spi_mask",
    ] {
        assert!(permit.lines().any(|line| line == required), "{required}");
    }
    // Binding can only be requested by the explicit permit path.
    assert_eq!(
        imports
            .lines()
            .filter(|line| *line == "_plr_adsp_dma_bind")
            .count(),
        1
    );
    for disabled in ["_plr_adsp_permit_begin", "_plr_tfa_supervise"] {
        assert!(
            !imports.lines().any(|line| line == disabled),
            "review activation of {disabled}"
        );
    }
    let marker = b"PLR wlanlayout v1 ";
    for p in [b.join("Ace6tWifiProbe.o"), root.join("boot.img")] {
        let raw = fs::read(&p).unwrap();
        assert!(
            raw.windows(marker.len()).any(|w| w == marker),
            "marker {}",
            p.display()
        );
    }
    let clip = b"[PLR console clipped]";
    assert!(
        fs::read(root.join("boot.img"))
            .unwrap()
            .windows(clip.len())
            .any(|w| w == clip)
    );
    for (file, h) in frozen.as_object().unwrap() {
        pin(file, h.as_str().unwrap());
    }
    m["release"] = json!("R66");
    m["r66"] = json!({"prior_candidate":R65,"last_device":R62,
 "source_count":total,"generated_sha256":staged,"prebuild_lock_sha256":digest("../coord/frozen.json"),
 "plr_touch_sha256":lib_sha,"checked_objects":objects,"console_long":true,
 "adsp_dma_automatically_bound":false,"tfa_live_supervisor":false, "unmute_authorized":false,
 "intermediate_image":"ca3ee839d8179bd7","installed_fault_handler":false,
 "inherited_extraction_sha256":digest(audit),"wlanlayout":true,"wifi_internet":"unverified",
 "panel_rate":null,"speaker_ownership":false,"installed_personal_calibration":false});
    assert_eq!(pointer(out, "touch-staged"), id);
    assert_eq!(pointer(out, "pending"), PENDING);
    println!("{}", serde_json::to_string_pretty(&m).unwrap());
}
