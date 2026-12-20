// SPDX-License-Identifier: BSD-2-Clause-Patent
use std::{env, path::PathBuf};

fn main() {
    let base = PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..");
    let ace = base.join("work/board/pinned/UniXNU-ace6t-ios27/board/package");
    let pkg = base.join("port-full74/device/package");
    for path in [&ace.join("Adsp"), &ace.join("Ace6tAudioAbi.h"), &pkg] {
        println!("cargo:rerun-if-changed={}", path.display());
    }
    println!("cargo:rerun-if-changed=bridge.cpp");
    println!("cargo:rerun-if-env-changed=PLR_STOCK_OLD");
    // Optional A/B replay. Bind to the unmodified reader from the R64 tree.
    if let Some(old) = env::var_os("PLR_STOCK_OLD") {
        let dir = PathBuf::from(old).canonicalize().expect("R64 package");
        println!("cargo:rerun-if-changed={}", dir.display());
        cc::Build::new()
            .cpp(true)
            .std("c++17")
            .define("R64_READER", None)
            .include(dir)
            .include(&ace)
            .file("bridge.cpp")
            .compile("oldreader");
        println!("cargo:rustc-cfg=r64_reader");
    }
    println!("cargo:rustc-check-cfg=cfg(r64_reader)");
    cc::Build::new()
        .cpp(true)
        .std("c++17")
        .flag("-fno-exceptions")
        .include(&pkg)
        .include(&ace)
        .file("bridge.cpp")
        .compile("reader");
    cc::Build::new()
        .file(ace.join("Adsp/ShengGpr.c"))
        .compile("gpr");
}
