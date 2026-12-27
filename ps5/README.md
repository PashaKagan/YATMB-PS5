# Yoshi and the Mysterious Book on a jailbroken PS5

YATMB's runtime and the lifted game, built as a PS5 title (PPSA99260) on the platform layer and toolchain of
[Pit Stop](https://github.com/exploitizm/mkw-pit-stop) (Mario Kart World on the PS5). You need your own dump of the
game: a `.nup` with the base game and the 1.0.2 update.

## Two ways to get the game

**On the console, no PC** ("Build on this PS5"). Install the builder title, put the `.nup` in `/data/yatmb-ps5`
(or `/data/homebrew`, or a USB drive's root) and start the title. It extracts the ExeFS, lifts the game's code to C,
compiles and links it with clang and lld inside the title, signs the result and replaces itself with the game. The
console's notifications show the progress; the log is `/data/yatmb-ps5/logs/builder.log`. Start the title again
when it says it is done. Shaders are translated on the console the first time each one is seen (a short stutter,
then cached).

**From a PC.** `ps5/rebuild.sh` (after the one-time setup below) makes the title folder in `build/PPSA99260` from a
lift and a runtime build; upload it to `/data/homebrew/PPSA99260`. A shader cache made by the PC build of YATMB can be
copied along (`shader-cache/`, with `xlate_id` in `yatmb.ini`), so the first run does not translate.

## What is where

| Path | What |
| --- | --- |
| `runtime/platform_ps5/` | The PS5 platform layer (from Pit Stop) and this port's additions: `xlate_inproc.c` (the in-title shader translator), `aot_glibc_shim.c` (the glibc ABI the NativeAOT translator expects, on the console's FreeBSD libc) |
| `ps5/kit.py`, `ps5/link_game.py`, `ps5/build_runtime.py` | The PC build: runtime objects, link, sign (Pit Stop's 0.5.0 builder kit) |
| `ps5/build_xlate_ps5.py`, `ps5/xlate_lib/` | Ryujinx's shader compiler (tools/xlate, C#) through NativeAOT, as one object in the title |
| `ps5/xlate-rs/` | st-sm86-spirv (crates/, Rust) as a call: the other in-title translator |
| `ps5/recomp-rs/`, `ps5/build_recomp_ps5.py` | st-recomp (lift, NUP, RomFS index, glue) for the console, Rust's FreeBSD target with the FreeBSD 11 libc ABI |
| `ps5/builder/` | The on-console builder: `yb_build.c` (the steps), `yb_main.c` (the title), `kit.py` (what every player's build shares), `build_title.py`, Pit Stop's in-process cc1/lld (`compile.cpp`, `link.cpp`) and `ps5link` |
| `ps5/ld/ps5-pie-tls.ld` | The title layout with a TLS segment (from Longshot Oberon's) and NativeAOT's sections |

## Credits

- [YATMB](https://github.com/STS78721/YATMB) (the PC recomp this is a port of) and its lineage (totk-pc-recomp,
  MacNativeGames, Eglantine's Ampere lowering).
- [Pit Stop](https://github.com/exploitizm/mkw-pit-stop) (MIT): the PS5 platform layer, the builder kit, the
  on-console build design, cc1/lld in process, `ps5link`.
- [totk-ps5-recomp](https://github.com/Cloudiny/totk-ps5-recomp) (MIT): the RADV heap guard
  (`port_heap_guard_ps5.c`).
- Longshot Oberon (GPL-3.0): the TLS linker layout.
- [OpenH264](https://github.com/cisco/openh264) (BSD): the game's movies.
- .NET NativeAOT (MIT), Ryujinx's shader compiler (MIT), LLVM (Apache-2.0 with LLVM exceptions).
