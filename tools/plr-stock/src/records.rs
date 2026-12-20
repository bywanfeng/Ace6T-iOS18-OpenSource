// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Offline comparison, never a supplier of authority to the audio driver.
use super::{Result, ensure};

unsafe extern "C" {
    fn replay_pair(
        re: *const u8,
        rn: u32,
        f0: *const u8,
        fn_: u32,
        format: u32,
        count: u32,
        change: u32,
        graphs: *const u8,
        bytes: u32,
        out: *mut u8,
    ) -> i32;
    #[cfg(r64_reader)]
    fn prior_read(re: *const u8, f0: *const u8, n: u32) -> i32;
}

fn check(
    re: &[u8],
    freq: &[u8],
    format: u32,
    count: u32,
    change: u32,
    graphs: &[u8],
) -> Result<Option<[u8; 15]>> {
    let mut out = [0; 15];
    // SAFETY: synchronous host-only bridge, lengths checked here and on entry.
    // No pointers escape, output size 6 + 6 + 3. Empty buffers are not dereferenced.
    let code = unsafe {
        replay_pair(
            re.as_ptr(),
            re.len().try_into()?,
            freq.as_ptr(),
            freq.len().try_into()?,
            format,
            count,
            change,
            graphs.as_ptr(),
            graphs.len().try_into()?,
            out.as_mut_ptr(),
        )
    };
    match code {
        1 => Ok(Some(out)),
        0 => Ok(None),
        _ => Err(format!("C++ calibration replay failed at {code}").into()),
    }
}
fn number(field: &[u8]) -> Result<u32> {
    let n = std::str::from_utf8(field)?
        .trim_start_matches(' ')
        .parse::<u32>()?;
    ensure(
        field == format!("{n:>10}").as_bytes(),
        "non-canonical calibration field",
    )?;
    Ok(n)
}

pub fn compare(re: &[u8], freq: &[u8], graphs: &[u8]) -> Result<()> {
    ensure(
        re.len() == 20 && freq.len() == 20 && !graphs.is_empty(),
        "expected both full C.11 records and graph",
    )?;
    let impedance = [number(&re[..10])?, number(&re[10..])?];
    let f0 = number(&freq[..10])?;
    ensure(
        impedance.iter().all(|v| (5101..7300).contains(v))
            && (300..=1322).contains(&f0)
            && number(&freq[10..])? == 0,
        "observed C.11 single-F0 layout does not match",
    )?;
    #[cfg(r64_reader)]
    {
        // SAFETY: two full 20-byte records. The previous reader has no output pointer.
        ensure(
            unsafe { prior_read(re.as_ptr(), freq.as_ptr(), 20) } == 0,
            "expected R64 two-slot failure",
        )?;
        println!("R64 original reader rejected unmodified pair");
    }
    ensure(
        check(re, freq, 0, 1, 0, &[])?.is_none(),
        "default single-slot reader accepted extra data",
    )?;
    ensure(
        check(re, freq, 1, 2, 0, &[])?.is_none(),
        "two-frequency mode accepted zero",
    )?;
    let out = check(re, freq, 1, 1, 0, graphs)?
        .ok_or("two-slot single-F0 reader rejected matching layout")?;
    let be24 = |i| u32::from_be_bytes([0, out[i], out[i + 1], out[i + 2]]);
    for (i, r) in impedance.iter().enumerate() {
        let q = (*r << 16) / 1000;
        ensure(
            be24(i * 3) == q && be24(i * 3 + 6) == q,
            "Q16 calibration order or value mismatch",
        )?;
    }
    ensure(be24(12) == f0 << 11, "Q11 F0 mismatch")?;
    println!(
        "R65 offline single-F0 replay passed, both Q16 pairs and Q11 matched. Hardware permission absent."
    );
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    const RE: &[u8] = b"      6123      6169";
    const F: &[u8] = b"       751         0";
    fn accepts(re: &[u8], f: &[u8], mode: u32, count: u32, change: u32) -> bool {
        check(re, f, mode, count, change, &[]).unwrap().is_some()
    }
    #[test]
    fn lengths_and_modes() {
        for n in 0..=21 {
            let mut v = F.to_vec();
            v.resize(n, b' ');
            let mut r = RE.to_vec();
            r.resize(n, b' ');
            assert_eq!(accepts(RE, &v, 1, 1, 0), n == 20);
            assert_eq!(accepts(RE, &v, 0, 1, 0), n == 10);
            assert_eq!(accepts(&r, F, 1, 1, 0), n == 20);
        }
        for count in [0, 2, 3, u32::MAX] {
            assert!(!accepts(RE, F, 1, count, 0));
        }
        for form in [0, 2, 3, u32::MAX] {
            assert!(!accepts(RE, F, form, 1, 0));
        }
    }
    #[test]
    fn every_noncanonical_tail_is_rejected() {
        for i in 10..20 {
            for byte in 0..=255u8 {
                if F[i] != byte {
                    let mut v = F.to_vec();
                    v[i] = byte;
                    assert!(!accepts(RE, &v, 1, 1, 0));
                }
            }
        }
    }
    #[test]
    fn frozen_source_and_format() {
        for mutation in 1..=11 {
            assert!(!accepts(RE, F, 1, 1, mutation));
        }
    }
    #[test]
    fn numerical_edges() {
        for n in [0, 150, 299, 300, 301, 1321, 1322, 1323, 1900, 1_000_000_000] {
            assert_eq!(
                accepts(RE, format!("{n:>10}         0").as_bytes(), 1, 1, 0),
                (300..=1322).contains(&n)
            );
        }
        for n in [0, 5100, 5101, 7299, 7300, 7400] {
            for pair in [[6100, n], [n, 6100]] {
                let re = format!("{:>10}{:>10}", pair[0], pair[1]);
                assert_eq!(
                    accepts(re.as_bytes(), F, 1, 1, 0),
                    (5101..7300).contains(&n)
                );
            }
        }
    }
}
