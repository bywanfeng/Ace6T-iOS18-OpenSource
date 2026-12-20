// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Offline only. Match named PLR110 snapshot records to C.11 inputs. No
//! device API, mounting, calibration, or transcription of firmware payloads.
use std::{
    collections::BTreeMap,
    env, fs,
    io::Write,
    path::{Path, PathBuf},
    process::{Command, Stdio},
};
type Data = BTreeMap<String, Vec<u8>>;
const WCN: &str = "/soc/qcom,wcn7750";
const AW: &str = "/soc/qcom,qupv3_3_geni_se@19c0000/i2c@1980000/aw_haptic@5A";
fn text(p: &Path) -> String {
    fs::read_to_string(p).unwrap_or_else(|e| panic!("read {p:?}: {e}"))
}
fn digest(data: &[u8]) -> String {
    let mut c = Command::new("shasum")
        .args(["-a", "256", "-b", "-"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    c.stdin.take().unwrap().write_all(data).unwrap();
    let out = c.wait_with_output().unwrap();
    assert!(out.status.success());
    String::from_utf8(out.stdout).unwrap()[..64].to_owned()
}
fn expected<'a>(table: &'a str, path: &str) -> &'a str {
    let mut hits = table.lines().filter_map(|line| {
        let (sha, name) = line.split_once("  ")?;
        if name.trim_start_matches("./").trim_start_matches('/') == path {
            Some(sha)
        } else {
            None
        }
    });
    let sha = hits
        .next()
        .unwrap_or_else(|| panic!("no checksum for {path}"));
    assert!(hits.all(|v| v == sha), "conflicting checksums for {path}");
    sha
}
fn checked(file: &Path, hashes: &str, path: &str) -> Vec<u8> {
    let bytes = fs::read(file).unwrap_or_else(|e| panic!("read {file:?}: {e}"));
    assert_eq!(digest(&bytes), expected(hashes, path), "{path}");
    bytes
}
fn be(data: &[u8], off: usize) -> usize {
    u32::from_be_bytes(data[off..off + 4].try_into().unwrap()) as usize
}
fn le(data: &[u8], off: usize) -> usize {
    u32::from_le_bytes(data[off..off + 4].try_into().unwrap()) as usize
}
fn name(data: &[u8]) -> &str {
    std::str::from_utf8(&data[..data.iter().position(|&x| x == 0).unwrap()]).unwrap()
}
fn fields(blob: &[u8]) -> Data {
    assert_eq!(be(blob, 0), 0xd00dfeed);
    assert_eq!(be(blob, 4), blob.len());
    assert_eq!(be(blob, 20), 17);
    let bytes = &blob[be(blob, 8)..be(blob, 8) + be(blob, 36)];
    let strings = &blob[be(blob, 12)..be(blob, 12) + be(blob, 32)];
    let mut dt = Data::new();
    let mut stack = Vec::new();
    let mut at = 0;
    loop {
        let op = be(bytes, at);
        at += 4;
        match op {
            1 => {
                let n = name(&bytes[at..]);
                at = (at + n.len() + 4) & !3;
                stack.push(n);
            }
            2 => {
                stack.pop().expect("FDT end node");
            }
            3 => {
                let size = be(bytes, at);
                let n = name(&strings[be(bytes, at + 4)..]);
                at += 8;
                let base = stack.join("/");
                let p = &bytes[at..at + size];
                at = (at + size + 3) & !3;
                if [WCN, AW]
                    .iter()
                    .any(|s| base == *s || base.starts_with(&format!("{s}/")))
                    || [
                        "wpss_region@99f00000",
                        "va_swr_master",
                        "wcd9378-codec",
                        "wcd9378-tx-slave",
                        "wcd9378-rx-slave",
                        "wcd939x-tx-slave",
                    ]
                    .contains(stack.last().unwrap())
                {
                    assert!(
                        dt.insert(format!("{base}/{n}"), p.to_vec()).is_none(),
                        "duplicate DT property"
                    );
                }
            }
            4 => {}
            9 => {
                assert!(stack.is_empty());
                break;
            }
            _ => panic!("invalid FDT tag"),
        }
    }
    dt
}
fn cells(dt: &Data, suffix: &str) -> Vec<usize> {
    let mut hits = dt.iter().filter(|(k, _)| k.ends_with(suffix));
    let (_, bytes) = hits.next().unwrap_or_else(|| panic!("missing {suffix}"));
    assert!(hits.next().is_none() && bytes.len() % 4 == 0);
    bytes.chunks(4).map(|b| be(b, 0)).collect()
}
fn props(dt: &Data, table: &str, node: &str, number: usize) {
    let marker = format!("/sys/firmware/devicetree/base{node}");
    let mut rows = BTreeMap::new();
    for l in table
        .lines()
        .skip_while(|l| *l != marker)
        .skip(1)
        .take_while(|l| !l.starts_with('/'))
    {
        let (sha, prop) = l.split_once("  ./").unwrap();
        assert!(rows.insert(format!("{node}/{prop}"), sha).is_none());
    }
    assert_eq!(rows.len(), number, "changed live property set for {node}");
    let mut names = 0;
    for (p, sha) in &rows {
        let bytes = if let Some(b) = dt.get(p) {
            b.clone()
        } else {
            // Linux sysfs synthesizes "name" for FDT nodes with a unit address.
            let n = p
                .strip_suffix("/name")
                .unwrap_or_else(|| panic!("missing {p}"));
            names += 1;
            format!(
                "{}\0",
                n.rsplit('/').next().unwrap().split('@').next().unwrap()
            )
            .into_bytes()
        };
        assert_eq!(&digest(&bytes), sha, "property mismatch at {p}");
    }
    for p in dt.keys().filter(|p| p.starts_with(&format!("{node}/"))) {
        assert!(rows.contains_key(p), "missing from stock snapshot {p}");
    }
    println!("DT {node} checked={number} including_linux_names={names}");
}
fn wifi(root: &Path, snapshot: &Path, dt: &Data, table: &str) {
    let files = root.join("device/wifi");
    let mem = cells(dt, "/wpss_region@99f00000/reg");
    assert_eq!(mem, [0, 0x99f00000, 0, 0x1900000]);
    let selected = |f: &str| {
        let folder = if matches!(f, "bdwlan.elf" | "regdb.bin") {
            "odm/etc/wifi"
        } else {
            "vendor/firmware_mnt/image"
        };
        checked(&files.join(f), table, &format!("{folder}/wcn7750/{f}"))
    };
    for f in [
        "bdwlan.elf",
        "regdb.bin",
        "phy_ucode.elf",
        "aux_ucode.elf",
        "qdss_trace_config_perf_v1.cfg",
    ] {
        let data = selected(f);
        assert!(!data.is_empty());
        if matches!(f, "bdwlan.elf" | "regdb.bin") {
            assert_eq!(
                data,
                fs::read(snapshot.join("odm/etc/wifi/wcn7750").join(f)).unwrap()
            );
        }
    }
    assert_ne!(
        expected(table, "odm/etc/wifi/wcn7750/regdb.bin"),
        expected(table, "vendor/firmware_mnt/image/wcn7750/regdb.bin")
    );
    let m = selected("wpss.mdt");
    assert_eq!(&m[..7], b"\x7fELF\x01\x01\x01");
    assert_eq!((le(&m, 28), le(&m, 42)), (52, 32 | (13 << 16)));
    let mut end = mem[1];
    let mut bytes = 0;
    for n in 0..13 {
        let p = &m[52 + 32 * n..][..32];
        if n == 0 || n == 12 {
            assert_eq!(le(p, 0), 0);
            continue;
        }
        assert_eq!(le(p, 0), 1);
        let (addr, file, size) = (le(p, 12), le(p, 16), le(p, 20));
        assert!(
            file <= size && size > 0 && addr >= end && addr + size <= mem[1] + mem[3],
            "WPSS {n}"
        );
        if n == 11 {
            assert_eq!(file, 0);
        } else {
            assert_eq!(selected(&format!("wpss.b{n:02}")).len(), file);
            bytes += file;
        }
        end = addr + size;
    }
    let ini = text(&snapshot.join("vendor/etc/wifi/wcn7750/WCNSS_qcom_cfg.ini"));
    for key in [
        "gEnable2x2=1",
        "gIPAConfig=0",
        "gEnableFlowSteering=1",
        "maxMSDUsPerRxInd=8",
        "gRxAggregationSize=512",
        "gWmiCreditCount=1",
        "gActiveMaxChannelTime=60",
        "hostscan_adaptive_dwell_mode=1",
    ] {
        assert!(ini.lines().any(|s| s.trim() == key), "{key}");
    }
    println!("07 WCN7750 16/16 stock file digests, ODM bdwlan/regdb, PT_LOAD #1-10 payload={bytes} #11 zero-only, span={:#x}",end-mem[1]);
}
#[derive(Debug, PartialEq)]
struct Library {
    base: usize,
    slots: Vec<(usize, usize)>,
}
fn library(b: &[u8]) -> Result<Library, &'static str> {
    if b.len() < 9 {
        return Err("short header");
    }
    let word = |p| u16::from_be_bytes([b[p], b[p + 1]]) as usize;
    let sum = b[2..].iter().fold(0u16, |s, &v| s.wrapping_add(v as u16));
    if sum as usize != word(0) {
        return Err("checksum");
    }
    let base = word(2);
    let first = word(5);
    if base != 0x800 || b[4] != 0x85 || first <= base + 1 || (first - base - 1) % 4 != 0 {
        return Err("809 header");
    }
    let end = base + b.len() - 4;
    if first >= end || end > 0x10000 {
        return Err("extent");
    }
    let mut cursor = first;
    let mut slots = Vec::new();
    for i in (5..first - base + 4).step_by(4) {
        let (a, z) = (word(i), word(i + 2));
        if a != cursor || z < a || z >= end {
            return Err("slot extent");
        }
        slots.push((a, z));
        cursor = z + 1;
    }
    if cursor != end {
        return Err("partial coverage");
    }
    Ok(Library { base, slots })
}
fn haptic(dt: &Data, odm: &Path, table: &str) {
    assert_eq!(cells(dt, "/aw_haptic@5A/qcom,device_id"), [809]);
    assert_eq!(cells(dt, "/aw_haptic@5A/reg"), [0x5a]);
    for (file, size, slots) in [
        ("aw8697_haptic_170.bin", 4395, 14),
        ("aw8697_haptic_170_soft.bin", 4653, 9),
    ] {
        let b = checked(
            &odm.join("firmware").join(file),
            table,
            &format!("odm/firmware/{file}"),
        );
        let l = library(&b).unwrap();
        assert_eq!((b.len(), l.slots.len()), (size, slots));
        // Exercise real inputs, including a structurally damaged table with
        // a recomputed checksum so the length guard is tested independently.
        for off in [2, 4, 5, 6, 7, 8, 9] {
            let mut copy = b.clone();
            copy[off] ^= 0x80;
            let sum = copy[2..]
                .iter()
                .fold(0u16, |s, &v| s.wrapping_add(v as u16));
            copy[..2].copy_from_slice(&sum.to_be_bytes());
            assert!(library(&copy).is_err());
        }
        let mut copy = b.clone();
        copy[0] ^= 1;
        assert_eq!(library(&copy), Err("checksum"));
        for n in 0..9 {
            assert!(library(&b[..n]).is_err());
        }
        println!("14 actuator=809 {file} size={size} base={:#x} slots={slots} first={:#x} last={:#x} malformed=17 rejected",
                 l.base,l.slots[0].0,l.slots.last().unwrap().1);
    }
}
fn xml(file: &Path, query: &str) -> String {
    let out = Command::new("xmllint")
        .args(["--nonet", "--xpath", query])
        .arg(file)
        .output()
        .unwrap();
    assert!(out.status.success(), "{file:?} {query}");
    String::from_utf8(out.stdout).unwrap().trim().to_owned()
}
fn mic(dt: &Data, snapshot: &Path, odm: &Path, table: &str) {
    for f in [
        "mixer_paths.xml",
        "resourcemanager.xml",
        "usecaseKvManager.xml",
        "audio/audio_module_config_primary.xml",
        "acdbdata/acdb_cal.acdb",
    ] {
        checked(&odm.join("etc").join(f), table, &format!("odm/etc/{f}"));
    }
    assert!(text(&snapshot.join("cards.txt")).contains("alor-mtp-wcd9378-snd-card"));
    assert!(text(&snapshot.join("pcm.txt"))
        .lines()
        .any(|s| s.starts_with("00-36: CODEC_DMA-LPAIF_RXTX-TX-3 ") && s.ends_with("capture 1")));
    for (dir, serial) in [("tx", 0x1170223), ("rx", 0x1170224)] {
        assert_eq!(
            cells(dt, &format!("/wcd9378-{dir}-slave/reg")),
            [0x10, serial]
        );
        assert_eq!(
            cells(dt, &format!("/wcd9378-codec/qcom,{dir}-slave")),
            cells(dt, &format!("/wcd9378-{dir}-slave/phandle"))
        );
    }
    assert!(dt
        .iter()
        .any(|(k, b)| k.ends_with("/va_swr_master/wcd9378-tx-slave/status") && name(b) == "ok"));
    assert!(dt.iter().any(
        |(k, b)| k.ends_with("/va_swr_master/wcd939x-tx-slave/status") && name(b) == "disabled"
    ));
    let codec = cells(dt, "/wcd9378-codec/qcom,tx_swr_ch_map");
    let ports = cells(dt, "/va_swr_master/qcom,swr-port-mapping");
    assert_eq!((codec.len(), ports.len()), (50, 42));
    let id = "//in-device[id='PAL_DEVICE_IN_HANDSET_MIC']";
    let path = "//path[@name='handset-mic' and (ctl or path)]";
    for (sku, ch, bits) in [(false, "2", "24"), (true, "1", "")] {
        let (folder, suffix) = if sku {
            ("vendor/etc/audio/sku_alor", "_alor_mtp_wcd9378.xml")
        } else {
            ("odm/etc", ".xml")
        };
        let rm = snapshot
            .join(folder)
            .join(format!("resourcemanager{suffix}"));
        let mix = snapshot.join(folder).join(format!("mixer_paths{suffix}"));
        assert_eq!(xml(&rm, &format!("count({id})")), "1");
        assert_eq!(xml(&mix, &format!("count({path})")), "1");
        for (tag, value) in [
            ("samplerate", "48000"),
            ("channels", ch),
            ("bit_width", bits),
            ("snd_device_name", "handset-mic"),
            ("back_end_name", "CODEC_DMA-LPAIF_RXTX-TX-3"),
        ] {
            assert_eq!(xml(&rm, &format!("string({id}/{tag})")), value);
        }
        if sku {
            assert_eq!(xml(&mix, &format!("string({path}/path/@name)")), "dmic3");
            continue;
        }
        // The ALSA channel control replaces tuple[4] in wcd9378_tx_connect_port.
        // Reject a raw DT-only match for ADC3 (type 48, ALSA requests type 54).
        for (adc, amic, slave, ty, default, selected, master) in
            [(1, 1, 0, 30, 46, 46, 2), (3, 4, 2, 32, 48, 54, 4)]
        {
            let row = codec
                .chunks_exact(5)
                .filter(|p| p[1] == ty)
                .collect::<Vec<_>>();
            assert_eq!(row, [&[slave, ty, 1, 0, default][..]]);
            let m = ports
                .chunks_exact(3)
                .filter(|p| p[1] == selected)
                .collect::<Vec<_>>();
            assert_eq!(m, [&[master, selected, 1][..]]);
            for (key, val) in [
                (format!("ADC{adc} ChMap"), format!("SWRM_TX{adc}_CH1")),
                (format!("ADC{adc} MUX"), format!("CH{adc}_AMIC{amic}")),
                (format!("TX{slave} MODE"), "ADC_HIFI".into()),
                (format!("AMIC{amic}_MIXER Switch"), "1".into()),
            ] {
                assert_eq!(
                    xml(&mix, &format!("string({path}/ctl[@name='{key}']/@value)")),
                    val
                );
            }
            println!("08 ODM ADC{adc} AMIC{amic} slave_id={slave} default_type={default} selected_type={selected} port={master} index={} mask=1",master-1);
        }
        for (dec, mic) in [(0, 8), (1, 0)] {
            assert_eq!(
                xml(
                    &mix,
                    &format!("string({path}/ctl[@name='TX SMIC MUX{dec}']/@value)")
                ),
                format!("SWR_MIC{mic}")
            );
            assert_eq!(
                xml(
                    &mix,
                    &format!("string({path}/ctl[@name='TX_AIF1_CAP Mixer DEC{dec}']/@value)")
                ),
                "1"
            );
        }
    }
    println!("08 backend TX-3 PCM36 capture. ODM 48k/24b/2ch and SKU 48k/mono/DMIC3 differ. Runtime selection unverified.");
}
fn main() {
    let args: Vec<_> = env::args_os().skip(1).map(PathBuf::from).collect();
    let [root, snapshot, odm] = args.as_slice() else {
        panic!("stock-peripherals ROOT ANDROID_SNAPSHOT ODM_C11_TREE")
    };
    let manifest = text(&snapshot.join("SHA256SUMS"));
    let remote = text(&snapshot.join("files.remote.sha256"));
    for f in [
        "identity.txt",
        "factory.txt",
        "haptic-id.txt",
        "pcm.txt",
        "cards.txt",
        "peripheral.txt",
        "peripheral.sha256.txt",
        "live-dt-nodes.sha256.txt",
        "files.remote.sha256",
        "vendor/lib/modules/icnss2.ko",
        "vendor/lib/modules/qca_cld3_wcn7750.ko",
        "vendor/lib/modules/oplus_bsp_haptic.ko",
        "vendor/lib/modules/wcd9378_dlkm.ko",
        "vendor/lib/modules/wcd9378_slave_dlkm.ko",
        "vendor/etc/wifi/wcn7750/WCNSS_qcom_cfg.ini",
        "odm/etc/mixer_paths.xml",
        "odm/etc/resourcemanager.xml",
        "vendor/etc/audio/sku_alor/mixer_paths_alor_mtp_wcd9378.xml",
        "vendor/etc/audio/sku_alor/resourcemanager_alor_mtp_wcd9378.xml",
        "odm/etc/wifi/wcn7750/regdb.bin",
        "odm/etc/wifi/wcn7750/bdwlan.elf",
    ] {
        let b = checked(&snapshot.join(f), &manifest, f);
        if f.contains('/') {
            assert_eq!(expected(&manifest, f), expected(&remote, f));
        }
        if f.ends_with(".ko") {
            assert_eq!(&b[..6], b"\x7fELF\x02\x01");
            assert_eq!(&b[18..20], &[183, 0]);
        }
    }
    assert_eq!(
        text(&snapshot.join("haptic-id.txt"))
            .lines()
            .collect::<Vec<_>>(),
        ["809", "24855"]
    );
    assert_eq!(
        text(&snapshot.join("factory.txt")).lines().next(),
        Some("24855")
    );
    let id = text(&snapshot.join("identity.txt"));
    for s in ["PLR110", "SM8845", "PLR110_17.0.1.200(CN01)", "_a"] {
        assert!(id.lines().any(|l| l == s));
    }
    let live = text(&snapshot.join("peripheral.txt"));
    for s in ["/sys/class/net/wlan0/device/driver=/sys/bus/platform/drivers/icnss2","/sys/class/net/wlan0/mtu=1500","qca_cld3_wcn7750",
       "/sys/bus/i2c/devices/16-005a/driver=/sys/bus/i2c/drivers/aw_haptic","/sys/bus/i2c/devices/16-005a/driver/module=/sys/module/oplus_bsp_haptic",
       "/sys/bus/soundwire/devices/wcd9378-slave.1001170223 /sys/bus/soundwire/drivers/wcd9378-slave",
       "/sys/bus/soundwire/devices/wcd9378-slave.1001170224 /sys/bus/soundwire/drivers/wcd9378-slave"]{
        assert!(live.lines().any(|l|l==s),"{s}");
    }
    let dt = fields(&fs::read(root.join("device/live.dtb")).unwrap());
    let records = text(&snapshot.join("live-dt-nodes.sha256.txt"));
    props(&dt, &records, AW, 21);
    props(&dt, &records, WCN, 65);
    let table = text(&snapshot.join("peripheral.sha256.txt"));
    wifi(root, snapshot, &dt, &table);
    mic(&dt, snapshot, odm, &table);
    haptic(&dt, odm, &table);
    println!("PASS PLR110 C.11 static inputs only. No image, link, playback, capture, or vibration verdict.");
}
