// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Offline only. No ADB calls, raw storage access, flashing, playback or
//! copying measurements into an image. All reads are from local fixtures.
use sha2::{Digest, Sha256};
use std::{
    collections::{BTreeMap, BTreeSet},
    env, fs,
    path::{Component, Path},
};

mod records;
mod tree;
type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;
fn ensure(ok: bool, why: &str) -> Result<()> {
    if ok {
        Ok(())
    } else {
        Err(why.to_owned().into())
    }
}
fn digest(data: &[u8]) -> String {
    format!("{:x}", Sha256::digest(data))
}
fn parse_entry(line: &str) -> Result<(&str, &str)> {
    let (hash, name) = line.split_once("  ").ok_or("invalid hash row")?;
    ensure(
        hash.len() == 64 && hash.as_bytes().iter().all(u8::is_ascii_hexdigit),
        "bad digest",
    )?;
    let file = name
        .strip_prefix("./")
        .or_else(|| name.strip_prefix('/'))
        .ok_or("expected root-relative path")?;
    ensure(
        !file.is_empty()
            && Path::new(file)
                .components()
                .all(|c| matches!(c, Component::Normal(_)))
            && !file.split('/').any(|p| p == "." || p.is_empty()),
        "invalid snapshot component",
    )?;
    Ok((file, hash))
}

struct Capture(BTreeMap<String, Vec<u8>>);
impl Capture {
    fn load(root: &Path, expected: &str) -> Result<Self> {
        let index = fs::read(root.join("SHA256SUMS"))?;
        ensure(digest(&index) == expected, "wrong local snapshot digest")?;
        let mut files = BTreeMap::new();
        let mut bytes = 0;
        for line in std::str::from_utf8(&index)?.lines() {
            let (name, hash) = parse_entry(line)?;
            let mut p = root.to_path_buf();
            for part in Path::new(name).components() {
                p.push(part);
                ensure(
                    !p.symlink_metadata()?.is_symlink(),
                    "snapshot contains symlink",
                )?;
            }
            let m = p.metadata()?;
            bytes += m.len();
            ensure(
                m.is_file() && m.len() <= 32 << 20 && bytes <= 96 << 20,
                "snapshot size or type",
            )?;
            let data = fs::read(p)?;
            ensure(digest(&data) == hash, "snapshot bytes do not match index")?;
            ensure(
                files.insert(name.to_string(), data).is_none(),
                "duplicate file entry",
            )?;
        }
        let cap = Self(files);
        let mut seen = BTreeSet::new();
        for row in cap.text("files.remote.sha256")?.lines() {
            let (name, expected) = parse_entry(row)?;
            ensure(
                seen.insert(name) && digest(cap.raw(name)?) == expected,
                "remote snapshot conflict",
            )?;
        }
        ensure(
            seen.len() == 34 && cap.0.len() == 61,
            "incomplete C.11 capture",
        )?;
        println!(
            "{} local entries and {} Android file checksums matched",
            cap.0.len(),
            seen.len()
        );
        Ok(cap)
    }
    fn raw(&self, k: &str) -> Result<&[u8]> {
        self.0
            .get(k)
            .map(Vec::as_slice)
            .ok_or_else(|| format!("missing {k}").into())
    }
    fn text(&self, k: &str) -> Result<&str> {
        Ok(std::str::from_utf8(self.raw(k)?)?)
    }
    fn firmware(&self) -> Result<()> {
        let mut sums = BTreeMap::new();
        for file in [
            "driver.sha256.txt",
            "peripheral.sha256.txt",
            "audio-fw.sha256.txt",
            "files.remote.sha256",
        ] {
            for row in self.text(file)?.lines() {
                let (name, hash) = parse_entry(row)?;
                if let Some(prev) = sums.insert(name, hash) {
                    ensure(prev == hash, "disagreeing Android checksums")?;
                }
            }
        }
        for (folder, n) in [
            ("device/gpu", 4),
            ("device/wifi", 16),
            ("work/plr110-fw-cache/adsp", 50),
            ("work/plr110-fw-cache/tfa", 2),
        ] {
            let mut hits = 0;
            for entry in fs::read_dir(folder)? {
                let path = entry?.path();
                let name = path
                    .file_name()
                    .unwrap()
                    .to_str()
                    .ok_or("invalid filename")?;
                let remote = match folder {
                    "device/gpu" => format!("vendor/firmware/{name}"),
                    "device/wifi" => match name {
                        "regdb.bin" | "bdwlan.elf" => format!("odm/etc/wifi/wcn7750/{name}"),
                        _ => format!("vendor/firmware_mnt/image/wcn7750/{name}"),
                    },
                    "work/plr110-fw-cache/tfa" => match name {
                        "acdb_cal.acdb" => format!("odm/etc/acdbdata/{name}"),
                        "tfa98xx.cnt" => format!("odm/firmware/{name}"),
                        _ => continue,
                    },
                    _ if name.starts_with("adsp.b") || name == "adsp.mdt" => {
                        format!("vendor/firmware_mnt/image/{name}")
                    }
                    _ if matches!(name, "libtfadsp_sb5_5_tx.so" | "libtfadsp_sb5_5_rx.so") => {
                        format!("odm/lib/rfsa/adsp/{name}")
                    }
                    _ => continue,
                };
                if sums.get(remote.as_str()).copied() != Some(digest(&fs::read(&path)?).as_str()) {
                    return Err(format!("missing or changed {remote}").into());
                }
                hits += 1;
            }
            ensure(hits == n, "missing project comparison files")?;
            println!("{folder}: {hits} byte-identical files by Android SHA-256");
        }
        Ok(())
    }
    fn audio(&self) -> Result<()> {
        const C11: &str = "PLR110_11.C.11_1110_202611051012.97.a5613c91";
        ensure(
            self.text("identity.txt")?
                .starts_with("PLR110\nOP6117L1\nSM8845\ncanoe\nPLR110_17.0.1.200(CN01)\n")
                && self.text("android_manifest.txt")?.lines().next() == Some(C11),
            "wrong board or OS",
        )?;
        for (file, sha) in [
            (
                "vendor/lib64/libopluspal.so",
                "7a7dac7ef21611276909e567e66a82d967e57e4c95e50db72484556f5285d9cd",
            ),
            (
                "odm/lib64/libtfa98xx.so",
                "b4193b895c564cf393b801636a346b001c295744f50570bd1b31238bfac83710",
            ),
            (
                "vendor/lib/modules/oplus_audio_tfa98xx_v6.ko",
                "2ad89706ef423571687a82f40c7789699fe1638646e67cbe384d0776cf49ae21",
            ),
        ] {
            ensure(digest(self.raw(file)?) == sha, "audio revision mismatch")?;
        }
        let facts = self.text("speaker-facts.txt")?;
        let repeat = self.text("wireless-check.txt")?;
        ensure(
            repeat.lines().any(|s| s == C11) && facts.lines().next() == Some("/dev/tfa98xx absent"),
            "unsupported configuration",
        )?;
        for row in ["0x34, 0, 5100, 7300", "0x35, 1, 5100, 7300"] {
            for src in [repeat, facts, self.text("cali_info.txt")?] {
                ensure(
                    src.lines().filter(|s| *s == row).count() == 1,
                    "driver dev_idx or Re25 limits changed",
                )?;
            }
        }
        let record = |name: &str| -> Result<&[u8]> {
            let path = format!("mnt/vendor/persist/media/{name}");
            let raw = self.raw(&path)?;
            let sum = format!("{}  /{path}", digest(raw));
            let stat = facts
                .lines()
                .find(|line| line.starts_with(&format!("/{path} ")))
                .ok_or("missing calibration stat")?;
            ensure(
                repeat.lines().any(|line| line == sum) && repeat.lines().any(|line| line == stat),
                "calibration changed between reads",
            )?;
            Ok(raw)
        };
        let mut graph = Vec::new();
        for f in [
            "vi-graph",
            "vi-cal",
            "speaker-graph",
            "speaker-cal",
            "speaker-volume",
        ] {
            graph.extend(fs::read(format!(
                "work/plr110-fw-cache/tfa/plr110-{f}.bin"
            ))?);
        }
        records::compare(record("tfa_cali.bin")?, record("tfa_cali_f0.bin")?, &graph)
    }
}
fn main() -> Result<()> {
    let args = env::args_os().skip(1).collect::<Vec<_>>();
    ensure(
        args.len() == 2,
        "usage: plr-stock <snapshot> <expected SHA256SUMS digest> from the project root",
    )?;
    let c = Capture::load(
        Path::new(&args[0]),
        args[1].to_str().ok_or("invalid digest")?,
    )?;
    c.audio()?;
    c.firmware()?;
    tree::compare(&format!(
        "{}{}",
        c.text("live-dt-nodes.sha256.txt")?,
        c.text("domains-dt-nodes.sha256.txt")?
    ))
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn refuse_unbounded_paths() {
        let h = "a".repeat(64);
        for n in [
            "",
            "./",
            "/../data",
            "//tmp",
            "./a/./b",
            "./../../else",
            "./x//y",
            "a",
            "./x/..",
        ] {
            assert!(parse_entry(&format!("{h}  {n}")).is_err());
        }
        assert!(parse_entry(&format!("{h}  ./odm/etc/a")).is_ok());
    }
}
