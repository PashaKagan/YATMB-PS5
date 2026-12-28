# Yoshi and the Mysterious Book on a jailbroken PS5

YATMB's runtime and the lifted game, built as a PS5 title (PPSA99260) on the platform layer and toolchain of
[Pit Stop](https://github.com/exploitizm/mkw-pit-stop) (Mario Kart World on the PS5). You need your own dump of the
game: a `.nup` with the base game and the 1.0.2 update.

## Two ways to get the game

**On the console, no PC** ("Build on this PS5"). Install the builder title, put the `.nup` anywhere on the console
or a USB drive and start the title. A screen shows your storage; each `.nup` you highlight is checked (its program
id and the 1.0.2 ExeFS hashes) and marked ready, wrong version, another game or unreadable. Pick a ready one, confirm,
and the title extracts the ExeFS, lifts the game's code to C, compiles and links it with clang and lld inside the
title, signs the result and replaces itself with the game, with the steps, a progress bar, the time left and the log
on screen (Circle stops it). Start the title again when it says it is done. The `.nup` is played in place: leave it
where it is. The log is `/data/yatmb-ps5/logs/builder.log`. Shaders are translated on the console the first time
each one is seen (a short stutter, then cached).

To rebuild later (a new dump, a newer port), hold **L1 + R1** while the game starts: the builder comes back, and
Triangle in it returns to the game without a rebuild.

**From a PC.** `ps5/rebuild.sh` (after the setup below) makes the title folder in `$PS5_WORK/PPSA99260` from a
lift and a runtime build; upload it to `/data/homebrew/PPSA99260`. A shader cache made by the PC build of YATMB can be
copied along (`shader-cache/`, with `xlate_id` in `yatmb.ini`), so the first run does not translate.

## Building it

Paths come from `ps5/paths.py` (defaults under `build/`, overridable by environment variables or `ps5/paths.local`).

1. Pit Stop's setup (release 0.5.0, `zig/` and `ps5-bundle/`) in `$PS5_KIT`; volk and the Vulkan headers in
   `$PS5_DEPS/inc`, OpenH264's source in `$PS5_DEPS/openh264`, PS5_VulkanTemplate in `$PS5_DEPS`.
2. The game's lift for the PS5 base: `ST_FIRST_BASE=2800000000 st-recomp lift ...` into `$PS5_GAME/gen`, the glue
   into `$PS5_GAME/ps5gen`; `ps5/build_gen.sh` compiles it, `python ps5/build_openh264.py` the movie decoder.
3. Rust nightly with `rust-src`: `python ps5/build_recomp_ps5.py` and `python ps5/build_recomp_ps5.py --xlate`.
4. `ps5/rebuild.sh`: the PC-made title.
5. The on-console builder: `ps5/tools/build_llvm.sh` once, then `python ps5/builder/kit.py` and
   `python ps5/builder/build_title.py`; the title folder is `build/PPSA99260-builder`.
   `python ps5/builder/build_host.py --run EXEFS` runs the whole console pipeline on the PC first.

## What is where

| Path | What |
| --- | --- |
| `runtime/platform_ps5/` | The PS5 platform layer (from Pit Stop) and this port's additions: `xlate_inproc.c` (the in-title shader translator), `ps5_rebuild.c` (L1 + R1 at start: the builder back) |
| `ps5/kit.py`, `ps5/link_game.py`, `ps5/build_runtime.py` | The PC build: runtime objects, link, sign (Pit Stop's 0.5.0 builder kit) |
| `ps5/xlate-rs/` | st-sm86-spirv (crates/, Rust) as a call: the in-title shader translator. (Ryujinx's, through .NET NativeAOT, was tried first and dropped; it is in the git history.) |
| `ps5/paths.py`, `ps5/tools/` | Where everything is; the zig wrappers cargo uses; `build_llvm.sh` |
| `ps5/patches/` | Pit Stop's three LLVM patches (in-memory lld files, clang's thread stack, an ABI fix) |
| `ps5/recomp-rs/`, `ps5/build_recomp_ps5.py` | st-recomp (lift, NUP, RomFS index, glue) for the console, Rust's FreeBSD target with the FreeBSD 11 libc ABI |
| `ps5/builder/` | The on-console builder: `yb_build.c` (the steps, the dump check), `yb_ui.cpp` (the screens: Dear ImGui on RADV), `yb_main.c` (the title), `kit.py` (what every player's build shares), `build_title.py`, Pit Stop's in-process cc1/lld (`compile.cpp`, `link.cpp`) and `ps5link` |
| `ps5/ld/ps5-pie-tls.ld` | The title layout with a TLS segment (from Longshot Oberon's) |

## Credits

- [YATMB](https://github.com/STS78721/YATMB) (the PC recomp this is a port of) and its lineage (totk-pc-recomp,
  MacNativeGames, Eglantine's Ampere lowering).
- [Pit Stop](https://github.com/exploitizm/mkw-pit-stop) (MIT): the PS5 platform layer, the builder kit, the
  on-console build design, cc1/lld in process, `ps5link`.
- [totk-ps5-recomp](https://github.com/Cloudiny/totk-ps5-recomp) (MIT): the RADV heap guard
  (`port_heap_guard_ps5.c`).
- Longshot Oberon (GPL-3.0): the TLS linker layout.
- [OpenH264](https://github.com/cisco/openh264) (BSD): the game's movies.
- LLVM (Apache-2.0 with LLVM exceptions), Dear ImGui (MIT), Roboto (Apache-2.0).
