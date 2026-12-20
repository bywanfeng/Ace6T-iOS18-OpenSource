// SPDX-License-Identifier: MIT
// C.11 offline only. No device or audio transport. No playback authorization.
use std::{env, fs, path::Path, process::Command};
fn pin(dir: &Path, name: &str, sha: &str) -> Vec<u8> {
    let src = dir.join(name);
    let out = Command::new("shasum")
        .args(["-a", "256"])
        .arg(&src)
        .output()
        .unwrap();
    assert!(out.status.success() && out.stdout.starts_with(sha.as_bytes()));
    fs::read(src).unwrap()
}
fn word(d: &[u8], a: usize) -> u32 {
    u32::from_le_bytes(d[a..a + 4].try_into().unwrap())
}
fn branch(d: &[u8], a: usize, i: usize) -> usize {
    a.checked_add_signed(word(d, a + 4 * i) as i32 as isize)
        .unwrap()
}
fn fault(b: &[u8]) -> Option<u8> {
    if b.len() != 8 {
        return None;
    }
    Some(((b[2] | b[5]) >> 1) & 3)
}
fn main() {
    let dir = env::args_os().nth(1).unwrap();
    let d = Path::new(&dir);
    let rx = pin(
        d,
        "odm/lib/rfsa/adsp/libtfadsp_sb5_5_rx.so",
        "32fd5ab0135b1e4f537d532dd4771219859506a7e8c031d387aec0217cc6ec45",
    );
    let pal = pin(
        d,
        "vendor/lib64/libopluspal.so",
        "7a7dac7ef21611276909e567e66a82d967e57e4c95e50db72484556f5285d9cd",
    );
    assert_eq!(word(&pal, 0x11d70c), 0x721f053f);
    assert_eq!(word(&pal, 0x11d708), 0x385f23a9);
    assert_eq!(branch(&rx, 0x36bb4, 11 - 2), 0x11be0);
    let lut = 0x39684;
    for n in 0..211 {
        let t = branch(&rx, lut, n);
        assert!((0x31a6c..0x32604).contains(&t) && t % 4 == 0);
    }
    for (id, target, offset, shift) in [
        (2, 0x31a8c, 26028, 8),
        (135, 0x321e0, 26828, 8),
        (158, 0x32324, 25548, 0),
    ] {
        assert_eq!(branch(&rx, lut, id), target);
        assert_eq!(branch(&rx, lut, id + 1), target - 4);
        println!(
            "MTRK {id}/{} -> {target:#x}/{:#x} SB + {offset} + 8128*ch, asr {shift}",
            id + 1,
            target - 4
        );
    }
    assert_eq!(1672 + 7024 + 56, 8752); // SetTChip
    assert_eq!(26060 - 32, 26028); // IdlePowerModeHandling
    assert_eq!(8836 - 3104, 5728 + 4); // CtrlMatrix transfer
    assert_eq!(26796 + 32, 26828);
    let mut missed = 0;
    for changed in 0..=255u8 {
        for current in 0..=255u8 {
            let mut b = [0; 8];
            b[2] = changed;
            b[5] = current;
            let expected = ((changed & 6) >> 1) | ((current & 6) >> 1);
            assert_eq!(fault(&b), Some(expected));
            if changed & 6 == 0 && expected != 0 {
                missed += 1
            }
            for i in [0, 1, 3, 4, 6, 7] {
                b[i] = 255;
                assert_eq!(fault(&b), Some(expected));
            }
        }
    }
    assert_eq!(missed, 12288);
    for n in 0..17 {
        assert_eq!(fault(&[0; 16][..n]).is_some(), n == 8);
    }
    // A repeated status read may leave the change latch cleared while damage remains.
    for mask in [2, 4, 6] {
        let second = [0, 0, 0, 0, 0, mask, 0, 0];
        assert_eq!(second[2] & 6, 0);
        assert_eq!(fault(&second), Some(mask >> 1));
    }
    println!("65536 synthetic low-byte pairs. Changed-only misses {missed} any-fault cases. 16 wrong lengths rejected.");
    // The tracking path may retain a temperature when TDM validity is zero.
    let mut temp = [0; 2];
    let mut blocks = 0;
    for (valid, raw) in [([true, true], [24, 25]), ([false, true], [45, 28])] {
        blocks += 1;
        for c in 0..2 {
            if valid[c] {
                temp[c] = raw[c] << 14;
            }
        }
    }
    assert_eq!(blocks, 2);
    assert_eq!(temp, [24 << 14, 28 << 14]);
    assert_eq!((1 << 24) >> 8, 65536); // protection-disabled unity gain
    println!("Synthetic retained temperature, disabled unity gain. No per-channel sample count, timestamp or thermal grant.");
}
