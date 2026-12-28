"""Make the builder kit: what the "Build on this PS5" title needs that is the same for every player (yb_build.c).

  python ps5/builder/kit.py --out build/builder-kit

Everything ps5/link_game.py and ps5/kit.py's link do that does not depend on the game, recorded for the console:

  rt.o (link/)        the runtime (build/rt2 objects without the install-side files and modules.c) and the shader
                      translator (build/xlate-rs-ps5/xlate_rs.o, st-sm86-spirv), as one relocatable object
  install/            romfs.c, patches.c, ov_zstd.c: compiled on the console against the game's generated headers
  include/            the runtime's headers (rt/), the SDK's (sdk/), the extra dependencies' (deps/), clang's (clang/)
  link/               the link inputs: app_crt.o, RADV (debug info stripped), libc++, the dependencies, linker
                      script and version scripts, the SDK link stubs
  cc_game.args        clang driver arguments for the lifted chunks (ps5/build_gen.sh's flags, -O2)
  cc_rt.args          clang driver arguments for the install-side runtime files and modules.c (build_runtime.py's)
  link_r.args         lld -r (@KEEP: -u for the wraps this game has, @GAME: its objects)
  link_final.args     the final -pie link (@WRAPS: --wrap / --defsym for the runtime's guest-function replacements)
  wraps.txt           the guest functions the runtime replaces (__wrap_f_* in the runtime objects)
  stubs.txt           the SDK stubs for ps5link, in lookup order
  expected.json       tools/data/expected-yoshi102.json (st-recomp build --glue-only)
  title/              sce_sys (param.json, icons, backdrop), sce_module/libc.prx, yatmb.ini
One argument per line; {kit} and {work} are the kit's and the build's folders on the console.
"""
import argparse, json, os, shutil, subprocess, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import kit as K

ROOT = Path(__file__).resolve().parent.parent.parent
HERE = Path(__file__).resolve().parent
import paths
RT_SRC = paths.get("PS5_RT", paths.WORK / "rt-src")
RT_OBJ = paths.get("PS5_OBJ", paths.WORK / "rt2")
XLATE_RS = ROOT / "build/xlate-rs-ps5/xlate_rs.o"
CLANG_INC = paths.get("CLANG_RESOURCE", paths.LLVM / "host/lib/clang/21/include")
INSTALL_SIDE = ("romfs.c", "patches.c", "ov_zstd.c")
HEAP_GUARD_WRAPS = ["linear_context_with_opts", "ps5_heap_malloc", "ps5_heap_calloc", "ps5_heap_memalign",
                    "ps5_heap_realloc", "ps5_heap_free", "ps5_heap_usable_size", "ps5_heap_owns"]
DEPS = [paths.WORK / "openh264/libopenh264dec.a"] + [K.B / "lib" / l for l in ("libopus.a", "libvpx.a", "libzstd.a")]


def run(cmd):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"FAILED: {' '.join(map(str, cmd))[:300]}\n{(r.stdout + r.stderr)[-3000:]}")
    return r.stdout


def copy_headers(src: Path, dst: Path):
    for p in src.rglob("*"):
        if p.is_file() and p.suffix in (".h", ".hpp", ".inc", ".inl", ".def"):
            q = dst / p.relative_to(src)
            q.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(p, q)


def write_args(path: Path, args):
    path.write_text("".join(f"{a}\n" for a in args))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", type=Path, default=ROOT / "build/builder-kit")
    out = ap.parse_args().out.resolve()
    shutil.rmtree(out, ignore_errors=True)
    (out / "link").mkdir(parents=True)

    # runtime + translator in one object; the install-side files and modules.c are the console's
    skip = tuple(f"rt-src_{n}.o" for n in INSTALL_SIDE) + ("_modules.c.o",)
    objs = [o for o in sorted(RT_OBJ.glob("*.o")) if not o.name.endswith(skip)]
    dropped = len(list(RT_OBJ.glob("*.o"))) - len(objs)
    if dropped != 4:
        sys.exit(f"expected to leave out 4 runtime objects (3 install-side + modules.c), left out {dropped}")
    wraps = set()
    for o in objs:
        for l in run(["llvm-nm", "-g", "--defined-only", o]).splitlines():
            if " __wrap_f_" in l:
                wraps.add(l.split()[-1][len("__wrap_"):])
    run([*K.LD, "-r", *(a for w in sorted(wraps) for a in ("-u", f"__wrap_{w}")),
         *(a for w in HEAP_GUARD_WRAPS for a in ("-u", f"__wrap_{w}")), *objs, XLATE_RS, "-o", out / "link/rt.o"])
    (out / "wraps.txt").write_text("".join(f"{w}\n" for w in sorted(wraps)))

    # sources and headers
    (out / "install").mkdir()
    for n in INSTALL_SIDE:
        shutil.copy2(RT_SRC / n, out / "install" / n)
    copy_headers(RT_SRC, out / "include/rt")
    copy_headers(K.B / "sdk_include", out / "include/sdk")
    copy_headers(K.DEPS_INC, out / "include/deps")
    shutil.copytree(CLANG_INC, out / "clang/include")
    shutil.copy2(K.DEPS_INC / "volk.h", out / "include/deps/volk.h")

    # link inputs
    L = out / "link"
    shutil.copy2(K.B / "lib/app_crt.o", L)
    run(["objcopy", "--strip-debug", K.B / "lib/libvulkan_radeon.ps5.a", L / "libvulkan_radeon.ps5.a"])
    for l in K.CXX_LIBS:
        shutil.copy2(K.B / "lib" / l, L / l)
    for d in DEPS:
        shutil.copy2(d, L / d.name)
    for s in ("libSceAgc.so", "libSceAgcDriver.so"):
        shutil.copy2(K.B / "lib" / s, L / s)
    shutil.copytree(K.B / "sdk_lib", L / "sdk_lib")
    shutil.copy2(ROOT / "ps5/ld/ps5-pie-tls.ld", L / "ps5-pie-tls.ld")
    shutil.copy2(K.B / "ld/app-symbols.map", L / "app-symbols.map")
    ps = K.platform_syms()
    defs = list(K.DEFSYM_CORE) + [o for o in K.DEFSYM_OPT if f"ps5_{o}" in ps]
    (L / "radv-platform-local.map").write_text("{\n    local:\n" + "".join(f"        {n};\n" for n in defs) + "};\n")

    # argument lists
    rt_inc = ["-I{kit}/include/rt/platform_ps5", "-I{kit}/include/rt", "-I{kit}/include/rt/third_party",
              "-I{kit}/include/rt/third_party/imgui", "-I{kit}/include/rt/third_party/eglantine",
              "-I{kit}/include/rt/third_party/fidelityfx", "-I{kit}/include/rt/third_party/xess/inc"]
    sys_inc = ["-nostdinc", "-resource-dir", "{kit}/clang", "-isystem", "{kit}/clang/include",
               "-isystem", "{kit}/include/sdk", "-isystem", "{kit}/include/deps"]
    write_args(out / "cc_game.args", [
        "clang", "-target", "x86_64-unknown-freebsd14.0", "-march=znver2", "-std=gnu11", "-fPIC",
        "-fno-strict-aliasing", "-ffunction-sections", "-fdata-sections", "-w", "-fvisibility=hidden", "-O2", "-g0",
        "-fomit-frame-pointer", *sys_inc, "-I{kit}/include/rt", "-I{work}/gen"])
    write_args(out / "cc_rt.args", [
        "clang", "-target", "x86_64-sie-ps5", "-march=znver2", "-std=gnu11", "-fPIC", "-fno-strict-aliasing",
        "-ffunction-sections", "-fdata-sections", "-O2", "-w", "-D__PROSPERO__", "-DMKW_PS5_NATIVE", "-DYATMB_PS5",
        "-femulated-tls", "-fno-plt", "-Dvk_sync_finish=yatmb_vk_sync_finish", "-DVK_NO_PROTOTYPES",
        "-include", "{kit}/include/deps/volk.h", "-DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS", "-fno-jump-tables",
        *sys_inc, "-I{work}/gen", "-I{work}", *rt_inc])
    write_args(out / "link_r.args", ["-r", "-u", "main", "-u", "catchReturnFromMain", "@KEEP",
                                     *(a for w in HEAP_GUARD_WRAPS for a in ("-u", f"__wrap_{w}")),
                                     "{kit}/link/rt.o", "@GAME"])
    write_args(out / "link_final.args", [
        "-m", "elf_x86_64", "-pie", "-z", "max-page-size=0x4000", "--hash-style=gnu", "-T", "{kit}/link/ps5-pie-tls.ld",
        "--eh-frame-hdr", *(f"--wrap={n}" for n in (*K.WRAP_SYMS, *HEAP_GUARD_WRAPS)), "@WRAPS",
        *(f"--defsym={n}=ps5_{n}" for n in defs),
        "--version-script", "{kit}/link/radv-platform-local.map", "--version-script", "{kit}/link/app-symbols.map",
        "--exclude-libs=ALL", "-e", "_start",
        "{kit}/link/app_crt.o", "/yb/combined.o", *(f"{{kit}}/link/{d.name}" for d in DEPS),
        "{kit}/link/libSceAgc.so", "{kit}/link/libSceAgcDriver.so", "-L", "{kit}/link/sdk_lib",
        "--whole-archive", "{kit}/link/libvulkan_radeon.ps5.a", "--no-whole-archive",
        "--start-group", *(f"{{kit}}/link/{l}" for l in K.CXX_LIBS), "--end-group", "--as-needed",
        *(f"{{kit}}/link/sdk_lib/{s.name}" for s in sorted((K.B / "sdk_lib").glob("*.so")))])
    # the cc1 arguments clang's driver makes of those two, for one input (/yb/input.c): made here by the PC build of
    # the same driver (build_host.py's yb_host --cc1), so the console runs cc1 alone and never the driver
    host = ROOT / "build/builder-host/yb_host"
    if not host.is_file():
        subprocess.run([sys.executable, str(HERE / "build_host.py")], check=True)
    for kind in ("game", "rt"):
        r = subprocess.run([str(host), "--cc1", str(out / f"cc_{kind}.args")], capture_output=True, text=True)
        if r.returncode or "/yb/input.c" not in r.stdout:
            sys.exit(f"yb_host --cc1 cc_{kind}.args failed: {r.stderr[-2000:]}")
        (out / f"cc1_{kind}.args").write_text(r.stdout)
    import hashlib
    h = hashlib.sha256(b"llvm-21.1.8")
    h.update((out / "cc1_game.args").read_bytes())
    for f in sorted((out / "include").rglob("*")):
        if f.is_file():
            h.update(str(f.relative_to(out)).encode() + b"\0" + f.read_bytes())
    write_args(out / "build.txt", ["chunks=790", "seconds_typical=1768", f"kit_id={h.hexdigest()}"])
    write_args(out / "stubs.txt", ["{kit}/link/libSceAgc.so", "{kit}/link/libSceAgcDriver.so",
                                   *(f"{{kit}}/link/sdk_lib/{s.name}" for s in sorted((K.B / "sdk_lib").glob("*.so")))])
    shutil.copy2(ROOT / "tools/data/expected-yoshi102.json", out / "expected.json")
    # the progress bar's total while the lift is still running: the chunk count of the PC run of the same pipeline
    # kit_id: what the object cache (objcache/ on the console) keys every object by, besides the chunk itself: the
    # headers the chunks include and the cc1 flags. A kit with other headers or flags starts the cache over.
    # (written once cc1_game.args exists: below)

    # the title's other files (from the last PC-made title folder)
    title = paths.get("PS5_TITLE", paths.WORK / "PPSA99260")
    shutil.copytree(title / "sce_sys", out / "title/sce_sys")
    shutil.copytree(title / "sce_module", out / "title/sce_module")
    # the dashboard's backdrop (ps5/pic0.dds, BC7 3840x2160)
    if not (ROOT / "ps5/pic0.dds").is_file():
        subprocess.run([sys.executable, str(ROOT / "ps5/tools/make_backdrop.py")], check=True)
    if (ROOT / "ps5/pic0.dds").is_file():
        for name in ("pic0.dds", "pic1.dds"):
            shutil.copy2(ROOT / "ps5/pic0.dds", out / "title/sce_sys" / name)
    # as RecompStore's title, whose backdrop shows: pic0.dds and pic1.dds alone (no pic0.png, no pic2), and
    # attribute3 0x80040 in param.json (the value RecompStore 4.0 ships; ours had 0 and showed no backdrop)
    for extra in ("pic0.png", "pic2.dds"):
        (out / "title/sce_sys" / extra).unlink(missing_ok=True)
    pj = out / "title/sce_sys/param.json"
    p = json.loads(pj.read_text())
    p["attribute3"] = 0x80040
    pj.write_text(json.dumps(p, indent=2))
    # the ini for a title built on the console: the RomFS is the .nup the build used (modules.c's default), and there
    # is no PC shader cache to match (no xlate_id: the title's translator names its own cache keys)
    ini = [l for l in (ROOT / "ps5/yatmb.ini").read_text().splitlines()
           if not l.startswith(("romfs =", "xlate_id =", "vk_ssbo_align", "gather_bias", "# match the PC"))]
    # and every shader the title has recorded in play (shader-programs.bin / shader-answers.bin) is translated in the
    # background at start (boot.c prewarm_main), so a scene seen once never stutters again after a rebuild
    ini.append("test_prepare_shaders = 1")
    if ini and ini[0].startswith("#"):
        ini[0] = "# Yoshi and the Mysterious Book, PS5 (built on the console; the build writes romfs below)"
    (out / "title/yatmb.ini").write_text("\n".join(ini) + "\n")
    size = sum(p.stat().st_size for p in out.rglob("*") if p.is_file())
    print(f"kit in {out}: {size >> 20} MiB, {len(wraps)} wrap candidates")


if __name__ == "__main__":
    main()
