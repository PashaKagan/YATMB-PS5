"""Where the PS5 build finds its inputs and puts its outputs. Every ps5/ script takes its paths from here.

Defaults are under the repo's build/ (gitignored). Override any of them with an environment variable, or once for a
machine in ps5/paths.local (gitignored), one NAME=VALUE per line, e.g. PS5_KIT=/opt/mkw-pit-stop-0.5.0/setup.

  PS5_KIT    Pit Stop's setup folder (exploitizm/mkw-pit-stop release 0.5.0: zig, ps5-bundle)  build/pitstop/setup
  PS5_DEPS   extra sources: inc/ (volk, Vulkan headers), openh264/, PS5_VulkanTemplate/      build/ps5-deps
  PS5_LLVM   LLVM 21.1.8 for the on-console builder (ps5/tools/build_llvm.sh)               build/llvm
  PS5_WORK   build outputs: rt-src/, rt2/, gen-obj/, openh264/, PPSA99260/, ...              build/ps5
  PS5_GAME   the game's files: exefs/, gen/ (the lifted C), ps5gen/ (modules.c, RomFS)       game

  python ps5/paths.py --sh     prints them as shell exports (ps5/*.sh: eval "$(python3 ps5/paths.py --sh)")
"""
import os, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
_local = {}
_lf = ROOT / "ps5" / "paths.local"
if _lf.is_file():
    for line in _lf.read_text().splitlines():
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            k, v = line.split("=", 1)
            _local[k.strip()] = v.strip()


def get(name: str, default: Path) -> Path:
    return Path(os.environ.get(name) or _local.get(name) or default)


KIT = get("PS5_KIT", ROOT / "build/pitstop/setup")
DEPS = get("PS5_DEPS", ROOT / "build/ps5-deps")
LLVM = get("PS5_LLVM", ROOT / "build/llvm")
WORK = get("PS5_WORK", ROOT / "build/ps5")
GAME = get("PS5_GAME", ROOT / "game")
TOOLS = ROOT / "ps5" / "tools"

if __name__ == "__main__" and "--sh" in sys.argv:
    for k, v in (("PS5_KIT", KIT), ("PS5_DEPS", DEPS), ("PS5_LLVM", LLVM), ("PS5_WORK", WORK), ("PS5_GAME", GAME)):
        print(f"export {k}='{v}'")
