"""Build st-recomp for the PS5 builder title: build/recomp-ps5/recomp_ps5.o, one relocatable object with the entry
point st_recomp_run(argc, argv) (ps5/recomp-rs).

Rust's FreeBSD target with the standard library rebuilt (nightly -Zbuild-std) against the FreeBSD 11 libc ABI, the
console's (`--cfg libc_unstable_freebsd_version="11"`; one line of std assumes 64-bit d_fileno and is patched). C in the
dependencies (zstd) is compiled with zig cc for x86_64-freebsd. The versioned FreeBSD 11 symbol names are renamed to the
plain ones the console's libc has, everything but the entry point is made local (the title's own zstd and libunwind
stay its own), and ps5/builder/recomp_glue.c stubs what a title's libc lacks.

  python ps5/build_recomp_ps5.py
"""
import os, re, subprocess, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import kit

ROOT = Path(__file__).resolve().parent.parent
# --xlate: the shader translator alone (ps5/xlate-rs, entry st_xlate_line) for the game title
XLATE_ONLY = "--xlate" in sys.argv
CRATE = ROOT / "ps5" / ("xlate-rs" if XLATE_ONLY else "recomp-rs")
OUT = ROOT / "build" / ("xlate-rs-ps5" if XLATE_ONLY else "recomp-ps5")
LIB = "libst_xlate_ps5.a" if XLATE_ONLY else "libst_recomp_ps5.a"
OBJ = "xlate_rs.o" if XLATE_ONLY else "recomp_ps5.o"
import paths
TOOLS = paths.TOOLS
ENTRY = ("st_xlate_line",) if XLATE_ONLY else ("st_recomp_run", "st_recomp_set_sink", "st_recomp_last_error")

def run(cmd, **kw):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)
    if r.returncode:
        sys.exit(f"FAILED: {' '.join(map(str, cmd))[:300]}\n{(r.stdout + r.stderr)[-4000:]}")
    return r.stdout

def patch_std():
    unix = Path(run(["rustc", "+nightly", "--print", "sysroot"]).strip()) / "lib/rustlib/src/rust/library/std/src/sys/fs/unix.rs"
    s = unix.read_text()
    s2 = s.replace("d_ino: (*entry_ptr).d_fileno,", "d_ino: (*entry_ptr).d_fileno as u64,")
    if s2 != s: unix.write_text(s2)

def main():
    patch_std()
    env = dict(os.environ, PS5_KIT=str(paths.KIT),   # the zig wrappers in ps5/tools find zig through it
               CARGO_TARGET_X86_64_UNKNOWN_FREEBSD_LINKER=str(TOOLS / "fakeld-freebsd.sh"),
               CC_x86_64_unknown_freebsd=str(TOOLS / "zigcc-freebsd.sh"),
               AR_x86_64_unknown_freebsd=str(TOOLS / "zigar.sh"),
               RUSTFLAGS='--cfg libc_unstable_freebsd_version="11" -C target-cpu=znver2')
    run(["cargo", "+nightly", "build", "--release", "-Zbuild-std=std,panic_abort", "--target", "x86_64-unknown-freebsd"],
        cwd=CRATE, env=env)
    lib = CRATE / "target/x86_64-unknown-freebsd/release" / LIB
    OUT.mkdir(parents=True, exist_ok=True)
    glue = OUT / "recomp_glue.o"
    run([*kit.CC, *kit.SYS_INC, "-O2", "-fPIC", "-c", ROOT / "ps5/builder/recomp_glue.c", "-o", glue])
    raw = OUT / "recomp_raw.o"
    run(["ld", "-r", "-z", "muldefs", *(a for e in ENTRY for a in ("-u", e)), "--whole-archive", lib, "--no-whole-archive", glue, "-o", raw])
    undef = {l.split()[-1] for l in run(["nm", "-u", raw]).splitlines()}
    syms = OUT / "versions.syms"
    syms.write_text("".join(f"{n} {n.split('@')[0]}\n" for n in sorted(undef) if "@" in n))
    keep = [a for e in ENTRY for a in (f"--keep-global-symbol={e}", f"--keep-symbol={e}")]
    run(["objcopy", f"--redefine-syms={syms}", "-R", ".group", *keep, "--strip-unneeded", raw, OUT / OBJ])
    left = sorted({l.split()[-1] for l in run(["nm", "-u", OUT / OBJ]).splitlines()})
    (OUT / "imports.txt").write_text("\n".join(left) + "\n")
    print(f"{OBJ}: {(OUT / OBJ).stat().st_size >> 20} MB, {len(left)} imports")

if __name__ == "__main__":
    main()
