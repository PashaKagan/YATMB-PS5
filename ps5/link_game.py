"""Link the PS5 eboot: runtime objects + lifted game objects, wraps for the runtime's __wrap_f_* replacements."""
import os, subprocess, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import kit

RT_OBJ = Path(os.environ.get("PS5_OBJ", "/home/claude/build/rt2"))
GEN_OBJ = Path(os.environ.get("PS5_GEN_OBJ", "/home/claude/build/gen-obj"))
OUT = Path(os.environ.get("PS5_TITLE", "/home/claude/build/PPSA99260"))
objs = sorted(RT_OBJ.glob("*.o")) + sorted(GEN_OBJ.glob("*.o"))
# The in-title shader translator (ps5/build_xlate_ps5.py): native TLS, so the layout with a PT_TLS segment.
XLATE = Path(__file__).resolve().parent.parent / "build/xlate-ps5/xlate_aot.o"
script = None
if XLATE.is_file() and os.environ.get("PS5_XLATE", "1") != "0":
    objs.append(XLATE); script = Path(__file__).resolve().parent / "ld/ps5-pie-tls.ld"
# the Rust translator (st-sm86-spirv, ps5/build_recomp_ps5.py --xlate)
XLATE_RS = Path(__file__).resolve().parent.parent / "build/xlate-rs-ps5/xlate_rs.o"
if XLATE_RS.is_file():
    objs.append(XLATE_RS)

wraps = set()
for o in RT_OBJ.glob("*.o"):
    out = subprocess.run(["llvm-nm", "-g", "--defined-only", str(o)], capture_output=True, text=True).stdout
    wraps |= {l.split()[-1][len("__wrap_"):] for l in out.splitlines() if " __wrap_f_" in l}
gen_defs = set()
for o in GEN_OBJ.glob("*.o"):
    out = subprocess.run(["llvm-nm", "-g", "--defined-only", "--format=just-symbols", str(o)], capture_output=True, text=True).stdout
    gen_defs |= {l for l in out.split() if l.startswith("f_")}
missing = sorted(w for w in wraps if w not in gen_defs)
wraps = {w for w in wraps if w in gen_defs}
defsyms = [(f"__real_{w}", "0") for w in missing]
print(f"{len(missing)} overrides target functions this game lacks")
HEAP_GUARD_WRAPS = ["linear_context_with_opts", "ps5_heap_malloc", "ps5_heap_calloc", "ps5_heap_memalign",
                    "ps5_heap_realloc", "ps5_heap_free", "ps5_heap_usable_size", "ps5_heap_owns"]   # port_heap_guard_ps5.c
deps = [Path("/home/claude/build/openh264/libopenh264dec.a")] + [kit.B / "lib" / l for l in ("libopus.a", "libvpx.a", "libzstd.a")]
print(f"{len(objs)} objects, {len(wraps)} wrapped guest functions")
e = kit.link(objs, Path("/home/claude/build/link-game"), OUT, "PPSA99260", "Yoshi and the Mysterious Book",
             dep_libs=deps, extra_wrap=sorted(wraps) + HEAP_GUARD_WRAPS, extra_defsym=defsyms, linker_script=script)
print("built", e, e.stat().st_size)
