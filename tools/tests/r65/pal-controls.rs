// Offline replay of selected, hash-locked C.11 arm64 PAL code using Unicorn 2.
// Runs the original instructions. External mixer/stdio/libc calls are finite
// in-memory fixtures. Nothing is sent to an Android service, DSP, or device.
use std::{
    env,
    ffi::c_void,
    fs,
    io::Write,
    path::Path,
    process::{Command, Stdio},
    ptr,
};
type Cpu = *mut c_void;
extern "C" {
    fn uc_open(arch: i32, mode: i32, out: *mut Cpu) -> i32;
    fn uc_close(cpu: Cpu) -> i32;
    fn uc_mem_map(cpu: Cpu, addr: u64, n: usize, perms: u32) -> i32;
    fn uc_mem_read(cpu: Cpu, addr: u64, data: *mut u8, n: usize) -> i32;
    fn uc_mem_write(cpu: Cpu, addr: u64, data: *const u8, n: usize) -> i32;
    fn uc_reg_read(cpu: Cpu, reg: i32, v: *mut u64) -> i32;
    fn uc_reg_write(cpu: Cpu, reg: i32, v: *const u64) -> i32;
    fn uc_emu_start(cpu: Cpu, begin: u64, until: u64, timeout: u64, count: usize) -> i32;
}
const X0: i32 = 199;
const PC: i32 = 260;
const LR: i32 = 2;
const SP: i32 = 4;
const TPIDR_EL0: i32 = 262;
const OBJ: u64 = 0x201000;
const PROTECTION: u64 = 0x20b000;
const RX_MIID: u64 = 0x171fc4;
const UPDATE_SP: u64 = 0x110a90;
const HANDOFF: u64 = 0x110b88;
const VEC: u64 = 0x203000;
const TMP: u64 = 0x204000;
const MIXER: u64 = 0x206000;
const ARENA: u64 = 0x207000;
const RET: u64 = 0x122ffc;
const F0_CTL: u64 = MIXER + 8;
const FILE: u64 = 0x208000;
const INSTANCE_MASK: u64 = 0x1700b0;
const MULTI: u64 = 0x172319;
const MIID: u32 = 0x40cc; // reference graph for offline layout comparison only
fn digest(data: &[u8]) -> String {
    let mut c = Command::new("/usr/bin/shasum")
        .args(["-a", "256"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    c.stdin.take().unwrap().write_all(data).unwrap();
    let out = c.wait_with_output().unwrap();
    assert!(out.status.success());
    String::from_utf8(out.stdout).unwrap()[..64].to_owned()
}
fn pinned(path: &Path, expected: &str) -> Vec<u8> {
    let b = fs::read(path).unwrap();
    assert!(digest(&b) == expected, "digest mismatch {}", path.display());
    b
}
fn records(data: &[u8]) -> Option<[u32; 2]> {
    if data.len() != 20 {
        return None;
    }
    let mut r = [0; 2];
    for (i, field) in data.chunks_exact(10).enumerate() {
        let s = std::str::from_utf8(field).ok()?;
        let n = s.trim_start_matches(' ').parse::<u32>().ok()?;
        if format!("{n:10}") != s {
            return None;
        }
        r[i] = n;
    }
    Some(r)
}
fn cal(root: &Path, name: &str) -> [u32; 2] {
    let key = format!("./mnt/vendor/persist/media/{name}");
    let manifest = fs::read_to_string(root.join("files.remote.sha256")).unwrap();
    let entries: Vec<_> = manifest
        .lines()
        .filter_map(|l| {
            let mut p = l.split_ascii_whitespace();
            let h = p.next()?;
            if p.next()? == key && p.next().is_none() {
                Some(h)
            } else {
                None
            }
        })
        .collect();
    assert_eq!(entries.len(), 1);
    let b = pinned(&root.join(&key), entries[0]);
    records(&b).expect("expected exact pair of right aligned decimal words")
}
struct Pal {
    cfg: [Option<&'static str>; 2],
    seen_keys: Vec<usize>,
    cpu: Cpu,
    data: [[u32; 2]; 2],
    reads: Vec<(usize, usize)>,
    file: Option<(usize, Option<usize>)>,
    locked: bool,
    ctl: bool,
    alloc: usize,
}
impl Drop for Pal {
    fn drop(&mut self) {
        unsafe {
            uc_close(self.cpu);
        }
    }
}
impl Pal {
    fn map(&self, base: u64, n: usize, p: u32) {
        assert_eq!(unsafe { uc_mem_map(self.cpu, base, n, p) }, 0)
    }
    fn read(&self, base: u64, n: usize) -> Vec<u8> {
        let mut b = vec![0; n];
        assert_eq!(unsafe { uc_mem_read(self.cpu, base, b.as_mut_ptr(), n) }, 0);
        b
    }
    fn byte(&self, p: u64) -> u8 {
        self.read(p, 1)[0]
    }
    fn word(&self, p: u64) -> u32 {
        u32::from_le_bytes(self.read(p, 4).try_into().unwrap())
    }
    fn write(&self, base: u64, b: &[u8]) {
        assert_eq!(
            unsafe { uc_mem_write(self.cpu, base, b.as_ptr(), b.len()) },
            0
        )
    }
    fn w32(&self, p: u64, v: u32) {
        self.write(p, &v.to_le_bytes())
    }
    fn w64(&self, p: u64, v: u64) {
        self.write(p, &v.to_le_bytes())
    }
    fn reg(&self, r: i32) -> u64 {
        let mut v = 0;
        assert_eq!(unsafe { uc_reg_read(self.cpu, r, &mut v) }, 0);
        v
    }
    fn set(&self, r: i32, v: u64) {
        assert_eq!(unsafe { uc_reg_write(self.cpu, r, &v) }, 0)
    }
    fn new(elf: &[u8], data: [[u32; 2]; 2], multi: bool, ctl: bool) -> Self {
        let mut cpu = ptr::null_mut();
        assert_eq!(unsafe { uc_open(2, 0, &mut cpu) }, 0);
        let p = Pal {
            cfg: [None, None],
            seen_keys: vec![],
            cpu,
            data,
            reads: vec![],
            file: None,
            locked: false,
            ctl,
            alloc: 0,
        };
        for (addr, span, bytes, perm) in [
            (0x21000, 0x18000, 0x18000, 1),
            (0x110000, 0x1000, 0x1000, 5),
            (0x116000, 0xd000, 0xd000, 5),
            (0x16c000, 0x4000, 0x32d8, 3),
            (0x170000, 0x6000, 0xad8, 3),
        ] {
            p.map(addr as u64, span, perm);
            p.write(addr as u64, &elf[addr..addr + bytes]);
        }
        p.map(0x200000, 0x20000, 3);
        // ELF relocations for these methods only. pal_log_lvl points to a zero byte.
        for (from, to) in [
            (0x16d4b0, 0x209000),
            (0x16d770, RX_MIID),
            (0x16d858, 0x172c31),
            (0x16d878, 0x1725e0),
            (0x16d908, INSTANCE_MASK),
            (0x16d918, MULTI),
            (0x16d910, 0x172318),
            (0x16c790, 0x11c520),
            (0x16c6c0, 0x11a7d4),
        ] {
            p.w64(from, to)
        }
        assert_eq!(p.byte(MULTI), 0);
        assert_eq!(p.byte(INSTANCE_MASK), 255);
        if multi {
            p.write(MULTI, &[1]);
        }
        p.set(TPIDR_EL0, 0x20a000);
        p.w64(0x20a028, 0x6c6f63616c);
        // Legacy calibrationInfoInit fixture, one instance with two devices.
        // See the report for each field's static source and its evidence limits.
        p.w64(OBJ, 0x16c6b8);
        p.w64(PROTECTION, 0x16ca68);
        p.w64(PROTECTION + 0x538, OBJ);
        p.w32(RX_MIID, MIID);
        p.w64(OBJ + 0xb70, MIXER);
        p.w32(OBJ + 0xb80, 2);
        p.w32(OBJ + 0xb84, 1);
        p.write(OBJ + 0xb88, &[1]);
        p.w64(OBJ + 0xb90, VEC);
        p.w64(OBJ + 0xb98, VEC + 72);
        p.w64(OBJ + 0xba0, VEC + 72);
        // Execute the three original immediate-load/store instructions in
        // calibrationInfoInit, not the surrounding OS discovery routine.
        p.set(SP, 0x21ff00);
        assert_eq!(unsafe { uc_emu_start(p.cpu, 0x117840, 0x11784c, 0, 4) }, 0);
        assert_eq!(p.reg(PC), 0x11784c);
        let (min, max) = (p.word(0x21ff58), p.word(0x21ff5c));
        assert_eq!((min, max), (150, 1900));
        for idx in 0u32..2 {
            for (k, v) in [idx, 5100, 7300, 0, 0, 6000, min, max, 0x34 + idx]
                .into_iter()
                .enumerate()
            {
                p.w32(VEC + 36 * idx as u64 + 4 * k as u64, v);
            }
        }
        p
    }
    fn call(&mut self, entry: u64, args: &[u64]) -> u32 {
        self.invoke(OBJ, entry, args, RET)
    }
    fn config(&mut self, mask: Option<&'static str>, multi: Option<&'static str>) {
        self.cfg = [mask, multi];
        self.seen_keys.clear();
        assert_eq!(self.invoke(0x20c000, 0x121fbc, &[0x20d000, 64], RET), 0);
        assert_eq!(self.seen_keys, [0, 1]);
    }
    fn invoke(&mut self, object: u64, entry: u64, args: &[u64], until: u64) -> u32 {
        self.set(SP, 0x21ff00);
        self.set(LR, RET);
        self.set(X0, object);
        for k in 0..7 {
            self.set(X0 + 1 + k as i32, args.get(k).copied().unwrap_or(0));
        }
        let mut start = entry;
        for _ in 0..300 {
            let rc = unsafe { uc_emu_start(self.cpu, start, until, 0, 10000) };
            let pc = self.reg(PC);
            if pc == until && rc == 0 {
                assert!(!self.locked && self.file.is_none());
                if until == RET {
                    assert_eq!(self.reg(SP), 0x21ff00);
                }
                return self.reg(X0) as u32;
            }
            assert!(
                rc == 8,
                "unexpected Unicorn stop {rc} at {pc:x} entry {entry:x}"
            );
            let (a, b, c) = (self.reg(X0), self.reg(X0 + 1), self.reg(X0 + 2));
            start = self.reg(LR);
            match pc {
                0x168510 | 0x168db0 => {
                    assert!(a == 0x20c000 && entry == 0x121fbc);
                    let key = match b {
                        0x3574b => 0,
                        0x36c74 => 1,
                        _ => panic!("unexpected key"),
                    };
                    if pc == 0x168db0 {
                        assert!(self.cfg[key].take().is_some());
                        self.set(X0, 0);
                    } else {
                        self.seen_keys.push(key);
                        assert!(c == 0x20d000 && self.reg(X0 + 3) == 64);
                        if let Some(value) = self.cfg[key] {
                            assert!(value.len() < 64);
                            self.write(c, value.as_bytes());
                            self.write(c + value.len() as u64, &[0]);
                            self.set(X0, value.len() as u64);
                        } else {
                            self.set(X0, u32::MAX as u64);
                        }
                    }
                }
                0x168210 => {
                    assert_eq!(a, 0x20d000);
                    self.set(
                        X0,
                        self.read(a, 64).iter().position(|v| *v == 0).unwrap() as u64,
                    );
                }
                0x168d98 => {
                    assert!(b == 0 && c == 10 && self.byte(a) & 1 == 0);
                    let n = self.byte(a) as usize / 2;
                    assert!((1..=3).contains(&n));
                    let x = self.read(a + 1, n);
                    let v = std::str::from_utf8(&x).unwrap().parse::<u8>().unwrap();
                    self.set(X0, v as u64);
                }
                0x168dc8 => {
                    assert!(
                        a == 0x20d000 && ((b == 0x2bdc6 && c == 5) || (b == 0x29894 && c == 4))
                    );
                    self.set(
                        X0,
                        u64::from(self.read(a, c as usize) != self.read(b, c as usize)),
                    );
                }
                0x168390 => {
                    // missing stream negative fixture only
                    assert!(entry == UPDATE_SP && until == RET && a == RX_MIID && c == 0xc0000029);
                    self.set(X0, u32::MAX as u64);
                }
                0x169c50 => start = 0x11888c, // extractCalibrationVal
                0x169d10 => start = 0x118a1c, // checkF0CaliResult
                0x169cf8 => start = 0x1181b0, // updateCalibrationValue
                0x169d88 => start = 0x121718, // payloadMultiCmd
                0x169d58 => start = 0x11cd58, // payloadDspCmd
                0x168240 | 0x168258 => {
                    assert_eq!(a, OBJ + 0xbf0);
                    assert_eq!(self.locked, pc == 0x168258);
                    self.locked = !self.locked;
                }
                0x1689c0 => {
                    assert_eq!(a, MIXER);
                    self.set(
                        X0,
                        match b {
                            0x3566b => 0, // TFA Calibration absent
                            0x2e0e7 => {
                                if self.ctl {
                                    F0_CTL
                                } else {
                                    0
                                }
                            } // TFA F0 Calibration
                            _ => panic!("unmodelled mixer ctl"),
                        },
                    );
                }
                0x169fe0 => {
                    assert_eq!(a, F0_CTL);
                    self.set(X0, 2);
                }
                0x168a80 => {
                    assert_eq!(b, 0x2c056); // rb
                    let key = match a {
                        0x2c02f => 0,
                        0x2b6c8 => 1,
                        _ => panic!("unknown input"),
                    };
                    assert!(self.file.replace((key, None)).is_none());
                    self.set(X0, FILE);
                }
                0x169f20 => {
                    assert!(a == FILE && (b == 0 || b == 10) && c == 0);
                    self.file.as_mut().unwrap().1 = Some((b / 10) as usize);
                    self.set(X0, 0);
                }
                0x169f38 => {
                    assert!(a == FILE && b == 0x258f4); // %10d, validated at input
                    let (which, n) = self.file.as_mut().unwrap();
                    let pos = (*which, n.take().unwrap());
                    self.reads.push(pos);
                    self.w32(c, self.data[pos.0][pos.1]);
                    self.set(X0, 1);
                }
                0x168a98 => {
                    assert!(a == FILE && self.file.take().is_some());
                    self.set(X0, 0);
                }
                0x16a040 => {
                    assert!(a == 0 && b > 0 && b <= 256 && self.alloc == 0);
                    self.alloc = b as usize;
                    self.set(X0, ARENA);
                }
                0x16bb58 => {
                    assert!(c <= 256);
                    self.write(a, &vec![b as u8; c as usize]);
                }
                0x16bb10 => {
                    assert!(c <= 256);
                    self.write(a, &self.read(b, c as usize));
                }
                _ => panic!("unexpected external pc={pc:x} caller={start:x}"),
            }
        }
        panic!("call limit")
    }
    fn validate(&mut self, re: [u32; 2], f0: [u32; 2]) -> (u32, [u32; 2], [u32; 2]) {
        for i in 0..2 {
            self.w32(TMP + 4 * i, re[i as usize]);
            self.w32(TMP + 16 + 4 * i, f0[i as usize]);
        }
        self.write(TMP + 8, &[0xcc; 8]);
        self.write(TMP + 24, &[0xcc; 8]);
        let rc = self.call(0x120648, &[TMP, TMP + 8, TMP + 16, TMP + 24]);
        (
            rc,
            [self.word(TMP + 8), self.word(TMP + 12)],
            [self.word(TMP + 24), self.word(TMP + 28)],
        )
    }
    fn payload(&mut self) -> Vec<u8> {
        // Stop at the caller's first Device::updateCustomPayload call site.
        // No delivery, success return or audio transport is emulated.
        self.invoke(PROTECTION, UPDATE_SP, &[], HANDOFF);
        assert!(
            self.reg(X0) == PROTECTION
                && self.reg(X0 + 1) == ARENA
                && self.reg(X0 + 2) as usize == self.alloc
        );
        self.read(ARENA, self.alloc)
    }
}
// Independent verification of every byte. This is an assertion-only routine:
// the vendor-program output is never exported to any device or file.
fn check_payload(b: &[u8], re: [u32; 2], f0: &[u32]) {
    assert!(f0.len() <= 2);
    let mut raw = vec![];
    if !f0.is_empty() {
        raw.extend([0, 0x80, 0x15, 0, 0, 1 + f0.len() as u8, 0, 0x81, 0x1c]);
        for n in f0 {
            raw.extend(&(*n << 11).to_be_bytes()[1..]);
        }
        raw.extend([0, 0, 3]);
    }
    raw.extend([0, 0x81, 5]);
    for n in re {
        raw.extend(&((n << 16) / 1000).to_be_bytes()[1..]);
    }
    if !f0.is_empty() {
        raw.extend([0, 0, 0]);
    }
    let mut expected = vec![];
    for n in [MIID, 0x1800b921, (raw.len() as u32 + 3) & !3, 0] {
        expected.extend(n.to_le_bytes());
    }
    expected.extend(raw);
    expected.resize((expected.len() + 7) & !7, 0);
    assert_eq!(expected.len(), b.len());
    for (i, (&a, &e)) in b.iter().zip(&expected).enumerate() {
        assert!(a == e, "CAL payload mismatch at index {i}");
    }
}
fn verify_cnt(cnt: &[u8]) {
    let le16 = |p: usize| u16::from_le_bytes(cnt[p..p + 2].try_into().unwrap());
    let le32 = |p: usize| u32::from_le_bytes(cnt[p..p + 4].try_into().unwrap());
    let desc = |p| {
        let v = le32(p);
        (v >> 24, (v & 0xffffff) as usize)
    };
    let name = |p| {
        let (k, o) = desc(p);
        assert_eq!(k, 3);
        cnt[o..].split(|v| *v == 0).next().unwrap()
    };
    assert_eq!(&cnt[..6], b"PM3_01");
    assert_eq!(cnt.len(), le32(6) as usize);
    assert_eq!(le16(40), 2);
    for i in 0..2 {
        let (k, off) = desc(46 + 4 * i);
        assert_eq!(k, 0);
        assert_eq!(cnt[off + 2], 0x34 + i as u8);
        assert_eq!(name(off + 8), if i == 0 { b"P" } else { b"S" });
        let mut route = [None, None];
        let mut profiles = vec![];
        for j in 0..cnt[off] as usize {
            let (kind, pos) = desc(off + 12 + 4 * j);
            if kind == 1 {
                assert_eq!(le16(pos + 2), 0x1234);
                profiles.push(name(pos + 4));
            }
            if kind == 16 && profiles.is_empty() {
                let slot = match le16(pos + 2) {
                    0x2183 => 0,
                    0x2203 => 1,
                    _ => continue,
                };
                assert!(route[slot].replace(le16(pos)).is_none());
            }
        }
        let profile: &[u8] = if i == 0 { b"speaker" } else { b"speakerR" };
        assert!(profiles.contains(&profile));
        assert_eq!(route, [Some(i as u16); 2]);
    }
}
// Verify the immutable snapshot and the correspondence between DT, module
// binding, and server-supplied speaker metadata. A shared timestamp does not
// establish a common writer, freshness, or eligibility for playback.
fn verify_local(d: &Path) {
    let manifest = fs::read_to_string(d.join("SHA256SUMS")).unwrap();
    for name in [
        "identity.txt",
        "android_manifest.txt",
        "bindings.txt",
        "speaker-facts.txt",
        "peripheral.txt",
        "cali_info.txt",
        "files.remote.sha256",
        "mnt/vendor/persist/media/tfa_cali.bin",
        "mnt/vendor/persist/media/tfa_cali_f0.bin",
        "vendor/lib64/libopluspal.so",
        "odm/firmware/tfa98xx.cnt",
        "odm/lib64/libtfa98xx.so",
        "vendor/lib/modules/oplus_audio_tfa98xx_v6.ko",
        "odm/etc/resourcemanager.xml",
        "odm/etc/mixer_paths.xml",
    ] {
        let key = format!("./{name}");
        let mut matches = manifest.lines().filter_map(|l| {
            let mut it = l.split_ascii_whitespace();
            let h = it.next()?;
            if it.next()? == key && it.next().is_none() {
                Some(h)
            } else {
                None
            }
        });
        let h = matches.next().expect("missing snapshot entry");
        assert!(matches.next().is_none());
        let p = d.join(name);
        assert!(
            p.symlink_metadata().unwrap().file_type().is_file()
                && p.metadata().unwrap().permissions().readonly()
        );
        pinned(&p, h);
    }
    let src = |name: &str| fs::read_to_string(d.join(name)).unwrap();
    let id = src("identity.txt");
    assert!(
        id.lines().any(|s| s == "PLR110_17.0.1.200(CN01)")
            && src("android_manifest.txt")
                .lines()
                .any(|s| s.starts_with("PLR110_11.C.11_"))
    );
    assert!(src("bindings.txt")
        .lines()
        .any(|s| s == "/sys/module/oplus_audio_tfa98xx_v6/initstate=live"));
    let devs = src("peripheral.txt");
    let facts = src("speaker-facts.txt");
    assert!(facts.lines().any(|s| s == "/dev/tfa98xx absent"));
    for i in 0..2 {
        let addr = 0x34 + i;
        assert!(devs.lines().any(|s| s
            == format!(
            "/sys/bus/i2c/devices/20-00{addr:x}/driver/module=/sys/module/oplus_audio_tfa98xx_v6"
        )));
        for (key, n) in [
            ("reg", addr),
            ("tfa_channel", i),
            ("tfa_min_range", 5100),
            ("tfa_max_range", 7300),
            ("is_use_freq", 1),
        ] {
            assert!(facts
                .lines()
                .any(|s| s == format!("{addr:x} {key}  00 00 {:02x} {:02x}", n >> 8, n & 255)));
        }
    }
    let mut stamps = vec![];
    for name in ["tfa_cali.bin", "tfa_cali_f0.bin"] {
        let prefix = format!("/mnt/vendor/persist/media/{name} ");
        let line = facts.lines().find(|l| l.starts_with(&prefix)).unwrap();
        let fields: Vec<_> = line.split_ascii_whitespace().collect();
        assert!(fields.len() == 7 && fields[2] == "20" && fields[6] == "600");
        stamps.push(fields[3].parse::<u64>().unwrap());
    }
    assert!(stamps[0] > 0 && stamps[0] == stamps[1]);
    println!("Snapshot local entries=15, Android C.11, both drivers bound v6, /dev/tfa98xx absent, file mtimes equal.");
}
fn check_reference(header: &Path, b: &[u8]) {
    let h = String::from_utf8(pinned(
        header,
        "b88d6b2be223b92858e74bccff2992a1254930b2fa01c92b982c272951657861",
    ))
    .unwrap();
    assert!(h.contains("kTfaProtection = 0x40cc;"));
    let body = h
        .split_once("kTfaParameters[] = {")
        .unwrap()
        .1
        .split_once("};")
        .unwrap()
        .0;
    let mut words = vec![];
    for tok in body.split(',').map(str::trim).filter(|s| !s.is_empty()) {
        let n = if tok == "kTfaProtection" {
            MIID
        } else if let Some(hex) = tok.strip_prefix("0x") {
            u32::from_str_radix(hex, 16).unwrap()
        } else {
            tok.parse::<u32>().unwrap()
        };
        words.extend(n.to_le_bytes());
    }
    assert_eq!(words.len(), 88);
    assert_eq!(b.len(), 48);
    for i in 0..48 {
        if (25..28).contains(&i) || (34..40).contains(&i) {
            continue;
        }
        assert!(b[i] == words[16 + i], "template mismatch offset {i}");
    }
    println!("R64 static kTfaParameters first record matches PAL at 39/39 non-calibration bytes. MIID supplied by fixture.");
}
fn check_sources(d: &Path, dts: &Path) {
    let cnt = pinned(
        &d.join("odm/firmware/tfa98xx.cnt"),
        "9f8487bf4a07d86272c22e2b0984f6abe5f55d391af869182bd547a6dd017fd5",
    );
    verify_cnt(&cnt);
    pinned(
        &d.join("odm/lib64/libtfa98xx.so"),
        "b4193b895c564cf393b801636a346b001c295744f50570bd1b31238bfac83710",
    );
    pinned(
        &d.join("vendor/lib/modules/oplus_audio_tfa98xx_v6.ko"),
        "2ad89706ef423571687a82f40c7789699fe1638646e67cbe384d0776cf49ae21",
    );
    let xml = String::from_utf8(pinned(
        &d.join("odm/etc/resourcemanager.xml"),
        "7fa059a84143fc1641c55fe2766e86984a56ff900a0f6b37ca8d03dbfba20f09",
    ))
    .unwrap();
    assert!(xml.contains("key=\"oplus_speaker_id\" value=\"1\""));
    assert!(!xml.contains("speaker_has_multiF0") && !xml.contains("tfa_enabled_f0_inst"));
    let mixer = String::from_utf8(pinned(
        &d.join("odm/etc/mixer_paths.xml"),
        "8c2297e0020c82900b053e5cd68989d1687f0f49655b0bc843fc5e862971423c",
    ))
    .unwrap();
    for (key, v) in [
        ("mmi-speaker-left", 1),
        ("mmi-speaker-right", 2),
        ("speaker", 3),
    ] {
        let part = mixer
            .split_once(&format!("<path name=\"{key}\">"))
            .unwrap()
            .1
            .split_once("</path>")
            .unwrap()
            .0;
        assert!(part.contains(&format!("\"TFA_CHIP_SELECTOR\" value=\"{v}\"")));
    }
    let dt = String::from_utf8(pinned(
        dts,
        "0d43f123c5a81bd45ce327512caea994635daa6cc6bea59f0e534d1ba57b412b",
    ))
    .unwrap();
    let info = fs::read_to_string(d.join("cali_info.txt")).unwrap();
    for i in 0..2 {
        let addr = 0x34 + i;
        let node = dt
            .split_once(&format!("tfa98xx@{addr:x} {{"))
            .unwrap()
            .1
            .split_once("};")
            .unwrap()
            .0;
        for (k, v) in [
            ("is_use_freq", 1),
            ("tfa_channel", i),
            ("reg", addr),
            ("tfa_min_range", 5100),
            ("tfa_max_range", 7300),
            ("tfa_default_mohm", 6000),
        ] {
            assert!(node.contains(&format!("{k} = <0x{v:02x}>;")));
        }
        assert!(info.lines().nth(i) == Some(format!("0x{addr:x}, {i}, 5100, 7300").as_str()));
    }
    println!("C.11 static pins verified. 0x34 idx0 P speaker L slots 0/0, 0x35 idx1 S speakerR R slots 1/1.");
}
fn boundary(p: &mut Pal, multi: bool) -> usize {
    let mut count = 0;
    for i in 0..2 {
        for val in [5099, 5100, 5101, 7299, 7300, 7301] {
            let mut re = [6000; 2];
            re[i] = val;
            let (rc, rv, _) = p.validate(re, [600, 700]);
            let ok = val > 5100 && val < 7300;
            assert!(rv[i] == u32::from(ok) && (rc == 0) == ok);
            count += 1;
        }
        for val in [0, 149, 150, 151, 299, 300, 1322, 1323, 1899, 1900, 1901] {
            let mut f = [600, 700];
            f[i] = val;
            let (rc, _, fv) = p.validate([6000; 2], f);
            let checked = i == 0 || multi;
            let ok = val > 150 && val < 1900;
            assert_eq!(rc == 0, !checked || ok);
            assert_eq!(fv[i], if checked { u32::from(ok) } else { 0xcccccccc });
            count += 1;
        }
    }
    count
}
fn check_records() {
    let sample = b"      1261         0";
    assert_eq!(records(sample), Some([1261, 0]));
    for i in 0..sample.len() {
        assert!(records(&sample[..i]).is_none());
    }
    let mut extended = sample.to_vec();
    extended.push(b' ');
    assert!(records(&extended).is_none());
    for i in 0..sample.len() {
        for replacement in [b'\n', 0, b'+', b'-', b'\t', 0xff] {
            let mut damaged = *sample;
            damaged[i] = replacement;
            assert!(records(&damaged).is_none());
        }
    }
    assert!(records(b"      1261        00").is_none());
    assert!(records(b"4294967296         0").is_none());
    println!("Record syntax negative cases=143");
}
fn main() {
    let arg = env::args_os().nth(1).expect("stock snapshot directory");
    let dt = env::args_os().nth(2).expect("device/live.dts");
    let header = env::args_os().nth(3).expect("Ace6tSpeakerProtection.h");
    let d = Path::new(&arg);
    check_records();
    verify_local(d);
    let elf = pinned(
        &d.join("vendor/lib64/libopluspal.so"),
        "7a7dac7ef21611276909e567e66a82d967e57e4c95e50db72484556f5285d9cd",
    );
    check_sources(d, Path::new(&dt));
    let data = [cal(d, "tfa_cali.bin"), cal(d, "tfa_cali_f0.bin")];
    extra(d, &elf, data);
    assert!(
        data[0].iter().all(|v| (5101..7300).contains(v))
            && (300..=1322).contains(&data[1][0])
            && data[1][1] == 0
    );
    println!("Both snapshot files match remote manifest. Re in open interval, F0_0 in conservative range, F0_1 exact padded zero.");
    let mut cases = 0;
    for multi in [false, true] {
        let mut p = Pal::new(&elf, data, multi, true);
        p.call(0x1181b0, &[]);
        let count = p.call(0x118cb0, &[1]);
        let f0 = p.call(0x11c470, &[0]);
        let f1 = p.call(0x11c470, &[1]);
        assert!(f0 == data[1][0] && f1 == data[1][usize::from(multi)]);
        let (v, rv, fv) = p.validate(data[0], data[1]);
        let mut reads = vec![(0, 0), (0, 1), (1, 0)];
        if multi {
            reads.extend([(1, 1), (1, 0), (1, 1)]);
        }
        assert_eq!(p.reads, reads);
        assert_eq!(p.byte(OBJ + 0xb68), 1);
        assert_eq!(p.byte(OBJ + 0xb69), 0);
        assert_eq!(count, 1 + u32::from(multi));
        assert_eq!(p.byte(OBJ + 0xc90), u8::from(!multi));
        assert_eq!(p.call(0x11b3d4, &[]), u32::from(!multi));
        assert_eq!(v, if multi { u32::MAX } else { 0 });
        assert_eq!(rv, [1; 2]);
        assert_eq!(fv, [1, if multi { 0 } else { 0xcccccccc }]);
        for i in 0..2 {
            assert!(p.word(VEC + 36 * i as u64 + 16) == (data[0][i] << 16) / 1000);
        }
        assert!(p.word(OBJ + 0xba8) == data[1][0] << 11 && p.word(OBJ + 0xbac) == 0);
        let b = p.payload();
        // Multi + zero is a rejection case even though PAL can serialize a duplicate.
        check_payload(&b, data[0], &[data[1][0]; 2][..count as usize]);
        if !multi {
            check_reference(Path::new(&header), &b);
        }
        assert_eq!(p.reads.len(), if multi { 12 } else { 3 });
        println!("snapshot multi={multi} initial_reads={reads:?} f0_words={count} calibrated={} validation={} payload={} param={} identical=true",p.byte(OBJ+0xc90),v as i32,b.len(),p.word(ARENA+8));
        cases += boundary(&mut p, multi);
    }
    println!("validateReAndF0 boundary/cross-channel cases={cases}");
    let synth = [[5678, 6543], [620, 730]];
    let mut absent = Pal::new(&elf, synth, false, true);
    absent.w32(RX_MIID, 0);
    absent.invoke(PROTECTION, UPDATE_SP, &[], RET);
    assert!(absent.reads.is_empty() && absent.alloc == 0);
    println!("No MIID, stream lookup fails: no reads or payload. Other cases stop at Device::updateCustomPayload call site.");
    for (multi, ctl, mask) in [
        (true, true, 255u8),
        (false, true, 255),
        (false, false, 255),
        (false, true, 0),
    ] {
        let mut p = Pal::new(&elf, synth, multi, ctl);
        p.write(INSTANCE_MASK, &[mask]);
        let b = p.payload(); // uncalibrated on entry, includes automatic update
        let n = if ctl && mask != 0 {
            1 + usize::from(multi)
        } else {
            0
        };
        check_payload(&b, synth[0], &synth[1][..n]);
        println!("fixture multi={multi} F0_ctl={ctl} mask={mask} reads={:?} f0_words={n} payload={} param={} identical=true",p.reads,b.len(),p.word(ARENA+8));
    }
    // In the single-F0 read path the internal calibrated flag tracks Re.
    // It must not replace the separate, stricter factory range checks.
    for f in [0, 150, 1900] {
        let mut p = Pal::new(&elf, [synth[0], [f, 0]], false, true);
        let b = p.payload();
        assert_eq!(p.call(0x11b3d4, &[]), 1);
        assert_eq!(p.validate(synth[0], [f, 0]).0, u32::MAX);
        check_payload(
            &b,
            synth[0],
            if f == 0 {
                &[]
            } else {
                std::slice::from_ref(&f)
            },
        );
        println!(
            "negative single-F0 fixture Hz={f} isCalibrated=1 validate=-1 payload={} param={}",
            b.len(),
            p.word(ARENA + 8)
        );
    }
    println!("Offline PAL instruction replay only. No device, DSP delivery, or amplifier safety verdict.");
}

fn extra(d: &Path, elf: &[u8], data: [[u32; 2]; 2]) {
    let mut sidecars = env::args_os().skip(4).map(std::path::PathBuf::from);
    let r = sidecars.next().expect("audio-route snapshot");
    let c = sidecars.next().expect("audio-ctl snapshot");
    let s = sidecars.next().expect("audio-sku snapshot");
    assert!(sidecars.next().is_none());
    for (dir, sha, n) in [
        (
            &c,
            "a0b9c871fc827953dc3767249af4e8a3afc3017b6136864d1a1c1f7b35beff0a",
            4,
        ),
        (
            &r,
            "918de2ef95e94ec53e2d67f04ba83698889ce7d402e93bb59dde4bb1b1b79064",
            9,
        ),
        (
            &s,
            "6f2a7619b5b264ce4e90d0e593eb9e0c25cb2729c91a1973db2bbb215639852d",
            3,
        ),
    ] {
        let m = String::from_utf8(pinned(&dir.join("SHA256SUMS"), sha)).unwrap();
        assert_eq!(m.lines().count(), n);
        for l in m.lines() {
            let (h, name) = l.split_once("  ").unwrap();
            let p = dir.join(name);
            assert!(p.symlink_metadata().unwrap().is_file());
            pinned(&p, h);
        }
        let id = fs::read_to_string(dir.join("android.txt")).unwrap();
        assert_eq!(id.lines().next(), Some("PLR110"));
        assert_eq!(
            id.lines().nth(1),
            fs::read_to_string(d.join("android_manifest.txt"))
                .unwrap()
                .lines()
                .next()
        );
        assert_eq!(id.lines().nth(2), Some("_a"));
    }
    for l in fs::read_to_string(r.join("files.remote.sha256"))
        .unwrap()
        .lines()
    {
        let (h, name) = l.split_once("  ").unwrap();
        pinned(&r.join(name), h);
    }
    let check = |txt: &str, name: &str, root: &Path| {
        let h = digest(&fs::read(root.join(name)).unwrap());
        assert!(
            txt.lines()
                .filter(|l| *l == format!("{h}  /{name}"))
                .count()
                == 1
        );
    };
    let pre = fs::read_to_string(c.join("android.txt")).unwrap();
    let post = fs::read_to_string(c.join("readback.txt")).unwrap();
    for name in [
        "mnt/vendor/persist/media/tfa_cali.bin",
        "mnt/vendor/persist/media/tfa_cali_f0.bin",
    ] {
        check(&pre, name, d);
        check(&post, name, d);
    }
    let ctl = fs::read_to_string(c.join("named.txt")).unwrap();
    let def = fs::read_to_string(c.join("default.txt")).unwrap();
    assert_eq!(ctl.trim_end(),"TFA F0 Calibration: 0 0 (dsrange 0->65535)\nf0 rc=0\nInvalid mixer control: TFA Calibration\nre rc=2");
    assert_eq!(
        def.trim_end(),
        "TFA Default Impedance: 6000 6000 (dsrange 0->65535)\ndefault rc=0"
    );
    let sku = fs::read_to_string(s.join("android.txt")).unwrap();
    let card = "alor-mtp-wcd9378-snd-card";
    assert!(
        pre.contains(card)
            && fs::read_to_string(r.join("android.txt"))
                .unwrap()
                .contains(card)
    );
    assert!(
        pre.contains("ro.boot.product.vendor.sku=alor\n")
            && pre.contains("ro.boot.product.hardware.sku=7\n")
            && sku.lines().nth(3) == Some("alor")
    );
    let inputs = fs::read_to_string(s.join("inputs.txt")).unwrap();
    for lib in ["vendor/lib64/libar-pal.so", "vendor/lib64/libaudioroute.so"] {
        check(&inputs, lib, &r);
    }
    check(&inputs, "vendor/lib64/libopluspal.so", d);
    let pal = fs::read(r.join("vendor/lib64/libar-pal.so")).unwrap();
    for (off, key) in [
        (0x25d96, "ro.boot.product.vendor.sku"),
        (0x228da, "%s%s"),
        (0x2b4b7, "/vendor/etc/audio/sku_"),
    ] {
        assert!(pal[off..].starts_with(format!("{key}\0").as_bytes()));
    }
    let paths = fs::read_to_string(s.join("paths.txt")).unwrap();
    assert!(paths.contains("ls: /proc/audio_config/path: No such file or directory"));
    assert_eq!(
        paths.lines().filter(|l| l.starts_with("absent ")).count(),
        8
    );
    for path in [
        "odm/etc/mixer_paths.xml",
        "odm/etc/resourcemanager.xml",
        "vendor/etc/audio/sku_alor/mixer_paths_alor_mtp_wcd9378.xml",
        "vendor/etc/audio/sku_alor/resourcemanager_alor_mtp_wcd9378.xml",
    ] {
        check(&paths, path, d);
        let xml = fs::read_to_string(d.join(path)).unwrap();
        assert!(!xml.contains("speaker_has_multiF0") && !xml.contains("tfa_enabled_f0_inst"));
    }
    println!("Extra files checked=16/16, route/SKU libraries match, controls=3/3, both pre/post file digests match stock. Four candidate XML files have neither key.");
    for (mask, multi, expected_mask, enabled) in [
        (None, None, 255, false),
        (Some("0"), None, 0, false),
        (Some("1"), Some("false"), 1, false),
        (Some("2"), Some("TRUE"), 2, false),
        (Some("255"), Some("true"), 255, true),
        (None, Some("yes"), 255, true),
        (None, Some("trueX"), 255, false),
        (Some("3"), Some("no"), 3, false),
    ] {
        let mut p = Pal::new(elf, data, false, true);
        p.config(mask, multi);
        assert_eq!(p.byte(INSTANCE_MASK), expected_mask);
        assert_eq!(p.byte(MULTI), enabled as u8);
        let b = p.payload();
        let words = if expected_mask & 1 == 0 {
            0
        } else {
            1 + usize::from(enabled)
        };
        check_payload(&b, data[0], &[data[1][0]; 2][..words]);
        assert!(p.reads.iter().any(|v| v.0 == 1) == (words > 0));
        println!("PAL setter args mask={mask:?} multi={multi:?} -> mask={expected_mask} multi={enabled} F0_words={words} param={}",p.word(ARENA+8));
    }
    let mut p = Pal::new(elf, data, false, true);
    p.config(Some("2"), Some("yes"));
    p.config(None, None);
    assert!(p.byte(MULTI) == 1 && p.byte(INSTANCE_MASK) == 2);
    p.config(None, Some("false"));
    assert!(p.byte(MULTI) == 1 && p.byte(INSTANCE_MASK) == 2);
    println!("PAL setter sequence yes/2 then missing then false/missing retains multi=1 mask=2. This is a synthetic override counterexample.");
}
