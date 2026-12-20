// SPDX-License-Identifier: MIT
// Offline evidence only. No hardware I/O, no pointer dereference, no playback grant.
use std::{
    env, fs,
    io::{self, Read},
    path::Path,
    process::Command,
};
fn snapshot(d: &Path, name: &str, sha: &str) -> Vec<u8> {
    let f = d.join(name);
    let r = Command::new("shasum")
        .args(["-a", "256"])
        .arg(&f)
        .output()
        .unwrap();
    assert!(r.status.success() && r.stdout.starts_with(sha.as_bytes()));
    fs::read(f).unwrap()
}
fn word(d: &[u8], a: usize) -> u32 {
    u32::from_le_bytes(d[a..a + 4].try_into().unwrap())
}
fn words(d: &[u8], checks: &[(usize, u32)]) {
    for &(a, v) in checks {
        assert_eq!(word(d, a), v, "offset {a:#x}");
    }
}
fn take(input: &mut impl Read, n: usize) -> Vec<u8> {
    let mut b = vec![0; n];
    input.read_exact(&mut b).unwrap();
    b
}
fn contains(b: &[u8], s: &str) -> bool {
    b.windows(s.len()).any(|v| v == s.as_bytes())
}
fn graph(data: &[u8], vi: bool) -> bool {
    let (mi, module, id, ctrl, links) = if vi {
        (0x120, 0x1700b912, 0x4032, 0x218, 1)
    } else {
        (0x128, 0x1700b911, 0x40cc, 0x2c8, 3)
    };
    if data.len() != if vi { 608 } else { 3072 }
        || word(data, mi) != module
        || word(data, mi + 4) != id
    {
        return false;
    }
    let props = [
        1,
        0x08001061,
        if vi { 52 } else { 148 },
        0,
        links,
        0x4032,
        0x80000000,
        0x40cc,
        0x80000000,
        2,
        0x08001062,
        8,
        1,
        0x08001231,
        0x0800136f,
        4,
        1,
    ];
    props
        .iter()
        .enumerate()
        .all(|(j, &v)| word(data, ctrl + j * 4) == v)
}
// Diagnostic decoder for one *internal* IMCL command after the framework
// header. The payload is a DSP-side buffer reference, never a sample index.
fn imcl(b: &[u8]) -> Option<u32> {
    if b.len() != 12 || word(b, 0) != 0x1800b92f || word(b, 4) != 4 {
        return None;
    }
    let addr = word(b, 8);
    (addr != 0).then_some(addr)
}
fn tchip(word: u32) -> i32 {
    ((word << 23) as i32) >> 23
}
fn main() {
    let p = env::args_os().nth(1).expect("Android snapshot");
    let d = Path::new(&p);
    let tx = snapshot(
        d,
        "odm/lib/rfsa/adsp/libtfadsp_sb5_5_tx.so",
        "081d21f6e322df95094d265a1b3267fd7631ae67c80b79448f2a81b79039398c",
    );
    let rx = snapshot(
        d,
        "odm/lib/rfsa/adsp/libtfadsp_sb5_5_rx.so",
        "32fd5ab0135b1e4f537d532dd4771219859506a7e8c031d387aec0217cc6ec45",
    );
    let pal = snapshot(
        d,
        "vendor/lib64/libopluspal.so",
        "7a7dac7ef21611276909e567e66a82d967e57e4c95e50db72484556f5285d9cd",
    );
    let ko = snapshot(
        d,
        "vendor/lib/modules/oplus_audio_tfa98xx_v6.ko",
        "2ad89706ef423571687a82f40c7789699fe1638646e67cbe384d0776cf49ae21",
    );
    assert!(contains(&ko, "tfa986x_tfa_status"));
    let mut input = io::stdin().lock();
    assert_eq!(tx, take(&mut input, 13484), "different TX");
    assert_eq!(rx, take(&mut input, 240612), "different RX");
    for vi in [true, false] {
        let mut g = take(&mut input, if vi { 608 } else { 3072 });
        assert!(graph(&g, vi));
        for index in 0..17 {
            let off = if vi { 0x218 } else { 0x2c8 } + 4 * index;
            g[off] ^= 1;
            assert!(!graph(&g, vi));
            g[off] ^= 1;
        }
        assert!(!graph(&g[1..], vi));
    }
    assert_eq!(input.read(&mut [0]).unwrap(), 0);
    println!("Two C.11 modules match package bytes. Both graphs join TX 0x4032 to RX 0x40cc, IMCL intent 0x08001231. 36 bad graph fixtures rejected.");
    for (b, label) in [
        (&tx, "capi_tfadsp_tx_send_ctrl_data"),
        (&rx, "capi_tfadsp_rx_get_fb_data"),
        (&rx, "TFADSP_TdmDemux_GetTemperature"),
        (&rx, "TFADSP_TdmDemux_GetSenseDataValid"),
    ] {
        assert!(contains(b, label));
    }
    words(
        &tx,
        &[
            (0x130c, 0x00804048),
            (0x1310, 0x78004621),
            (0x1318, 0x3c5d428c),
            (0x1344, 0x5bff79b6),
            (0x13b8, 0xb0134100),
            (0x13c4, 0x5bfff97e),
            (0x13d0, 0x5bff7980),
            (0x13d4, 0x018042e4),
            (0x13d8, 0x3c53402f),
            (0x13dc, 0x3c53c084),
            (0x1484, 0x91714e45),
            (0x1490, 0xe0054005),
            (0x149c, 0xdb517205),
            (0x14ec, 0x69014188),
            (0x1518, 0x69014290),
            (0x159c, 0x91514e62),
            (0x15a4, 0x5bff7ea6),
            (0x15b4, 0x5bff7e9e),
            (0x15c8, 0x7503c0c0),
            (0x15d0, 0xa1b1ca72),
        ],
    );
    words(
        &rx,
        &[
            (0xcff8, 0x018042e4),
            (0xcffc, 0x4af2001b),
            (0xd000, 0x91934043),
            (0xd010, 0x91934064),
            (0xd024, 0x9192c6c2),
            (0xd044, 0x9192c723),
            (0xd158, 0x5bff7dcc),
            (0xd15c, 0xb0134202),
            (0xd160, 0x73326080),
            (0xe274, 0x919146d2),
            (0xe294, 0xa1b1d238),
            (0x20460, 0x5a004338),
            (0x20478, 0x5a0042a0),
            (0x20480, 0x5a004284),
            (0x20994, 0x5a004082),
            (0x209cc, 0x5a004070),
            (0x20a98, 0x91814402),
            (0x20aa4, 0x91814822),
            (0x20ab4, 0x8d824902),
            (0x20ac4, 0x8d824902),
        ],
    );
    words(
        &pal,
        &[
            (0x11d9b8, 0x52900008),
            (0x11d9bc, 0x72a01168),
            (0x11da4c, 0x52800684),
            (0x11da50, 0x52800086),
            (0x11daf4, 0x940130e1),
            (0x11e00c, 0x3940190a),
            (0x11e068, 0x39400d09),
            (0x11e108, 0x94012f3e),
            (0x11e1e0, 0x94012f0e),
            (0x11d604, 0x52900008),
            (0x11d608, 0x72a011a8),
            (0x11d6ac, 0x52800104),
            (0x11d6b0, 0x52800086),
            (0x11d708, 0x385f23a9),
            (0x11d714, 0x121f0128),
        ],
    );
    let mut frame = [0x2f, 0xb9, 0, 0x18, 4, 0, 0, 0, 0, 0, 0, 0];
    for n in 0..=12 {
        assert_eq!(imcl(&frame[..n]), None);
    }
    let mut values = vec![];
    for i in [0u32, 0, 1, 2, 3, 4, 5, 0] {
        frame[8..].copy_from_slice(&(0x1000 + i * 384).to_le_bytes());
        values.push(imcl(&frame).unwrap());
    }
    assert_eq!(values[0], values[1]);
    assert_eq!(values[0], values[7]);
    assert!(values[7] < values[6]);
    for k in 0..8 {
        frame[k] ^= 1;
        assert!(imcl(&frame).is_none());
        frame[k] ^= 1;
    }
    for i in 0..65536u32 {
        let v = (i & 511) as i32;
        assert_eq!(tchip(i), if v >= 256 { v - 512 } else { v });
    }
    println!("Verified pinned Hexagon TX/RX and PAL branches. Repeat/wrap references; 65536 low-word temperature fixtures. No AP sample counter, clock or thermal authorization inferred.");
}
