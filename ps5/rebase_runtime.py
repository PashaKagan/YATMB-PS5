"""Copy runtime/ to a PS5 source tree with the desktop guest addresses moved to the PS5 module base.

The lifted code and the runtime share absolute guest addresses (modules at 0x7000000000 on the desktop). On the PS5
that range is RADV's, so the modules go to PS5_BASE (160 GiB) and every address literal in the module/kernel/host-function
window, and every lifted-function name f_70xxxxxxxx, is moved by the same delta."""
import re, shutil, sys
from pathlib import Path

DESK, PS5 = 0x7000000000, int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x2800000000
LO, HI = DESK, DESK + 0x30000000          # modules, kernel region, host-function window
src, dst = Path(sys.argv[1]), Path(sys.argv[2])

lit = re.compile(r'0x(70[0-9a-fA-F]{8})(?=[^0-9a-fA-F]|$)')
name = re.compile(r'(\b|__wrap_|__real_)f_(70[0-9a-f]{8})\b')

def move(v): return v - DESK + PS5

def fix(text):
    text = name.sub(lambda m: f"{m.group(1)}f_{move(int(m.group(2), 16)):x}" if LO <= int(m.group(2), 16) < HI else m.group(0), text)
    def lit_sub(m):
        v = int(m.group(1), 16)
        return f"0x{move(v):x}" if LO <= v < HI else m.group(0)
    return lit.sub(lit_sub, text)

n = 0
for p in src.rglob("*"):
    if p.is_dir(): continue
    q = dst / p.relative_to(src)
    q.parent.mkdir(parents=True, exist_ok=True)
    if p.suffix in (".c", ".h", ".cpp", ".inc", ".hpp"):
        t = p.read_text(errors="surrogateescape")
        u = fix(t)
        if u != t: n += 1
        if not q.exists() or q.read_text(errors="surrogateescape") != u:
            q.write_text(u, errors="surrogateescape")
    elif not q.exists() or q.stat().st_mtime < p.stat().st_mtime:
        shutil.copy2(p, q)
print(f"rebased {n} files into {dst}")
