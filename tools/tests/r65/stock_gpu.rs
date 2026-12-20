// SPDX-License-Identifier: BSD-2-Clause-Patent
//! PLR110 C.11 offline evidence comparison. No device commands. The only
//! subprocesses are local hashing and read-only ELF symbol/disassembly tools.
use std::{
    collections::{BTreeMap as Map, BTreeSet as Set},
    env, fs,
    io::Write,
    path::Path,
    process::{Command, Stdio},
    str,
};

const GPU: &str = "/soc/qcom,kgsl-3d0@3d00000";
const GMU: &str = "/soc/qcom,gmu@3d37000";
const SPI: &str = "/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/hbp_spi@0";
const PANEL: &str = "/qcom,mdss_dsi_panel_AA607_P_7_A0020_dsc_cmd";
const CANDIDATE: &str = "5b4bb2b509bdb505";
const IMAGE: &str = "af4e6cd86afa75d3622d69e85432439f1bc2f2c80a62fe5eb4b8cba777e76431";
fn output(c: &mut Command) -> String {
    let out = c.output().expect("running local tool");
    assert!(out.status.success(), "command failed {c:?}");
    String::from_utf8(out.stdout).unwrap()
}
fn read(p: &Path) -> String {
    fs::read_to_string(p).unwrap_or_else(|e| panic!("{} {e}", p.display()))
}
fn file_hash(p: &Path) -> String {
    output(Command::new("shasum").args(["-a", "256"]).arg(p))
        .split_whitespace()
        .next()
        .unwrap()
        .to_string()
}
fn hash(bytes: &[u8]) -> String {
    let mut c = Command::new("openssl")
        .args(["dgst", "-sha256", "-binary"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    c.stdin.take().unwrap().write_all(bytes).unwrap();
    let o = c.wait_with_output().unwrap();
    assert!(o.status.success() && o.stdout.len() == 32);
    o.stdout.iter().map(|v| format!("{v:02x}")).collect()
}
fn w(a: &[u8]) -> u32 {
    u32::from_be_bytes(a.try_into().unwrap())
}
fn be_at(a: &[u8], at: usize) -> u32 {
    w(&a[at..at + 4])
}
fn cells(a: &[u8]) -> Vec<u32> {
    assert_eq!(a.len() % 4, 0);
    a.chunks_exact(4).map(w).collect()
}
fn cstr(b: &[u8]) -> &str {
    str::from_utf8(&b[..b.iter().position(|x| *x == 0).unwrap()]).unwrap()
}
struct Dt(Map<String, Vec<u8>>);
impl Dt {
    fn parse(data: &[u8]) -> Self {
        assert!(data.len() >= 40 && be_at(data, 0) == 0xd00dfeed && be_at(data, 20) >= 17);
        let total = be_at(data, 4) as usize;
        assert!(total <= data.len());
        let a = be_at(data, 8) as usize;
        let b = be_at(data, 12) as usize;
        let end = a + be_at(data, 36) as usize;
        assert!(a >= 40 && end <= total && b >= end && b + be_at(data, 32) as usize <= total);
        let structure = &data[a..end];
        let names = &data[b..b + be_at(data, 32) as usize];
        let mut props = Map::new();
        let mut stack: Vec<&str> = Vec::new();
        let mut i = 0;
        loop {
            let tag = be_at(structure, i);
            i += 4;
            match tag {
                1 => {
                    let name = cstr(&structure[i..]);
                    assert!(!name.contains('/'));
                    stack.push(name);
                    i = (i + name.len() + 4) & !3;
                }
                2 => {
                    stack.pop().unwrap();
                }
                3 => {
                    let n = be_at(structure, i) as usize;
                    let key = cstr(&names[be_at(structure, i + 4) as usize..]);
                    i += 8;
                    let path = stack.join("/");
                    let val = &structure[i..i + n];
                    // Do not retain command lines, serials or unrelated properties.
                    if path.starts_with(GPU)
                        || path == GMU
                        || path == SPI
                        || path.contains(PANEL)
                        || path.ends_with("/synaptics@0")
                        || path.ends_with("/hbp@0")
                    {
                        assert!(
                            props
                                .insert(format!("{path}/{key}"), val.to_vec())
                                .is_none(),
                            "duplicate property"
                        );
                    }
                    i = (i + n + 3) & !3;
                }
                4 => {}
                9 => {
                    assert!(stack.is_empty());
                    break;
                }
                _ => panic!("invalid FDT token"),
            }
        }
        Self(props)
    }
    fn prop(&self, node: &str, field: &str) -> &[u8] {
        let k = format!("{node}/{field}");
        self.0.get(&k).unwrap_or_else(|| panic!("missing {k}"))
    }
    fn num(&self, node: &str, field: &str) -> u32 {
        w(self.prop(node, field))
    }
    fn suffix(&self, suffix: &str) -> String {
        let mut m = self
            .0
            .keys()
            .filter_map(|k| k.rsplit_once('/').map(|x| x.0))
            .filter(|x| x.ends_with(suffix))
            .collect::<Set<_>>();
        assert_eq!(m.len(), 1, "ambiguous or missing {suffix}");
        m.pop_first().unwrap().to_string()
    }
    fn verify_nodes(&self, manifest: &str) {
        let mut on = None;
        let mut seen = Set::new();
        let mut names = 0;
        let mut n = [0; 2];
        let mut fail = vec![];
        for row in manifest.lines() {
            if let Some(node) = row.strip_prefix("/sys/firmware/devicetree/base") {
                on = match node {
                    GPU => Some((GPU, 0)),
                    SPI => Some((SPI, 1)),
                    _ => None,
                };
                continue;
            }
            let Some((node, k)) = on else { continue };
            let (digest, tail) = row.split_once("  ./").unwrap();
            let key = format!("{node}/{tail}");
            assert!(seen.insert(key.clone()), "duplicate {key}");
            if let Some(val) = self.0.get(&key) {
                n[k] += 1;
                if digest != hash(val) {
                    fail.push(key);
                }
            } else if key.ends_with("/name") {
                // OF synthesizes the unit name without the @address in sysfs.
                let name = key.rsplit('/').nth(1).unwrap().split('@').next().unwrap();
                names += 1;
                if digest != hash(format!("{name}\0").as_bytes()) {
                    fail.push(key);
                }
            } else {
                fail.push(key);
            }
        }
        let missing = self
            .0
            .keys()
            .filter(|p| (p.starts_with(GPU) || p.starts_with(SPI)) && !seen.contains(*p))
            .collect::<Vec<_>>();
        assert!(
            fail.is_empty() && missing.is_empty() && n[0] > 119 && n[1] >= 9,
            "mismatch={fail:?},missing={missing:?}"
        );
        println!(
            "live DT SHA comparisons: KGSL={} HBP_SPI={} OF name fields={} mismatch=0",
            n[0], n[1], names
        );
    }
}
fn field<'a>(line: &'a str, k: &str) -> &'a str {
    let mut p = line.split(k);
    p.next();
    let v = p.next().unwrap_or_else(|| panic!("missing {k}"));
    assert!(p.next().is_none(), "duplicate {k}");
    v.split([',', ' ', '}']).next().unwrap()
}
fn rate(v: &str) -> u32 {
    let x = v.parse::<f64>().unwrap();
    assert!(x.is_finite() && x > 0.0 && (x - x.round()).abs() < 0.001);
    x.round() as u32
}
fn unique<'a>(s: &'a str, k: &str) -> &'a str {
    let mut it = s.lines().filter_map(|line| line.trim().strip_prefix(k));
    let v = it.next().unwrap_or_else(|| panic!("missing {k}"));
    assert!(it.next().is_none(), "duplicate {k}");
    v.trim()
}
fn sys<'a>(s: &'a str, k: &str) -> &'a str {
    unique(s, &format!("/sys/class/kgsl/kgsl-3d0/{k}="))
}
fn list(v: &str) -> Vec<u32> {
    v.split_whitespace().map(|x| x.parse().unwrap()).collect()
}
fn cpp_array(s: &str, k: &str) -> Vec<u32> {
    let row = unique(s, k);
    let values = row.split_once("= {").unwrap().1.strip_suffix("};").unwrap();
    cpp_values(values)
}
fn cpp_values(s: &str) -> Vec<u32> {
    s.split(',')
        .map(|x| {
            let z = x.trim().strip_suffix('u').unwrap();
            if let Some(hex) = z.strip_prefix("0x") {
                u32::from_str_radix(hex, 16).unwrap()
            } else {
                z.parse().unwrap()
            }
        })
        .collect()
}
fn compare_opp(dt: &Dt, g: &str, extra: &str, cpp: &str, ddr: &str) {
    assert_eq!(sys(g, "gpu_model"), "Adreno829");
    let fps = list(sys(g, "gpu_available_frequencies"));
    let mhz = list(sys(extra, "freq_table_mhz"));
    assert_eq!(fps.len(), 17);
    assert_eq!(mhz.len(), fps.len());
    assert_eq!(sys(g, "num_pwrlevels"), fps.len().to_string());
    assert!(fps.windows(2).all(|a| a[0] > a[1]));
    let levels = cpp
        .split_once("ace6t_a829_levels[] = {")
        .unwrap()
        .1
        .split_once("};")
        .unwrap()
        .0;
    let rows = levels
        .lines()
        .filter(|l| !l.is_empty())
        .map(|s| {
            cpp_values(
                s.trim()
                    .strip_prefix('{')
                    .unwrap()
                    .strip_suffix("},")
                    .unwrap(),
            )
        })
        .collect::<Vec<_>>();
    let base = format!("{GPU}/qcom,gpu-pwrlevel-bins/qcom,gpu-pwrlevels-0");
    assert_eq!(rows.len(), fps.len());
    for (i, row) in rows.iter().enumerate() {
        let path = format!("{base}/qcom,gpu-pwrlevel@{i}");
        let expected = [
            "reg",
            "qcom,gpu-freq",
            "qcom,level",
            "qcom,bus-min",
            "qcom,bus-freq",
            "qcom,bus-max",
            "qcom,acd-level",
        ]
        .map(|x| dt.num(&path, x));
        assert_eq!(row, &expected);
        assert_eq!(row[0], i as u32);
        assert_eq!(row[1], fps[i]);
        assert_eq!(row[1], mhz[i] * 1_000_000);
        assert!(row[3] <= row[4] && row[4] <= row[5] && row[5] < 11);
    }
    for (arr, node, prop) in [
        ("gmu_freq_table", GMU, "qcom,gmu-freq-table"),
        ("gpu_irqs", GPU, "interrupts"),
        ("gmu_irqs", GMU, "interrupts"),
        ("ddr_bus", GPU, "qcom,bus-table-ddr"),
        ("cnoc_bus", GPU, "qcom,bus-table-cnoc"),
    ] {
        assert_eq!(
            cpp_array(cpp, &format!("static const uint32_t ace6t_a829_{arr}[")),
            cells(dt.prop(node, prop))
        );
    }
    let initial = dt.num(&base, "qcom,initial-pwrlevel");
    assert_eq!(sys(g, "default_pwrlevel"), initial.to_string());
    assert_eq!(
        unique(cpp, "static const uint32_t ace6t_a829_initial_level = "),
        format!("{initial}u;")
    );
    let index = unique(ddr, "constexpr unsigned desktopIndex = ")
        .strip_suffix(';')
        .unwrap()
        .parse::<usize>()
        .unwrap();
    assert!(ddr.contains("1u, 17u-desktopIndex, level.bus_level") && ddr.contains("1u, 1u, 1u};"));
    println!("KGSL: {} OPP x 7 DT/R64 fields match; Android Hz and MHz lists match. DDR, CNOC, GMU and GPU/GMU IRQ tables match C.11 DT.",rows.len());
    println!(
        "MHz: {mhz:?}. Android snapshot GPU={}Hz, default={initial}, preemption={}",
        sys(g, "gpuclk"),
        sys(g, "preemption")
    );
    for k in [
        "clock_mhz",
        "pwrscale",
        "dcvs_mode",
        "touch_wake",
        "wake_timeout",
        "ifpc",
        "hwcg",
        "thermal_pwrlevel",
    ] {
        print!("{k}={} ", sys(extra, k));
    }
    println!();
    println!(
        "R64 votes only (no readback): initial HFI index=1; desktop P{}={}MHz HFI index={} DDR={}",
        index,
        mhz[index],
        rows.len() - index,
        rows[index][4]
    );
}
fn latency_group(chunk: &[&str], mode_id: &str, active: &str, render: &str) -> [u64; 2] {
    assert_eq!(chunk.len(), 7);
    assert_eq!(chunk[2], format!("mActiveModeId={mode_id}"));
    assert_eq!(chunk[3], format!("mActiveSfDisplayMode={active}"));
    assert_eq!(chunk[4], format!("mActiveRenderFrameRate={render}"));
    let uptime = |s: &str| {
        let mut a = s.split_whitespace();
        let x = a.next().unwrap().parse::<f64>().unwrap();
        assert!(x > 0.0 && x.is_finite() && a.count() == 1);
        x
    };
    assert!(uptime(chunk[0]) <= uptime(chunk[6]));
    let periods = [chunk[1].parse().unwrap(), chunk[5].parse().unwrap()];
    assert!(periods.iter().all(|&x| x > 0));
    periods
}
fn display(dt: &Dt, g: &str, d: &str, s: &str) {
    let panel = dt.suffix(PANEL);
    assert_eq!(
        cstr(dt.prop(&panel, "qcom,mdss-dsi-panel-type")),
        "dsi_cmd_mode"
    );
    assert!(g.contains("P_7") && g.contains("A0020"));
    let te = cells(dt.prop(&panel, "qcom,platform-te-gpio"));
    let mode_root = format!("{panel}/qcom,mdss-dsi-display-timings/");
    let mut modes = Set::new();
    for k in dt.0.keys() {
        if !k.starts_with(&mode_root) || !k.ends_with("/qcom,mdss-dsi-panel-framerate") {
            continue;
        }
        let n = k.rsplit_once('/').unwrap().0;
        let u = |name| dt.num(n, name);
        let mode = (
            u("qcom,mdss-dsi-panel-width"),
            u("qcom,mdss-dsi-panel-height"),
            u("qcom,mdss-dsi-panel-framerate"),
        );
        assert!(modes.insert(mode));
        println!(
            "DSI {}x{} {}Hz cmd clockrate={} transfer_us={} te_width_us={} timing_default={}",
            mode.0,
            mode.1,
            mode.2,
            u("qcom,mdss-dsi-panel-clockrate"),
            u("qcom,mdss-mdp-transfer-time-us"),
            u("qcom,dsi-mode-te-width-us"),
            dt.0.contains_key(&format!("{n}/qcom,mdss-dsi-timing-default"))
        );
    }
    let lines = g.split_once("/sys/class/drm/card0-DSI-1/modes=").unwrap().1;
    let mut reported = Set::new();
    for line in lines.lines().take_while(|l| !l.is_empty()) {
        let dims = line
            .strip_suffix("cmd")
            .unwrap()
            .split('x')
            .map(|v| v.parse::<u32>().unwrap())
            .collect::<Vec<_>>();
        assert_eq!(dims.len(), 3);
        assert!(reported.insert((dims[0], dims[1], dims[2])));
    }
    assert_eq!(reported, modes);
    assert_eq!(modes.len(), 5);
    println!(
        "Panel GPIO={} QSync min={}Hz; DRM modes agree. TE activity not measured.",
        te[1],
        dt.num(&panel, "qcom,mdss-dsi-qsync-min-refresh-rate")
    );
    let id = unique(d, "mActiveModeId=");
    let active = unique(d, "mActiveSfDisplayMode=");
    let render = unique(d, "mActiveRenderFrameRate=");
    let mut sf = Map::new();
    let mut sfids = Set::new();
    for row in d
        .lines()
        .map(str::trim)
        .filter(|l| l.starts_with("DisplayModeRecord{"))
    {
        let mode = field(row, "mMode={id=");
        let sfid = field(row, "sfModeId=");
        let hz = rate(field(row, "fps="));
        assert_eq!(hz, rate(field(row, "vsync=")));
        assert!(sfids.insert(sfid));
        let dims = (rate(field(row, "width=")), rate(field(row, "height=")), hz);
        assert!(sf.insert(mode, (sfid, dims)).is_none());
    }
    let active_dims = (
        rate(field(active, "width=")),
        rate(field(active, "height=")),
        rate(field(active, "vsyncRate=")),
    );
    assert_eq!(sf[id], (field(active, "{id="), active_dims));
    let mut all = modes.clone();
    for &(_, _, hz) in &modes {
        all.insert((1080, 2378, hz));
    }
    assert_eq!(sf.len(), all.len());
    assert_eq!(sf.values().map(|v| v.1).collect::<Set<_>>(), all);
    let samples = s
        .lines()
        .map(str::trim)
        .filter(|l| !l.starts_with('/'))
        .collect::<Vec<_>>();
    assert_eq!(samples.len(), 35);
    let periods = samples
        .chunks(7)
        .flat_map(|c| latency_group(c, id, active, render))
        .collect::<Vec<_>>();
    println!(
        "Framework modes={} active={} SF={} dimensions={}x{} vsync={}Hz active_render={render}Hz",
        sf.len(),
        id,
        sf[id].0,
        active_dims.0,
        active_dims.1,
        active_dims.2
    );
    println!("--latency header_ns before/after 5 separate queries={periods:?}; pacesetter period per AOSP, no layer frames, no panel FPS.");
}
fn manifest_hash<'a>(manifest: &'a str, name: &str) -> &'a str {
    let suffix = format!("  {name}");
    let mut rows = manifest
        .lines()
        .filter_map(|line| line.strip_suffix(&suffix));
    let v = rows.next().unwrap_or_else(|| panic!("absent {name}"));
    assert!(
        rows.next().is_none() && v.len() == 64 && v.as_bytes().iter().all(u8::is_ascii_hexdigit)
    );
    v
}
fn verify_module(path: &Path, defined: &[&str], caller: &str, targets: &[&str]) {
    let tools = env::var_os("PLR_CLANG_BIN").expect("source env.sh");
    let tools = Path::new(&tools);
    let syms = output(
        Command::new(tools.join("llvm-nm"))
            .args(["--defined-only", "--format=posix"])
            .arg(path),
    );
    let text = syms
        .lines()
        .filter_map(|s| {
            let mut words = s.split_whitespace();
            let name = words.next()?;
            matches!(words.next()?, "T" | "t").then_some(name)
        })
        .collect::<Set<_>>();
    for name in defined {
        assert!(text.contains(name), "missing function {name}");
    }
    let asm = output(
        Command::new(tools.join("llvm-objdump"))
            .args([
                "--no-show-raw-insn",
                &format!("--disassemble-symbols={caller}"),
                "--reloc",
            ])
            .arg(path),
    );
    assert!(asm.contains(&format!("<{caller}>:")));
    for target in targets {
        assert!(
            asm.lines().any(|line| line.contains("R_AARCH64_CALL26")
                && line.split_whitespace().last() == Some(*target)),
            "missing {caller}->{target}"
        );
    }
    println!(
        "{}: {} definitions, {caller} -> {} (ELF, not runtime)",
        path.file_name().unwrap().to_string_lossy(),
        defined.len(),
        targets.join(", ")
    );
}
fn touch(dt: &Dt, iso: &Path, build: &Path, pkg: &Path) {
    let tp = dt.suffix("/synaptics@0");
    let core = dt.suffix("/hbp@0");
    assert_eq!(cstr(dt.prop(&tp, "device,chip_name")), "synaptics-s3910");
    assert_eq!(dt.num(&core, "hbp,devices"), dt.num(&tp, "phandle"));
    assert_eq!(dt.num(&tp, "device,attached_bus"), dt.num(SPI, "phandle"));
    assert_eq!(cells(dt.prop(&tp, "device,resolution")), [20352, 44800]);
    assert_eq!(cells(dt.prop(&tp, "irq-gpio")), [42, 55, 8200]);
    assert_eq!(dt.num(SPI, "bus,spi-mode"), 0);
    assert_eq!(dt.num(SPI, "spi-max-frequency"), 19000000);
    let transport = read(&pkg.join("PlrTouchTransport.cpp"));
    let gpi = read(&pkg.join("PlrGpi.cpp"));
    for pattern in [
        "nanoseconds_to_absolutetime(1000000ULL,&step);",
        "expires=start+8*step;",
        "poll.pause(4);",
        "poll.pause(2);",
        "geni_spi_set_clock(&spi,10000000,hz,select)",
    ] {
        assert!(transport.contains(pattern), "missing {pattern}");
    }
    assert!(gpi.contains("ceiling=10000000;"));
    let parser = iso.join("work/board/pinned/UniXNU-ace6t-ios27/board/package/S3910.c");
    let display = build.join("NativeLegacyDisplay.cpp");
    let manifest = read(&build.join("build.json"));
    for p in [
        &parser,
        &display,
        &pkg.join("PlrGpi.cpp"),
        &pkg.join("PlrTouchTransport.cpp"),
    ] {
        assert!(
            manifest.contains(&file_hash(p)),
            "missing build input {}",
            p.display()
        );
    }
    assert!(read(&parser).contains("format[] = {0x18,8, 1, 6,8, 7,8, 8,16, 9,16, 3,0};"));
    let geometry = read(&pkg.join("PlrDisplay.hpp"));
    assert!(
        geometry.contains("geometry{1272,2800,1290,2796")
            && geometry.contains("reduced{1080,2378,1290,2796")
    );
    let legacy = read(&display);
    for pattern in [
        "PE_parse_boot_argn(\"vsync\",&hz,sizeof(hz))",
        "if(!hz || hz>240 || !primary || !bootMapping || vsyncTimer)return;",
        "if(primary && hz>60 && hz<=240)native_legacy_set_refresh_properties(this);",
    ] {
        assert!(legacy.contains(pattern));
    }
    println!("R64 geometry 1272x2800 or 1080x2378 -> donor 1290x2796. No vsync boot argument. Legacy weak implementation gated.");
    println!("HBP -> S3910 -> SPI4, IRQ GPIO55, coordinates 20352x44800, DT max 19MHz. R64 cap 10MHz, poll absolute 1ms up to 8ms, fallbacks 4/2ms. No sensor timestamp or rate in selected format.");
}
fn main() {
    let args = env::args_os().collect::<Vec<_>>();
    assert_eq!(args.len(), 3, "stock_gpu PROJECT_ROOT STOCK_SNAPSHOT");
    let root = Path::new(&args[1]);
    let snap = Path::new(&args[2]);
    let iso = root.join("work/r64-scratch/isolated");
    let archive = iso.join("work/full74/out").join(CANDIDATE);
    let build =
        iso.join("port-full74/out/plr110/ios-18.6.2-22G100/plr110_ios18/tree/build/plr-touch");
    let a829 = archive.join("source/A829");
    let pkg = archive.join("source/device/package");
    let pins = read(&snap.join("SHA256SUMS"));
    for name in [
        "gpu.txt",
        "display.txt",
        "latency.txt",
        "display-samples.txt",
        "driver.sha256.txt",
        "live-dt-nodes.sha256.txt",
        "android_manifest.txt",
        "identity.txt",
        "vendor/lib/modules/msm_kgsl.ko",
        "vendor/lib/modules/msm_drm.ko",
        "vendor/lib/modules/oplus_bsp_tp_hbp_syna_s3910.ko",
    ] {
        assert_eq!(
            file_hash(&snap.join(name)),
            manifest_hash(&pins, &format!("./{name}")),
            "changed {name}"
        );
    }
    assert!(read(&snap.join("identity.txt"))
        .lines()
        .any(|l| l == "PLR110_17.0.1.200(CN01)"));
    assert!(read(&snap.join("android_manifest.txt")).starts_with("PLR110_11.C.11_"));
    let boot = read(&archive.join("boot.json"));
    for k in [
        CANDIDATE,
        IMAGE,
        "\"plr-a829=1\"",
        "\"plr-a829-uc=1\"",
        "\"plr-spi4=1\"",
    ] {
        assert!(boot.contains(k), "missing {k}");
    }
    assert!(!boot.contains("vsync="));
    assert_eq!(file_hash(&archive.join("boot.img")), IMAGE);
    println!("PLR110 C.11 Android 17 snapshot 11 SHA matches, R64 {CANDIDATE} {IMAGE}");
    let d = read(&snap.join("driver.sha256.txt"));
    let a = read(&a829.join("manifest.json"));
    for name in [
        "gen80900_gmu.bin",
        "gen80900_aqe.fw",
        "gen80900_sqe.fw",
        "gen80900_zap.mbn",
    ] {
        let sha = file_hash(&root.join("device/gpu").join(name));
        assert_eq!(sha, manifest_hash(&d, &format!("/vendor/firmware/{name}")));
        assert!(a.contains(&format!("\"{name}\": \"{sha}\"")));
    }
    for name in ["Ace6tA829GmuDdr.cpp", "Ace6tA829GpuInputs.h"] {
        let sha = file_hash(&a829.join(name));
        assert!(a.contains(&format!("\"{name}\": \"{sha}\"")));
        assert_eq!(sha, file_hash(&build.join("plr-a829").join(name)));
    }
    let blob = root.join("device/live.dtb");
    let dtsha = file_hash(&blob);
    assert_eq!(
        dtsha,
        "201ae28584eec500a306f1048991a139e1fe5d30a8cd9f0677e42a27d524c36b"
    );
    println!("GPU firmware: 4 files Android/local/R64 manifest match. Whole DTB equality={} (node comparison follows)",dtsha==manifest_hash(&d,"/sys/firmware/fdt"));
    let dt = Dt::parse(&fs::read(blob).unwrap());
    dt.verify_nodes(&read(&snap.join("live-dt-nodes.sha256.txt")));
    let g = read(&snap.join("gpu.txt"));
    let samples = read(&snap.join("display-samples.txt"));
    compare_opp(
        &dt,
        &g,
        &samples,
        &read(&a829.join("Ace6tA829GpuInputs.h")),
        &read(&a829.join("Ace6tA829GmuDdr.cpp")),
    );
    assert_eq!(read(&snap.join("latency.txt")).trim(), "16666667");
    display(&dt, &g, &read(&snap.join("display.txt")), &samples);
    touch(&dt, &iso, &build, &pkg);
    let modules = snap.join("vendor/lib/modules");
    verify_module(
        &modules.join("msm_kgsl.ko"),
        &[
            "gen8_hwsched_dcvs_set",
            "gen8_hwsched_submit_drawobj",
            "gen8_hwsched_create_hw_fence",
            "gen8_hwsched_set_dcvs_profile",
            "kgsl_pwrscale_update",
            "kgsl_devfreq_target",
        ],
        "gen8_hwsched_dcvs_set",
        &[
            "adreno_gmu_bus_ab_quantize",
            "gen8_hfi_send_cmd_async",
            "gen8_hwsched_fault",
            "gmu_core_rdpm_mx_freq_update",
        ],
    );
    verify_module(
        &modules.join("msm_drm.ko"),
        &[
            "sde_encoder_phys_cmd_te_rd_ptr_irq",
            "sde_encoder_phys_cmd_te_assert_irq",
            "sde_encoder_phys_cmd_te_deassert_irq",
            "sde_encoder_phys_cmd_pp_tx_done_irq",
            "sde_encoder_phys_cmd_wr_ptr_irq",
            "sde_encoder_phys_cmd_wait_for_commit_done",
        ],
        "sde_encoder_phys_cmd_te_rd_ptr_irq",
        &["sde_encoder_get_disp_op"],
    );
    verify_module(
        &modules.join("oplus_bsp_tp_hbp_syna_s3910.ko"),
        &[
            "syna_get_touch_points",
            "syna_get_frame",
            "syna_get_irq_reason",
            "syna_tcm_preserve_touch_report_config",
            "syna_tcm_parse_touch_report",
            "syna_tcm_v1_read_message",
        ],
        "syna_get_touch_points",
        &["syna_tcm_parse_touch_report"],
    );
    println!("PASS offline input, table and branch checks only.");
}
#[cfg(test)]
mod tests {
    use super::*;
    const VALID: [&str; 7] = [
        "14.2 45.1",
        "16666667",
        "mActiveModeId=6",
        "mActiveSfDisplayMode=display",
        "mActiveRenderFrameRate=120.00001",
        "8333333",
        "14.3 45.8",
    ];
    fn group(v: &[&str]) -> [u64; 2] {
        latency_group(v, "6", "display", "120.00001")
    }
    #[test]
    fn non_atomic_change() {
        assert_eq!(group(&VALID), [16666667, 8333333]);
    }
    #[test]
    #[should_panic]
    fn backwards() {
        let mut v = VALID;
        v.swap(0, 6);
        group(&v);
    }
    #[test]
    #[should_panic]
    fn partial_sample() {
        group(&VALID[..6]);
    }
    #[test]
    #[should_panic]
    fn mismatched_id() {
        let mut v = VALID;
        v[2] = "mActiveModeId=5";
        group(&v);
    }
    #[test]
    #[should_panic]
    fn invalid_period() {
        let mut v = VALID;
        v[5] = "0";
        group(&v);
    }
    #[test]
    #[should_panic]
    fn duplicate_hash() {
        let mut r = format!("{}  ./a\n", "0".repeat(64));
        r.push_str(&r.clone());
        manifest_hash(&r, "./a");
    }
    #[test]
    #[should_panic]
    fn duplicate_mode() {
        field("x=4,x=5", "x=");
    }
    #[test]
    #[should_panic]
    fn malformed_blob() {
        Dt::parse(&[0u8; 8]);
    }
    #[test]
    #[should_panic]
    fn fake_integer() {
        rate("119.90");
    }
    #[test]
    fn tolerance() {
        assert_eq!(rate("120.00001"), 120);
    }
}
