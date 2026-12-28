"""Make the release zip of the builder title: what a GitHub release carries, and what RecompStore, ProsperoStore and
the PS5 homebrew catalog install.

  python ps5/builder/make_release.py --version 0.7.0 [--src build/PPSA99260-builder] [--out build/release]

The zip holds one folder, PPSA99260/, at its top (the catalogs' rule), with the builder's eboot.bin, sce_sys/
(param.json with contentVersion raised from --version, icon0.png, the dashboard backdrop), sce_module/, yatmb.ini and
builder/ (the kit, the font). No game files: the player's .nup is picked on the console. Prints the zip's size and
SHA-256 (the catalogs' and the store's digest). The release tag should be v<version>.
"""
import argparse, hashlib, json, re, shutil, sys, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


LEGAL = """Yoshi and the Mysterious Book - PS5 (PPSA99260), release {version}
https://github.com/PashaKagan/YATMB-PS5

No game code, shaders or assets are in this release. The game is built on the console from the player's own dump.

This release is free software under the GNU General Public License, version 3 or later (LICENSE.txt). Its PS5 titles
link the PS5 payload SDK fork's platform layer (GPL-3.0-or-later), so the release files are GPL-3.0-or-later as a
whole. The complete corresponding source of every part:

  The port, its runtime, recompiler, builder and scripts   https://github.com/PashaKagan/YATMB-PS5 (tag v{version})
  Upstream YATMB (GPL-3.0-or-later)                        https://github.com/STS78721/YATMB
  Pit Stop: PS5 platform layer, ps5-bundle, ps5link,       https://github.com/exploitizm/mkw-pit-stop
    builder kit (MIT; its releases carry the complete         (release 0.5.0: source/*.tar.gz, source/SOURCES.txt)
    source of the bundle's GPL and MIT parts)
  PS5_PayloadSDK / PS5_Vulkan (GPL-3.0-or-later)           https://github.com/mihawk-99/PS5_PayloadSDK
                                                           https://github.com/mihawk-99/PS5_Vulkan
  PS5_Mesa (RADV for the PS5, MIT)                         https://github.com/mihawk-99/PS5_Mesa
  PS5_VulkanTemplate (MIT)                                 https://github.com/mihawk-99/PS5_VulkanTemplate
  totk-ps5-recomp (heap guard)                             https://github.com/Cloudiny/totk-ps5-recomp
  LLVM 21.1.8 (Apache-2.0 WITH LLVM-exception), with       https://github.com/llvm/llvm-project (llvmorg-21.1.8)
    Pit Stop's patches (ps5/patches in the port's repo)
  Dear ImGui (MIT)                                         https://github.com/ocornut/imgui
  OpenH264 (BSD-2-Clause)                                  https://github.com/cisco/openh264
  libopus, libvpx, zstd (BSD)                              https://opus-codec.org, https://chromium.googlesource.com/webm/libvpx,
                                                           https://github.com/facebook/zstd
  Roboto (Apache-2.0)                                      builder/LICENSE-Roboto.txt

Yoshi and the Mysterious Book and Yoshi are trademarks of Nintendo. PlayStation and PS5 are trademarks of Sony
Interactive Entertainment Inc. This is an unofficial, non-commercial fan project, not affiliated with or endorsed by
Nintendo, Sony Interactive Entertainment or any game publisher.
"""


def content_version(v: str) -> str:
    """0.7.0 -> 00.700.000: the PlayStation XX.YYY.ZZZ form, ordered as the version is."""
    m = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", v)
    if not m or int(m[1]) > 99 or int(m[2]) > 9 or int(m[3]) > 99999:
        sys.exit(f"--version {v}: want MAJOR.MINOR.PATCH with MAJOR < 100, MINOR < 10, PATCH < 100000")
    return f"{int(m[1]):02d}.{int(m[2])}{int(m[3]) // 1000:02d}.{int(m[3]) % 1000:03d}"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--version", required=True)
    ap.add_argument("--src", type=Path, default=ROOT / "build/PPSA99260-builder")
    ap.add_argument("--out", type=Path, default=ROOT / "build/release")
    a = ap.parse_args()
    param = json.loads((a.src / "sce_sys/param.json").read_text())
    tid = param["titleId"]
    stage = a.out / "stage" / tid
    shutil.rmtree(a.out / "stage", ignore_errors=True)
    shutil.copytree(a.src, stage, ignore=shutil.ignore_patterns("*.log", "shader-cache", "saves", "exefs", "romfs-index.bin",
                                                                 "*.nup", "game.bin", "builder.bin"))
    param["contentVersion"] = content_version(a.version)
    (stage / "sce_sys/param.json").write_text(json.dumps(param, indent=2))
    (stage / "LEGAL.txt").write_text(LEGAL.format(version=a.version))
    shutil.copy2(ROOT / "LICENSE", stage / "LICENSE.txt")
    for need in ("eboot.bin", "sce_sys/param.json", "sce_sys/icon0.png", "builder/kit/expected.json"):
        if not (stage / need).is_file():
            sys.exit(f"{need} is missing from {a.src}")
    a.out.mkdir(parents=True, exist_ok=True)
    z = a.out / f"{tid}.zip"
    with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for f in sorted(stage.rglob("*")):
            if f.is_file():
                zf.write(f, f.relative_to(stage.parent).as_posix())
    h = hashlib.sha256(z.read_bytes()).hexdigest()
    print(f"{z}: {z.stat().st_size >> 20} MiB, contentVersion {param['contentVersion']}, sha256 {h}")
    print(f"tag the release v{a.version} and attach {z.name}")


if __name__ == "__main__":
    main()
