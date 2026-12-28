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
