import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parent))
import kit
here = Path(__file__).parent; work = Path("/home/claude/build/smoke"); work.mkdir(parents=True, exist_ok=True)
flags = ["-std=gnu11", "-O2", "-fPIC", "-ffunction-sections", "-fdata-sections", *kit.SYS_INC, "-DVK_NO_PROTOTYPES",
         "-include", str(kit.DEPS_INC / "volk.h")]
objs = []
for src in (here / "smoke/smoke.c", kit.DEPS_INC / "volk.c"):
    o = work / (src.stem + ".o"); kit.run([*kit.CC, *flags, "-c", src, "-o", o]); objs.append(o)
e = kit.link(objs, work / "link", Path("/home/claude/build/PPSA99261"), "PPSA99261", "Yoshi PS5 Smoke")
print("built", e, e.stat().st_size)
