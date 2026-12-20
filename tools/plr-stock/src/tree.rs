// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Match only the sampled hardware properties. Linux adds a synthetic
//! name attribute. Verify it separately from the properties in the FDT.
use super::{Result, digest, ensure};
use std::{
    collections::{BTreeMap, BTreeSet},
    fs,
    process::Command,
};

pub fn compare(rows: &str) -> Result<()> {
    let mut root = None;
    let mut props = BTreeMap::new();
    let mut roots = BTreeSet::new();
    let mut names = BTreeSet::new();
    for line in rows.lines() {
        if let Some(node) = line.strip_prefix("/sys/firmware/devicetree/base") {
            ensure(
                node.starts_with("/soc/") && roots.insert(node),
                "invalid or repeated DT branch",
            )?;
            root = Some(node);
            continue;
        }
        let (hash, rel) = line.split_once("  ./").ok_or("bad DT row")?;
        ensure(
            hash.len() == 64 && !rel.split('/').any(|s| matches!(s, "." | ".." | "")),
            "bad property path",
        )?;
        let full = format!("{}/{rel}", root.ok_or("missing branch")?);
        let (node, key) = full.rsplit_once('/').ok_or("invalid path")?;
        if key == "name" {
            let nominal = node.rsplit('/').next().unwrap().split('@').next().unwrap();
            ensure(
                digest(format!("{nominal}\0").as_bytes()) == hash && names.insert(node.to_owned()),
                "unexpected Linux DT name",
            )?;
        } else {
            ensure(
                props
                    .insert((node.to_owned(), key.to_owned()), hash)
                    .is_none(),
                "duplicate DT property",
            )?;
        }
    }
    ensure(
        roots.len() == 15 && props.len() == 342 && names.len() == 42,
        "incomplete PLR110 hardware snapshot",
    )?;
    let dtb = "device/live.dtb";
    ensure(
        digest(&fs::read(dtb)?)
            == "201ae28584eec500a306f1048991a139e1fe5d30a8cd9f0677e42a27d524c36b",
        "unrecognized project DTB",
    )?;
    let mut cmd = Command::new("work/dtc-1.8.1/fdtget");
    cmd.env(
        "DYLD_LIBRARY_PATH",
        fs::canonicalize("work/dtc-1.8.1/libfdt")?,
    )
    .args(["-t", "bx", dtb]);
    for (node, key) in props.keys() {
        cmd.arg(node).arg(key);
    }
    let data = cmd.output()?;
    ensure(
        data.status.success(),
        "fdtget cannot locate a recorded property",
    )?;
    let text = std::str::from_utf8(&data.stdout)?;
    ensure(
        text.lines().count() == props.len(),
        "missing DT property output",
    )?;
    for (((node, key), hash), hex) in props.iter().zip(text.lines()) {
        let bytes = hex
            .split_whitespace()
            .map(|s| u8::from_str_radix(s, 16))
            .collect::<std::result::Result<Vec<_>, _>>()?;
        if digest(&bytes) != *hash {
            return Err(format!("DT mismatch at {node}/{key}").into());
        }
    }
    println!(
        "C.11 live DT matched {} selected properties + {} Linux names across {} roots",
        props.len(),
        names.len(),
        roots.len()
    );
    Ok(())
}
