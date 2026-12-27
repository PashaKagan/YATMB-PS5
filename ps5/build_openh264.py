"""Build OpenH264's decoder (C++ only, no asm) as a static library for the PS5 kit."""
import subprocess, sys
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, str(Path(__file__).parent))
import kit
SRC = Path("/home/claude/deps/openh264"); OUT = Path("/home/claude/build/openh264"); OUT.mkdir(parents=True, exist_ok=True)
files = sorted((SRC / "codec/decoder/core/src").glob("*.cpp")) + sorted((SRC / "codec/decoder/plus/src").glob("*.cpp")) \
      + sorted((SRC / "codec/common/src").glob("*.cpp"))
inc = [f"-I{SRC / p}" for p in ("codec/api/wels", "codec/api", "codec/common/inc", "codec/decoder/core/inc", "codec/decoder/plus/inc")]
flags = ["-std=c++17", "-nostdinc++", "-isystem", str(kit.B / "sdk_include/c++/v1"), "-O2", "-fPIC", "-w",
         "-ffunction-sections", "-fdata-sections", "-D__PROSPERO__", "-DNDEBUG", *kit.SYS_INC, *inc]
def one(f):
    o = OUT / (f.stem + ".o")
    r = subprocess.run([*map(str, kit.CXX), *flags, "-c", str(f), "-o", str(o)], capture_output=True, text=True)
    return o, (r.returncode, r.stderr[-1200:])
with ThreadPoolExecutor(2) as ex: res = list(ex.map(one, files))
bad = [(o, e) for o, (rc, e) in res if rc]
for o, e in bad: print("FAIL", o.name, e)
if not bad:
    lib = OUT / "libopenh264dec.a"; lib.unlink(missing_ok=True)
    subprocess.run(["llvm-ar", "rcs", str(lib), *[str(o) for o, _ in res]], check=True)
    print("built", lib, lib.stat().st_size)
