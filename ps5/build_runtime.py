"""Compile YATMB's runtime for the PS5 (zig + the Pit Stop kit) into objects; report failures. Usage: build_runtime.py [--jobs N]"""
import os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import kit

ROOT = Path(__file__).resolve().parent.parent
RT = Path(os.environ.get("PS5_RT", str(ROOT / "runtime")))  # normally WORK/rt-src (ps5/rebase_runtime.py)
import paths
OUT = paths.get("PS5_OBJ", paths.WORK / "rt2")
GENS = [Path(p) for p in os.environ.get("PS5_GEN", f"{paths.GAME / 'gen'}:{paths.GAME / 'ps5gen'}").split(":")]   # layout.h, patches.h, romfs_config.h, modules.c
TEMPLATE = paths.get("PS5_TEMPLATE", paths.DEPS / "PS5_VulkanTemplate")
SKIP_TOP = lambda n: (n.rsplit(".", 1)[0].endswith("_win") or n in {"win32.c"})
EXCLUDE = set(os.environ.get("PS5_EXCLUDE", "").split(",")) - {""}

def sources():
    pats = ("*.c", "*.cpp", "ui/*.cpp", "third_party/imgui/*.cpp", "third_party/imgui/backends/*.cpp")
    out = [p for pat in pats for p in sorted(RT.glob(pat)) if not SKIP_TOP(p.name) and p.name not in EXCLUDE]
    out += sorted((RT / "platform_ps5").glob("*.c"))
    out += sorted((RT / "ps5").glob("*.c")) if (RT / "ps5").is_dir() else []
    out += [TEMPLATE / "ps5/src/platform.c", kit.DEPS_INC / "volk.c"]
    out += [g / "modules.c" for g in GENS if (g / "modules.c").is_file()]
    return out

COMMON = ["-fPIC", "-fno-strict-aliasing", "-ffunction-sections", "-fdata-sections", "-O2", "-w",
          "-D__PROSPERO__", "-DMKW_PS5_NATIVE", "-DYATMB_PS5", "-femulated-tls", "-fno-plt", "-Dvk_sync_finish=yatmb_vk_sync_finish", "-DVK_NO_PROTOTYPES", "-include", str(kit.DEPS_INC / "volk.h"),
          "-DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS", "-fno-jump-tables", *kit.SYS_INC,
          *(f"-I{g}" for g in GENS), f"-I{RT / 'platform_ps5'}", f"-I{RT}", f"-I{RT / 'third_party'}", f"-I{RT / 'third_party/imgui'}",
          f"-I{TEMPLATE / 'ps5/src'}", f"-I{RT / 'third_party/eglantine'}", f"-I{RT / 'third_party/fidelityfx'}", f"-I{RT / 'third_party/xess/inc'}", f"-I{paths.DEPS / 'openh264/codec/api'}"]
CXXINC = ["-isystem", str(kit.B / "sdk_include/c++/v1")]

def one(src: Path):
    rel = src.relative_to(src.anchor)
    obj = OUT / (str(rel).replace("/", "_") + ".o")
    if obj.is_file() and obj.stat().st_mtime > src.stat().st_mtime and not os.environ.get("PS5_FORCE"):
        return obj, ""
    if src.suffix == ".cpp":
        cmd = [*kit.CXX, "-std=c++20", "-nostdinc++", *CXXINC, *COMMON, f"-I{RT / 'ui'}", "-c", src, "-o", obj]
    else:
        cmd = [*kit.CC, "-std=gnu11", *COMMON, "-c", src, "-o", obj]
    if src.name == "platform.c" and "VulkanTemplate" in str(src):
        cmd.insert(-4, "-DscePadRead=ps5_pad_read_tap") if os.environ.get("PS5_PAD_TAP") else None
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    return obj, ("" if r.returncode == 0 else f"== {src}\n{r.stderr[-1500:]}")

if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    jobs = int(sys.argv[sys.argv.index("--jobs") + 1]) if "--jobs" in sys.argv else os.cpu_count()
    objs, errs = [], []
    with ThreadPoolExecutor(jobs) as ex:
        for obj, err in ex.map(one, sources()):
            (errs.append(err) if err else objs.append(obj))
    Path(OUT / "errors.txt").write_text("\n".join(errs))
    print(f"compiled {len(objs)}, failed {len(errs)}")
    for e in errs: print(e.split("\n")[0])
