"""Build and run the builder on the PC: the console's yb_build.c with the host's clang and lld libraries (the same
LLVM 21.1.8 source and patches, built for the PC in PS5_LLVM/hostlibs by ps5/tools/build_llvm.sh) and st-recomp built for the PC.

  python ps5/builder/build_host.py [--run EXEFS] [--jobs N]

With --run it builds the game from an ExeFS folder with the kit, as the console will (no .nup on the PC: no RomFS
index), into build/host-title, and compares the size of its eboot.bin with the PC build's.
"""
import argparse, os, subprocess, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE.parent))
import paths
LLVM = paths.LLVM
OUT = ROOT / "build/builder-host"


def run(cmd, **kw):
    r = subprocess.run([str(c) for c in cmd], text=True, **kw)
    if r.returncode:
        sys.exit(f"FAILED: {' '.join(map(str, cmd))[:300]}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--run", type=Path, help="an ExeFS folder to build the game from")
    ap.add_argument("--jobs", type=int, default=2)
    a = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    run(["cargo", "build", "--release"], cwd=ROOT / "ps5/recomp-rs")
    recomp = ROOT / "ps5/recomp-rs/target/release/libst_recomp_ps5.a"
    inc = [f"-I{LLVM / 'src/llvm/include'}", f"-I{LLVM / 'hostlibs/include'}", f"-I{LLVM / 'src/clang/include'}",
           f"-I{LLVM / 'hostlibs/tools/clang/include'}", f"-I{LLVM / 'src/lld/include'}"]
    objs = []
    for src in ["yb_host.c", "yb_build.c", "hooks.c", "ps5link/module.c", "ps5link/self.c", "ps5link/sha1.c",
                "ps5link/sha256.c"]:
        o = OUT / (src.replace("/", "_") + ".o")
        run(["clang", "-O2", "-g", "-std=gnu11", "-c", HERE / src, "-o", o]); objs.append(o)
    for src in ["compile.cpp", "link.cpp"]:
        o = OUT / (src + ".o")
        run(["clang++", "-O2", "-g", "-std=c++17", "-fno-rtti", "-D__STDC_CONSTANT_MACROS", "-D__STDC_FORMAT_MACROS",
             "-D__STDC_LIMIT_MACROS", *inc, "-c", HERE / src, "-o", o]); objs.append(o)
    libs = sorted(p for p in (LLVM / "hostlibs/lib").glob("lib*.a") if p.name.startswith(("libclang", "libLLVM", "liblld")))
    exe = OUT / "yb_host"
    run(["clang++", "-fuse-ld=lld", *objs, "-Wl,--start-group", *libs, recomp, "-Wl,--end-group",
         "-lpthread", "-ldl", "-lm", "-o", exe])
    print(f"built {exe}")
    if a.run:
        title = ROOT / "build/host-title"
        run([exe, ROOT / "build/builder-kit", a.run, "/nonexistent/yoshi.nup", ROOT / "build/host-work", title, str(a.jobs)])
        pc = paths.WORK / "PPSA99260/eboot.bin"
        print(f"host-built eboot {(title / 'eboot.bin').stat().st_size} bytes, PC build {pc.stat().st_size}")


if __name__ == "__main__":
    main()
