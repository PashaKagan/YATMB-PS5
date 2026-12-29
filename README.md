<div align="center">

<img src="ps5/icon0.png" width="128" alt="Yoshi and the Mysterious Book PS5 icon">

# Yoshi and the Mysterious Book - PS5

### A native PlayStation 5 port of SteelTemple YATMB, built on your PS5 from your own dump

*A homebrew port for jailbroken PS5 consoles. Not an emulator: the game's code is recompiled for the PS5's CPU.*

[![Platform](https://img.shields.io/badge/platform-PS5%20(jailbroken)-003791?style=for-the-badge&logo=playstation&logoColor=white)](#what-you-need)
[![Game version](https://img.shields.io/badge/game-1.0.2-60E244?style=for-the-badge&labelColor=0C1E12)](#what-you-need)
[![Title ID](https://img.shields.io/badge/title-PPSA99260-FFE060?style=for-the-badge&labelColor=0C1E12)](#install)
[![Release](https://img.shields.io/badge/release-0.7.1-FFE060?style=for-the-badge&labelColor=0C1E12)](https://github.com/PashaKagan/YATMB-PS5/releases)
[![License](https://img.shields.io/badge/license-GPL--3.0%2B-blue?style=for-the-badge)](#licences-credits-and-disclaimer)

**[What you need](#what-you-need)** · **[Install](#install)** · **[Build on the PS5](#build-the-game-on-the-ps5)** · **[Update](#update-and-rebuild)** · **[Known issues](#known-issues)** · **[Troubleshooting](#troubleshooting)** · **[Build from source](#building-from-source)** · **[Credits](#licences-credits-and-disclaimer)**

</div>

---

> [!IMPORTANT]
> **No game files are included.** You need your own legally dumped copy of **Yoshi and the Mysterious Book**
> (Nintendo Switch 2) with **update 1.0.2**, as one `.nup` file. This repository and its releases contain only the
> recompiler, the runtime and the on-console builder.

> [!WARNING]
> **Early release.** The whole flow (install, build on the PS5, play) works on the developer's console, but it has
> been tested on one console so far. See [Known issues](#known-issues) before you start.

This is a port of **[SteelTemple YATMB](https://github.com/STS78721/YATMB)**, the static recompilation of *Yoshi and
the Mysterious Book* for Windows, Linux and Steam Deck, to the PS5. Its PS5 platform layer, builder kit and on-console
build design come from **[Pit Stop](https://github.com/exploitizm/mkw-pit-stop)**, the PS5 port of mkw-recomp.

- **You bring the game.** The title builds the game on the console from your own `.nup`. Nothing of the game is in
  this repository or its releases.
- **No PC needed.** The title lifts the game's ARM64 code to C, compiles it with clang and links it with lld, all
  inside the PS5 title, in about 30 minutes. Later rebuilds reuse what was compiled before.
- **Not an emulator.** The game's code runs as native x86-64 code on the PS5's Zen 2 CPU. NVN 2, the Switch 2
  graphics API, runs on Vulkan through Mesa's RADV for the PS5, and the game's shaders are translated to SPIR-V on
  the console by `st-sm86-spirv`, the same translator as the PC release.

> Looking for the **PC version** (Windows, Linux, Steam Deck)? That is upstream:
> [**STS78721/YATMB**](https://github.com/STS78721/YATMB). Its README is kept here as
> [docs/README-PC.md](docs/README-PC.md).

## What you need

| | |
|---|---|
| **A jailbroken PS5** | A payload loader (`etaHEN` or `elfldr`), `kstuff`, and **ShadowMountPlus** (1.7 Beta 5 or newer) so the title in `/data/homebrew` shows on the home screen. Firmware support follows your jailbreak. Developed and tested on firmware **14.42**. |
| **Your game dump** | *Yoshi and the Mysterious Book* from your own Switch 2, decrypted, as **one `.nup` file with update 1.0.2 merged** (about 19.5 GB, for example `Yoshi and the Mysterious Book [0400245021D2C000][v131072][Standalone Update v1.0.2].nup`). The builder checks the file's program ID and every ExeFS module's SHA-256 before it builds. |
| **A way to copy files** | An FTP server on the PS5 (ftpsrv or etaHEN's) and an FTP client (FileZilla, WinSCP), or an **exFAT** USB drive. |
| **Free space** | About **1.5 GB** during the build, plus about **0.8 GB** kept for the object cache that makes rebuilds fast. The game itself is about 600 MB. |
| **A controller** | A DualSense. |

The `.nup` stays where you put it: the game reads its RomFS from it in place every time you play, so keep it on the
console (or keep that USB drive connected).

## Install

1. **Copy the title.** Download `PPSA99260.zip` from the [latest release](https://github.com/PashaKagan/YATMB-PS5/releases)
   and extract it. Upload the `PPSA99260` folder to `/data/homebrew/` on the PS5 (FTP), so that you have
   `/data/homebrew/PPSA99260/eboot.bin`. Extended storage (`/mnt/ext0/homebrew`, `/mnt/ext1/homebrew`) and USB
   drives (`/mnt/usbN/homebrew`) work too.
2. **Copy your dump.** Put your `.nup` on the console: in the title's own folder (`/data/homebrew/PPSA99260/`), in
   `/data/yatmb-ps5/`, `/data/homebrew/`, `/data/`, or the root of a USB drive. Any other folder works as well: the
   builder has a file browser.
3. **Register the title.** ShadowMountPlus picks up the new folder; *Yoshi and the Mysterious Book* appears on the
   home screen.

## Build the game on the PS5

1. **Start *Yoshi and the Mysterious Book*** from the home screen. The first start is the builder.
2. **Pick your dump.** The builder opens on the `.nup` it found, or browse to it (d-pad, **Cross** to open, **Circle**
   to go back, **L1 / R1** to page). Each `.nup` you highlight is checked and marked:
   - green **version 1.0.2, ready**: build it;
   - **Yoshi, wrong version (needs update 1.0.2)**: dump the game again with the update merged;
   - **another game**, or **can't be read**.
3. **Confirm** (version, file, free space) and press **Cross**. The screen shows the five steps, a progress bar, the
   time left and the log. It takes about **30 minutes** (1768 s on the developer's console: 29 minutes compiling 790
   chunks on 8 threads, 15 seconds linking). Keep the console on and the title open. **Circle** stops the build.
4. When it says **Build complete**, press **Cross** to exit and start the game again from the home screen.

The builder replaces its own `eboot.bin` with the game's and keeps itself as `builder/builder.bin`.

## Update and rebuild

- **Update the port:** upload the new release's `PPSA99260` folder over the old one (or let a store update it). Your
  saves, the `.nup`, the ExeFS and the shader caches stay. The new release's `eboot.bin` is the new builder, so the
  next start rebuilds the game. Chunks that did not change come from the object cache: a rebuild where little
  changed takes about a minute instead of half an hour.
- **Rebuild without an update** (a new dump, or after a failed build): hold **L1 + R1** for a second in the game's first 20 seconds. The
  builder comes back. In the builder, **Triangle** returns to the game without a rebuild.

**Saves** are in `/data/yatmb-ps5/profile/` (outside the title folder: reinstalling the title keeps them). Back up
that folder to keep your progress.

## Buttons

The game shows the Switch's button names. By default the buttons sit where an Xbox-style pad has them:

| Shown in the game | On the DualSense |
|---|---|
| A | ✕ |
| B | ○ |
| X | △ |
| Y | □ |
| L, R | L1, R1 |
| ZL, ZR | L2, R2 |
| + | Options |
| − | Press the touch pad |
| Left and right stick click | L3, R3 |

To use the Switch's positions instead (A on ○, B on ✕), set `pad_layout = nintendo` in `yatmb.ini` in the game's folder.

Hold **L1 + R1** for a second in the game's first 20 seconds to go back to the builder and build again.

## Known issues

- **Tested on one console.** Install, build, play and save restore were tested end to end on the developer's PS5
  (firmware 14.42); other setups may find new problems. Please report them.
- **The book menu (Book Hub) runs at about 42-55 fps**, gameplay at a locked 60 (the Switch 2 runs the game at up to
  60). The menu is heavy on the PC build too. 0.7.4 lets the GPU read the game's memory in place instead of copies,
  which took the menu from about 25-35 fps.
- **The home screen backdrop** (the picture behind the title when it is highlighted) is not confirmed yet. The console
  keeps its own copies of a homebrew title's icon, name and backdrop from the first time it registered the title, and
  deleting the tile did not renew them on the test console. The builder runs sandboxed and cannot renew them itself.
  If an earlier install left the old look, copy the title's `sce_sys/param.json`, `icon0.png`, `pic0.dds` and
  `pic1.dds` into `/user/appmeta/PPSA99260/` (and `param.json` into `/system_data/priv/appmeta/PPSA99260/`) over FTP,
  then restart the PS5. A first install of 0.7.4 should not need this.
- **Installs outside `/data/homebrew`** (extended storage, USB) and installs under another title ID are supported by
  the code (the builder finds its folder by its title ID and `eboot.bin`) but not tested on a console.
- **Free space** may show as unknown on the confirm screen; the build then needs about 1.5 GB.
- **First play:** each shader is translated the first time it is seen, so new areas stutter briefly once, then the
  shader caches in the title folder make them smooth.
- **Rest Mode** during play is untested.
- **Only update 1.0.2** is supported, as in the PC release.

## Troubleshooting

| Problem | What to do |
|---|---|
| The builder says *can't be read* | The `.nup` is incomplete or damaged: check its size, copy it again. The reason is shown under the list. |
| *Wrong version* | The dump lacks update 1.0.2. Dump the game again with the update merged into one `.nup`. |
| The build stops with an error | The error is on screen; the full log is `/data/yatmb-ps5/logs/builder.log`. Press **Cross** to pick a dump again. |
| The console crashes during a build | Start the title again: chunks compiled before the crash come from the object cache. Please report it with the log. |
| The game does not start after a build | Check `/data/yatmb-ps5/logs/yatmb.log`. To build again, hold **L1 + R1** for a second in the game's first 20 seconds, or copy the release's `eboot.bin` over the title's. |
| The game asks for the dump again | The `.nup` moved: put it back, or rebuild (the build writes its path into `yatmb.ini`, `[paths] romfs`). |

**Logs:** `/data/yatmb-ps5/logs/builder.log` (the builder) and `/data/yatmb-ps5/logs/yatmb.log` (the game). Settings
for diagnosis, in `yatmb.ini` in the title folder under `[debug]`: `fps_log = 1` logs the frame rate every 120 frames
at no cost; `profile = 1` logs the hottest code of every busy thread every 10 seconds (read on a PC with
`ps5/tools/prof_symbols.py`); `trace = perf` logs full frame timings, but its memory census costs the game several
milliseconds a frame. `shadow = 1` brings back the old shadow copies of the game's memory if the default shows a
graphics problem.

## How it works

```mermaid
flowchart LR
    A["Your .nup<br/>(1.0.2)"] --> B["st-recomp (Rust)<br/>ExeFS check + ARM64 → C lifter"]
    B --> C["clang cc1 in the title<br/>790 chunks, 8 threads,<br/>object cache"]
    C --> D["lld in the title<br/>grouped -r links + final link"]
    E["Runtime + Pit Stop's PS5 layer<br/>NVN 2 on Vulkan (RADV),<br/>Horizon OS, audio, pad"] --> D
    D --> F["ps5link<br/>signed eboot.bin"]
    A --> G["RomFS read in place<br/>from the .nup"] --> H["The game"]
    F --> H
    I["st-sm86-spirv<br/>shaders → SPIR-V on the console"] --> H
```

The builder (`ps5/builder/`) is one PS5 title holding LLVM 21.1.8 (clang and lld, cross-built with Pit Stop's
patches), the Rust `st-recomp`, the runtime as one relocatable object, and a kit with the compiler flags made on a
PC. Its screens are Dear ImGui on RADV. The full design is in [ps5/builder/README.md](ps5/builder/README.md); the
port's notes are in [ps5/README.md](ps5/README.md).

## Building from source

Everything for the PS5 is in [`ps5/`](ps5/). Paths come from [`ps5/paths.py`](ps5/paths.py) (defaults under
`build/`, overridable by environment variables or `ps5/paths.local`).

1. **Toolchain:** Pit Stop's setup (release **0.5.0**: `zig/` and `ps5-bundle/`) in `$PS5_KIT`; volk and the Vulkan
   headers, OpenH264's source and PS5_VulkanTemplate in `$PS5_DEPS`; Rust nightly with `rust-src`; cmake, ninja,
   clang and Python 3 on a Linux PC.
2. **LLVM for the builder:** `ps5/tools/build_llvm.sh` (once; about an hour).
3. **The game's lift for the PS5 base** into `$PS5_GAME` (`ST_FIRST_BASE=2800000000 st-recomp lift ...`), then
   `ps5/build_gen.sh` and `python ps5/build_openh264.py`.
4. **Rust parts:** `python ps5/build_recomp_ps5.py` and `python ps5/build_recomp_ps5.py --xlate`.
5. **The runtime:** `ps5/rebuild.sh` (also links a PC-made title, for testing).
6. **The builder:** `python ps5/builder/kit.py`, then `python ps5/builder/build_title.py`;
   `python ps5/builder/build_host.py --run EXEFS` runs the whole console pipeline on a PC first.
7. **The release:** `python ps5/builder/make_release.py --version X.Y.Z` makes `build/release/PPSA99260.zip`.

The PC build of YATMB is unchanged; see [docs/README-PC.md](docs/README-PC.md) and [docs/building.md](docs/building.md).

## Reporting bugs

Open an [issue](https://github.com/PashaKagan/YATMB-PS5/issues) with your firmware, jailbreak, where the title and
the `.nup` are installed, and the two logs (`/data/yatmb-ps5/logs/builder.log`, `/data/yatmb-ps5/logs/yatmb.log`).
Problems that also happen on the PC release belong upstream, at [STS78721/YATMB](https://github.com/STS78721/YATMB/issues).

## Licences, credits and disclaimer

Licensed under the **GNU GPL v3 or later**, as upstream YATMB (see [`LICENSE`](LICENSE)); third-party notices are in
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). PS5 titles link the PS5 payload SDK fork's platform layer
(GPL-3.0-or-later), so the release files are GPL-3.0-or-later as a whole. Every release carries `LEGAL.txt`, which
lists where the complete source of each part is.

**Credits**

- **Upstream:** [SteelTemple YATMB](https://github.com/STS78721/YATMB) by STS78721: the Rust recompiler
  (`st-recomp`), the SM86 → SPIR-V shader translator (`st-sm86-spirv`), the Horizon OS and NVN 2 runtime, and its
  lineage ([totk-pc-recomp](https://github.com/valentderah/totk-pc-recomp), Universal NS2 to PC, Eglantine's Ampere
  shader lowering, Ryujinx).
- **PS5 base:** [Pit Stop](https://github.com/exploitizm/mkw-pit-stop) (MIT), the PS5 port of
  [mkw-recomp](https://github.com/adriadam10/mkw-recomp) by Adrià: the PS5 platform layer, the toolchain and
  `ps5-bundle`, the on-console build design, clang's cc1 and lld in process (`compile.cpp`, `link.cpp`, `hooks.c`),
  `ps5link`, the LLVM patches and the builder screens' design.
- **PS5 toolchain and runtime:** [PS5_VulkanTemplate](https://github.com/mihawk-99/PS5_VulkanTemplate) (MIT, Sascha
  Willems and Mihawk), [PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa) (MIT, RADV for the PS5),
  [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) and [PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK)
  (GPL-3.0-or-later, Mihawk and [John Törnblom / ps5-payload-dev](https://github.com/ps5-payload-dev/sdk)), and
  [ShadowMountPlus](https://github.com/drakmor/shadowMountPlus).
- [totk-ps5-recomp](https://github.com/Cloudiny/totk-ps5-recomp) by Cloudiny: the RADV heap guard
  (`runtime/platform_ps5/port_heap_guard_ps5.c`).
- **Longshot Oberon:** the TLS linker layout (`ps5/ld/ps5-pie-tls.ld`).
- **Libraries:** [LLVM](https://llvm.org) (Apache-2.0 with LLVM exceptions), [Dear ImGui](https://github.com/ocornut/imgui)
  (MIT), [OpenH264](https://github.com/cisco/openh264) (BSD-2-Clause), [volk](https://github.com/zeux/volk) (MIT),
  [zstd](https://github.com/facebook/zstd) (BSD), [libopus](https://opus-codec.org) (BSD), [libvpx](https://chromium.googlesource.com/webm/libvpx) (BSD), Roboto (Apache-2.0), and the Rust crates listed in `Cargo.lock`.
- **Store listing format:** [RecompStore](https://github.com/elripalda/RecompStore) (the backdrop and setup slot
  conventions in [ps5/recompstore/](ps5/recompstore/)).

**Disclaimer:** *Yoshi and the Mysterious Book* and *Yoshi* are trademarks of Nintendo. "PlayStation" and "PS5" are
trademarks of Sony Interactive Entertainment Inc. This is an unofficial, non-commercial fan project, not affiliated
with or endorsed by Nintendo, Sony Interactive Entertainment or any game publisher. It contains no game code,
shaders or assets and does not help to obtain them. Please support the official release.
