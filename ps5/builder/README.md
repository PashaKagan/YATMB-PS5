# ps5/builder: building Yoshi on the PS5

The PS5 builds the game from the player's `.nup` itself, without a PC: the "Build on this PS5" path. Same plan as
Pit Stop's on-console build (exploitizm/mkw-pit-stop, docs/ps5/on-console-build.md), with YATMB's own tools:

1. **ExeFS out of the `.nup`**, **RomFS index**, **lift** and **module glue**: st-recomp (Rust, `crates/`), linked
   in as `build/recomp-ps5/recomp_ps5.o` (`ps5/build_recomp_ps5.py`). The lift writes no C to disk: every chunk goes
   to the compile queue through `st_recomp_set_sink`.
2. **Compile**: clang's cc1 in this process (LLVM 21.1.8 cross-built for the PS5 with Pit Stop's patches,
   `ps5/tools/build_llvm.sh`), from memory; each object is appended to one file on the disk (`objects.pack`) and
   freed, and the lifter waits while more than 256 MiB of C is queued.
3. **Link**: lld in this process with in-memory files: the game objects relocatably in groups of about 224 MiB, each
   read back from the pack, then the final link with the runtime, the groups and the glue.
4. **PS5 module and SELF**: Pit Stop's `ps5link` (byte-identical to `ps5-native-tool` for this title, PT_TLS
   included: checked on the PC on 2026-12-27).

The screens (`yb_ui.cpp`): a picker over `/data`, USB and extended storage with each `.nup` checked in the
background (`yb_check_dump`: main.npdm's program id, then the kit's ExeFS hashes), a confirm screen with the free
space, the build's steps, bar, time left and log, and the result. Without a display the title builds the `.nup` it
finds and reports through notifications.

From Pit Stop (MIT, see `LICENSE-pitstop`): `compile.cpp`, `compile.h`, `link.cpp`, `link.h`, `hooks.c`,
`ps5link/`. The rest is this repository's.
