"""Build the "Build on this PS5" title for Yoshi: a title folder (PPSA99260) whose eboot.bin is the builder.

  python ps5/builder/build_title.py --out build/PPSA99260-builder

Needs: LLVM 21.1.8 cross-built for the PS5 (PS5_LLVM/ps5 from ps5/tools/build_llvm.sh, Pit Stop's patches; its clang and lld libraries),
build/recomp-ps5/recomp_ps5.o (ps5/build_recomp_ps5.py) and the kit (ps5/builder/kit.py, copied to builder/kit).
The eboot has no game: yb_ui.cpp shows the picker, the version check and the progress (Dear ImGui on RADV),
yb_build.c builds the game into the title folder and replaces this eboot with the game's.
"""
import argparse, json, os, shutil, subprocess, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import kit as K

ROOT = HERE.parent.parent
import paths
LLVM = paths.LLVM
RECOMP = ROOT / "build/recomp-ps5/recomp_ps5.o"
KIT_DIR = paths.get("PS5_BUILDER_KIT", ROOT / "build/builder-kit")
PS5LINK = paths.get("PS5LINK", paths.WORK / "ps5link/ps5link")


def run(cmd, **kw):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)
    if r.returncode:
        Path("/tmp/last_cmd.txt").write_text("\n".join(map(str, cmd)))
        sys.exit(f"FAILED: {' '.join(map(str, cmd))[:400]}\n{(r.stdout + r.stderr)[-4000:]}")
    return r.stdout


AGC = [K.B / "lib/libSceAgc.so", K.B / "lib/libSceAgcDriver.so"]


def ps5link_tool():
    """The PC side of ps5link (Pit Stop's ps5link/main.c over the same module.c/self.c the console builder links)."""
    if not PS5LINK.is_file():
        PS5LINK.parent.mkdir(parents=True, exist_ok=True)
        src = HERE / "ps5link"
        run(["cc", "-O2", "-std=gnu11", *(src / f for f in ("main.c", "module.c", "self.c", "sha1.c", "sha256.c")),
             "-o", PS5LINK])


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", type=Path, default=ROOT / "build/PPSA99260-builder")
    ap.add_argument("--title-id", default="PPSA99260", help="another id installs the builder beside the game (a test)")
    ap.add_argument("--name", default="Yoshi and the Mysterious Book")
    args = ap.parse_args()
    out = args.out.resolve()
    work = ROOT / "build/builder-obj"
    work.mkdir(parents=True, exist_ok=True)
    cc = [*K.CC, *K.SYS_INC, "-std=gnu11", "-O2", "-fPIC", "-femulated-tls", "-ffunction-sections", "-fdata-sections"]
    cxx = [*K.CXX, "-std=c++17", "-nostdinc++", "-isystem", K.B / "sdk_include/c++/v1", *K.SYS_INC, "-O2", "-fPIC",
           "-femulated-tls", "-fno-rtti", "-fno-exceptions", "-ffunction-sections", "-fdata-sections",
           "-D__STDC_CONSTANT_MACROS", "-D__STDC_FORMAT_MACROS", "-D__STDC_LIMIT_MACROS",
           f"-I{LLVM / 'src/llvm/include'}", f"-I{LLVM / 'ps5/include'}", f"-I{LLVM / 'src/clang/include'}",
           f"-I{LLVM / 'ps5/tools/clang/include'}", f"-I{LLVM / 'src/lld/include'}"]
    objs = []
    for src in ["yb_main.c", "yb_build.c", "yb_stubs.c", "hooks.c", "ps5link/module.c", "ps5link/self.c", "ps5link/sha1.c",
                "ps5link/sha256.c"]:
        o = work / (src.replace("/", "_") + ".o")
        run([*cc, "-c", HERE / src, "-o", o]); objs.append(o)
    o = work / "ps5_title_dir.c.o"   # shared with the game's runtime
    run([*cc, "-c", ROOT / "runtime/platform_ps5/ps5_title_dir.c", "-o", o]); objs.append(o)
    for src in ["compile.cpp", "link.cpp"]:
        o = work / (src + ".o")
        run([*cxx, "-c", HERE / src, "-o", o]); objs.append(o)
    # the screens: Dear ImGui and its Vulkan backend through volk, on RADV
    imgui = ROOT / "runtime/third_party/imgui"
    vk = ["-DVK_NO_PROTOTYPES", "-DIMGUI_IMPL_VULKAN_USE_VOLK", f"-I{imgui}"]
    for src in [HERE / "yb_ui.cpp", imgui / "imgui.cpp", imgui / "imgui_draw.cpp", imgui / "imgui_tables.cpp",
                imgui / "imgui_widgets.cpp", imgui / "backends/imgui_impl_vulkan.cpp"]:
        o = work / ("ui_" + src.name + ".o")
        run([*cxx, *vk, "-c", src, "-o", o]); objs.append(o)
    o = work / "volk.o"
    run([*cc, "-DVK_NO_PROTOTYPES", "-c", K.DEPS_INC / "volk.c", "-o", o]); objs.append(o)
    objs.append(RECOMP)
    archives = sorted(p for p in (LLVM / "ps5/lib").glob("lib*.a") if p.name.startswith(("libclang", "libLLVM", "liblld")))
    # the relocatable link keeps what main needs; --gc-sections drops the rest of LLVM
    combined = work / "combined.o"
    run([*K.LD, "-r", "--gc-sections", "-u", "main", "-u", "catchReturnFromMain", *objs,
         "--start-group", *archives, "--end-group", "-o", combined])
    ps = K.platform_syms()
    defs = list(K.DEFSYM_CORE) + [o for o in K.DEFSYM_OPT if f"ps5_{o}" in ps]
    local_map = work / "radv-platform-local.map"
    local_map.write_text("{\n    local:\n" + "".join(f"        {n};\n" for n in defs) + "};\n")
    pie = work / "pie.elf"
    run([*K.LD, "-m", "elf_x86_64", "-pie", "-z", "max-page-size=0x4000", "--hash-style=gnu",
         "-T", ROOT / "ps5/ld/ps5-pie-tls.ld", "--eh-frame-hdr", "--gc-sections",
         *(f"--wrap={n}" for n in K.WRAP_SYMS if n != "memcmp"),   # __wrap_memcmp is the game runtime's
         *(f"--defsym={n}=ps5_{n}" for n in defs),
         "--undefined-version", "--version-script", local_map, "--version-script", K.B / "ld/app-symbols.map", "--exclude-libs=ALL",
         "-e", "_start", K.B / "lib/app_crt.o", combined, *AGC, "-L", K.B / "sdk_lib",
         "--whole-archive", K.B / "lib/libvulkan_radeon.ps5.a", K.B / "lib/libps5platform.a", "--no-whole-archive",
         "--start-group", *(K.B / "lib" / l for l in K.CXX_LIBS), "--end-group", "--as-needed",
         *sorted((K.B / "sdk_lib").glob("*.so")), "-o", pie])
    out.mkdir(parents=True, exist_ok=True)
    ps5link_tool()
    elf = work / "eboot.elf"
    run([PS5LINK, "link", "--in", pie, "--out", elf, "--stub-dir", K.B / "sdk_lib",
         *(a for s in AGC for a in ("--stub", s)), "--module-sdk", "0x02000009", "--companion-sdk", "0x08050001", "--file-name", "eboot.elf"])
    run([PS5LINK, "self", elf, out / "eboot.bin"])
    # the title's metadata from the kit (the game's), the kit itself under builder/kit
    for d in ("sce_sys", "sce_module"):
        shutil.rmtree(out / d, ignore_errors=True)
        shutil.copytree(KIT_DIR / "title" / d, out / d)
    shutil.copy2(KIT_DIR / "title/yatmb.ini", out / "yatmb.ini")
    shutil.rmtree(out / "builder/kit", ignore_errors=True)
    shutil.copytree(KIT_DIR, out / "builder/kit")
    shutil.copy2(ROOT / "runtime/ui/fonts/Roboto-Medium.ttf", out / "builder/Roboto-Medium.ttf")
    shutil.copy2(ROOT / "runtime/ui/fonts/LICENSE-Roboto.txt", out / "builder/LICENSE-Roboto.txt")
    (out / "builder/target.txt").write_text(f"/data/homebrew/{args.title_id}\n")
    p = json.loads((out / "sce_sys/param.json").read_text())
    if args.title_id != p["titleId"]:
        p["titleId"] = args.title_id; p["conceptId"] = args.title_id[4:]
        p["contentId"] = p["contentId"].replace("PPSA99260", args.title_id)
    p["localizedParameters"]["en-US"]["titleName"] = args.name
    (out / "sce_sys/param.json").write_text(json.dumps(p, indent=2))
    print(f"{out / 'eboot.bin'}: {(out / 'eboot.bin').stat().st_size >> 20} MiB")


if __name__ == "__main__":
    main()
