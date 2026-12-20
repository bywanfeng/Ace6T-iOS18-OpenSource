// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Offline R65 audit. Run in the R65 isolated root after the inherited extraction checks.
//! This command never stages, boots or submits an image and only writes to stdout.
use serde_json::{Value, json};
use sha2::{Digest, Sha256};
use std::{
    fs,
    io::{self, BufReader},
    path::Path,
};
const TREE: &str = "port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch";
const PENDING: &str = "9cd56ad020ba9e18";
const R64: &str = "5b4bb2b509bdb505";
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
    assert!(![R64, R62, PENDING, "24ba9d8c4507be2b"].contains(&id.as_str()));
    let old = Path::new("../../r64-scratch/isolated/work/full74/out");
    let main = Path::new("../../../work/full74/out");
    for dir in [out, old] {
        assert_eq!(pointer(dir, "pending"), PENDING);
    }
    assert_eq!(pointer(old, "touch-staged"), R64);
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
        R64,
        "af4e6cd86afa75d3622d69e85432439f1bc2f2c80a62fe5eb4b8cba777e76431",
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
            "2f20ebe58433be8e94765a09e1c1499a493f23e14b58e08c87ca0c658ec37063",
        ),
        (
            "package/PlrSpeakerProtection.hpp",
            "ba75f6007aaa71f5a189d631c1e50979e9ff6284c577cd41e9814c956e30b2a2",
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
    assert_eq!(total, 101);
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
            "50c8c6c11c52d83f14a371ced4ef27516c3325bb55e55c1aca374c3cc278697b",
        ),
        (
            "Ace6tWifiProbe.cpp",
            "06ff47d0d2d0468891bb74d93ff4fb3b251b35832765583cd941f8c7c7960b47",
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
    let marker = b"PLR wlanlayout v1 ";
    for p in [b.join("Ace6tWifiProbe.o"), root.join("boot.img")] {
        let raw = fs::read(&p).unwrap();
        assert!(
            raw.windows(marker.len()).any(|w| w == marker),
            "marker {}",
            p.display()
        );
    }
    let frozen = data("../coord/frozen.json");
    for (file, h) in frozen.as_object().unwrap() {
        pin(file, h.as_str().unwrap());
    }
    m["release"] = json!("R65");
    m["r65"] = json!({"prior_candidate":R64,"last_device":R62,
 "source_count":total,"generated_sha256":staged,"prebuild_lock_sha256":digest("../coord/frozen.json"),
 "inherited_extraction_sha256":digest(audit),"wlanlayout":true,"wifi_internet":"unverified",
 "panel_rate":null,"speaker_ownership":false,"installed_personal_calibration":false});
    assert_eq!(pointer(out, "touch-staged"), id);
    assert_eq!(pointer(out, "pending"), PENDING);
    println!("{}", serde_json::to_string_pretty(&m).unwrap());
}
