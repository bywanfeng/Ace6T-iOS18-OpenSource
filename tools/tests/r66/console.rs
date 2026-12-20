// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Real XNU console A/B. Provide the staged XNU path, then an empty (nonexistent) scratch path.
use std::{env, fs, path::PathBuf, process::Command};
fn main() {
    let mut args = env::args_os().skip(1);
    let input = PathBuf::from(args.next().unwrap()).join("osfmk/console");
    let scratch = PathBuf::from(args.next().unwrap());
    assert!(args.next().is_none());
    fs::create_dir(&scratch).unwrap();
    let root = fs::canonicalize(&scratch).unwrap();
    let folder = root.join("osfmk/console");
    fs::create_dir_all(&folder).unwrap();
    for f in ["serial_general.c", "serial_protos.h", "serial_console.c"] {
        fs::copy(input.join(f), folder.join(f)).unwrap();
    }
    let run = |cmd: &str, flags: &[&str]| {
        let status = Command::new(cmd)
            .args(flags)
            .current_dir(&root)
            .env("TMPDIR", &root)
            .env("CLANG_MODULE_CACHE_PATH", root.join("clang"))
            .status()
            .unwrap();
        assert!(status.success(), "{cmd} {flags:?} {status}");
    };
    let patch = fs::canonicalize("port-full74/device/patches/xnu/plr-console-long.patch").unwrap();
    let c = fs::canonicalize("tools/tests/r66/console.c").unwrap();
    let read = |file: &str| fs::read_to_string(folder.join(file)).unwrap();
    run("git", &["init", "-q"]);
    run("git", &["add", "osfmk"]);
    let post = read("serial_general.c");
    let modern = post.contains("plr_cons_append");
    if modern {
        run("git", &["apply", "--reverse", patch.to_str().unwrap()]);
    }
    for mode in 0..=1 {
        if mode == 1 {
            run("git", &["apply", patch.to_str().unwrap()]);
        }
        let h = read("serial_protos.h");
        let g = read("serial_general.c");
        let out = read("serial_console.c");
        if modern && mode == 1 {
            assert_eq!(post, g);
        }
        let mut inc = h[h.find("#define SERIAL_CONS_BUF_SIZE").unwrap()
            ..h.find("extern int console_printbuf_drain_initialized")
                .unwrap()]
            .to_owned();
        inc.push_str(
            h.lines()
                .find(|s| s.starts_with("#define SERIALMODE_SYNCDRAIN "))
                .unwrap(),
        );
        inc.push('\n');
        let begin = if mode == 1 {
            "static void plr_console_native"
        } else {
            "void\nconsole_write(char *str, int size)"
        };
        let entry = &out[out.find(begin).unwrap()..];
        inc.push_str(&entry[..entry.find("if (disableConsoleOutput)").unwrap()]);
        inc.push_str("assert(size>0 && size+uartN<16384);memcpy(uart+uartN,str,(size_t)size);uartN+=size;}\n");
        inc.push_str(&g[g.find("void\nconsole_printbuf_state_init").unwrap()..]);
        fs::write(root.join("print.inc"), inc).unwrap();
        run(
            "xcrun",
            &[
                "clang",
                "-std=c11",
                "-DDEVELOPMENT=1",
                &format!("-DMODERN={mode}"),
                "-pthread",
                "-O1",
                "-I.",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                c.to_str().unwrap(),
                "-o",
                "writer",
            ],
        );
        run("./writer", &[]);
    }
}
