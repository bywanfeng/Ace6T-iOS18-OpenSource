// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Offline verification of the exact R66 source drop, including the archived
//! host readers. No platform SDK, proprietary inputs, build archives or ADB.
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::{collections::BTreeSet, fs, path::Path};
fn sha(file: &Path) -> String {
    let b = fs::read(file).unwrap_or_else(|e| panic!("{} {e}", file.display()));
    format!("{:x}", Sha256::digest(b))
}
fn main() {
    let manifest = Path::new("docs/R66-checks.json");
    assert_eq!(
        sha(manifest),
        "7fcb4cc3d6a6c5e5a4cb9bea1f294ed120879dfb835b5d421351f46f0872b0cb"
    );
    let m: Value = serde_json::from_slice(&fs::read(manifest).unwrap()).unwrap();
    assert_eq!(m["release"], "R66");
    assert_eq!(m["boot"], "d3140c1b1a09ba0b");
    let root = fs::canonicalize(".").unwrap();
    let mut paths = BTreeSet::new();
    for section in ["bound_source_sha256", "host", "readers"] {
        for (k, expected) in m[section].as_object().unwrap() {
            let p = match (section, k.as_str()) {
                ("readers", _) => Path::new("tools").join(k),
                ("host", _) => Path::new("work/full74").join(k),
                (_, "verify.py") => Path::new("port-full74").join(k),
                (_, "volatile/Group.cpp") => Path::new("src/volumes/Group.cpp").to_path_buf(),
                (_, s) if s.starts_with("volatile/") => {
                    Path::new("work/island/driver").join(&s[9..])
                }
                _ => Path::new("port-full74/device").join(k),
            };
            assert_eq!(fs::canonicalize(&p).unwrap(), root.join(&p));
            assert_eq!(&sha(&p), expected.as_str().unwrap(), "{}", p.display());
            assert!(paths.insert(p));
        }
    }
    assert_eq!(paths.len(), 112);
    println!(
        "PASS {} R66 source and host digests. Hardware unverified.",
        paths.len()
    );
}
