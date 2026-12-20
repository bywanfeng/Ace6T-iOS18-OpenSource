// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Usage after source env.sh: rustc --edition=2021 tools/tests/r66/net.rs -o "$TMPDIR/net"
//! net ROOT EMPTY_SCRATCH STAGED_PERIPHERALS [R65_PERIPHERALS]
//! No radio, sockets, keys, image or persistent network state are touched.
use std::{env, fs, path::PathBuf, process::Command};
fn run(c: &mut Command) {
    let result = c.status().expect("cannot launch host test");
    assert!(result.success(), "{c:?} failed: {result}");
}

fn section<'a>(s: &'a str, a: &str, b: &str) -> &'a str {
    let start = s.find(a).unwrap_or_else(|| panic!("missing {a}"));
    let rest = &s[start..];
    &rest[..rest.find(b).unwrap_or_else(|| panic!("missing {b}"))]
}

fn link_fixture(prefix: &str, probe: &str, old: bool) -> String {
    let p = |a, b| section(probe, a, b);
    let prefix = prefix.replace(
        "void invalidateWlanReceive(const uint8_t*,unsigned){}",
        r#"uint8_t *late{};
unsigned invalidations{}, readyAt{};
void invalidateWlanReceive(const uint8_t *p,unsigned n) {
    // Model a device that publishes DONE later than its REO descriptor.
    if (late && p==late && n>=64 && ++invalidations==readyAt) late[63]|=128;
}"#,
    );
    assert!(prefix.contains("uint8_t *late{}"));
    let mut src = prefix
        .replace(
            "unsigned waiting;",
            "unsigned waiting; std::vector<Bytes> outgoing, incoming;",
        )
        .replace(
            "    if (!waiting) return 0;",
            r#"    if (!outgoing.empty()) {
        const auto n=outgoing.front().size(); assert(n<=limit);
        memcpy(p,outgoing.front().data(),n); outgoing.erase(outgoing.begin());
        return static_cast<unsigned>(n);
    }
    if (!waiting) return 0;"#,
        )
        .replace(
            "        ++count;++delivered;",
            "        incoming.emplace_back(p->header,p->data+p->n); ++count;++delivered;",
        );
    src.push_str(
        r#"
unsigned slept{};
void IOSleep(unsigned ms) { slept+=ms; }
uint32_t fwTrace, testPeerStateBits, snapshot[1], Phase;
uint32_t testHttEvents,testPeerMap,testAst;
char testSsid[1];
uint8_t testBssid[6];
void observeWlanDebug(const uint8_t *,unsigned) { assert(false); }
"#,
    );
    src.push_str(p(
        "template <typename Poll>\nbool wait(",
        "constexpr uint32_t ceShadow(",
    ));
    src.push_str(p("struct CeRxPipe {", "static_assert(kCe1.buffers"));
    src.push_str("struct Link: HtcProbe {\n");
    src.push_str(p("    struct RxCursor {", "    bool dataEnabled ="));
    src.push_str(p("    struct Frame {", "    HtcProbe("));
    src.push_str(p("    void receiveCredits(", "    int openRxDestination("));
    src.push_str(p(
        "    template <typename Poll>\n    int receive(Frame &out",
        "\n};\n\n// PLR110's WMI_RESOURCE_CONFIG",
    ));
    src.push_str("\n");
    if old {
        src.push_str(p("    bool plrJoinTxReady()", "    void sampleReo("));
    }
    src.push_str(p(
        "    template <unsigned Bytes>\n    ",
        "    template <typename Poll>\n    void sampleTxStats(",
    ));
    let map = if old {
        "    template <typename Poll>\n    int readPeerMap("
    } else {
        assert!(probe.contains("plrHttMessage(f, testBssid);"));
        assert!(probe.contains("int status = htc.plrBeginPeer(poll);\n        if (status) return status;\n        status = submit(peerCreate, tlv);"));
        "    void plrHttMessage("
    };
    src.push_str(p(map, "    int sendWmi("));
    src.push_str(
        r#"
    // Run one turn of the actual linked loop, including its scan pump.
    // The r64 tests separately evaluate the Ethernet callback.
    int turn(bool scanning=false) {
        auto &htc=*this;
        int result=0;
        Frame frame;
        auto poll=[]{};
        const auto serviceData=[](){return false;};
        auto scan=[&](auto fn, const void *ctx){if(scanning)fn(ctx);};
"#,
    );
    src.push_str(p(
        "        unsigned idleSpins = 0;",
        "            // IPConfiguration may renew",
    ));
    src.push_str(p(
        "            { // The worker answers queued requests",
        "            if (!status && frame.bytes >= 40)",
    ));
    src.push_str(
        r#"            (void)worked;
            break;
        }
        (void)idleSpins;
        return result;
    }
};
"#,
    );
    src.push_str(&include_str!("net-link.inc").replace(
        "#include \"net-bulk.inc\"",
        include_str!("net-bulk.inc"),
    ));
    src
}
fn main() {
    let args: Vec<_> = env::args_os().skip(1).map(PathBuf::from).collect();
    let [source, scratch, staged, control @ ..] = args.as_slice() else {
        panic!("net ROOT EMPTY_SCRATCH STAGED_PERIPHERALS [R65_PERIPHERALS]")
    };
    assert!(control.len() <= 1);
    let root = source.canonicalize().unwrap().join("tools/tests");
    fs::create_dir(scratch).expect("use a fresh scratch directory");
    let temp = scratch.canonicalize().unwrap();
    let python = env::var_os("PLR_PYTHON").expect("source env.sh");
    for (old, dir) in control
        .iter()
        .map(|d| (true, d))
        .chain(std::iter::once((false, staged)))
    {
        let stage = dir.canonicalize().unwrap();
        let label = if old { "r65" } else { "candidate" };
        let tmp = temp.join(label);
        fs::create_dir(&tmp).unwrap();
        println!("=== {label} ===");
        if old {
            for (sha, name) in [
                (
                    "50c8c6c11c52d83f14a371ced4ef27516c3325bb55e55c1aca374c3cc278697b",
                    "Ace6tWifiNet.cpp",
                ),
                (
                    "06ff47d0d2d0468891bb74d93ff4fb3b251b35832765583cd941f8c7c7960b47",
                    "Ace6tWifiProbe.cpp",
                ),
            ] {
                let out = Command::new("shasum")
                    .args(["-a", "256"])
                    .arg(stage.join(name))
                    .output()
                    .unwrap();
                assert!(
                    out.status.success() && out.stdout.starts_with(sha.as_bytes()),
                    "wrong R65 control {name}"
                );
            }
        }
        // Existing staged source extractors also run the previous ring, DMA,
        // credit, mbuf congestion and passive WMI regression tests.
        run(Command::new(&python)
            .args([
                "-B",
                "-c",
                r#"import pathlib,runpy,sys
tests,tmp,stage=map(pathlib.Path,sys.argv[1:])
runpy.run_path(str(tests/'r63/test-wifi.py'))['check'](stage,tmp,False)
runpy.run_path(str(tests/'r64/test-net.py'))['run'](tmp,stage,False)"#,
            ])
            .args([&root, &tmp, &stage])
            .env("TMPDIR", &tmp)
            .env("CLANG_MODULE_CACHE_PATH", tmp.join("cache"))
            .current_dir(&tmp));
        let probe = fs::read_to_string(stage.join("Ace6tWifiProbe.cpp")).unwrap();
        for (base, marker, name) in [
            ("r61/test-wifi-scan.cpp", "int main() {", "scan"),
            (
                "r64/test-net.cpp",
                "#ifndef ONLY_FLOW\nstatic void tx()",
                "link",
            ),
        ] {
            let base = fs::read_to_string(root.join(base)).unwrap();
            let prefix = base.split_once(marker).expect("fixture anchor").0;
            let src = if name == "scan" {
                format!("{prefix}\n{}", include_str!("net-scan.inc"))
            } else {
                link_fixture(prefix, &probe, old)
            };
            let file = tmp.join(format!("net-{name}.cpp"));
            let exe = tmp.join(format!("net-{name}"));
            fs::write(&file, src).unwrap();
            let mut c = Command::new("xcrun");
            c.args([
                "clang++",
                "-std=c++17",
                "-O1",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-const-variable",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
            ]);
            if old {
                c.arg("-DR65_CONTROL");
            }
            run(c
                .arg("-I")
                .arg(&tmp)
                .arg("-I")
                .arg(&stage)
                .arg(file)
                .arg("-o")
                .arg(&exe)
                .env("TMPDIR", &tmp)
                .env("CLANG_MODULE_CACHE_PATH", tmp.join("cache"))
                .current_dir(&tmp));
            run(Command::new(&exe).current_dir(&tmp));
        }
    }
    println!("PASS RAM fixtures only. No real firmware, interface or internet verdict.");
}
