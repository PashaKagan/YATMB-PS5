# ps5/builder: building Yoshi on the PS5

The PS5 builds the game from the player's `.nup` itself, without a PC: the "Build on this PS5" path. Same plan as
Pit Stop's on-console build (exploitizm/mkw-pit-stop, docs/ps5/on-console-build.md), with YATMB's own tools:

1. **ExeFS out of the `.nup`**, **RomFS index**, **lift** and **module glue**: st-recomp (Rust, `crates/`), linked
   in as `build/recomp-ps5/recomp_ps5.o` (`ps5/build_recomp_ps5.py`). The lift writes no C to disk: every chunk goes
   to the compile queue through `st_recomp_set_sink`.
2. **Compile**: clang's cc1 in this process (LLVM 21.1.8 cross-built for the PS5 with Pit Stop's patches), memory
   to memory.
3. **Link**: lld in this process with in-memory files, the same two steps as `ps5/kit.py`'s `link`.
4. **PS5 module and SELF**: Pit Stop's `ps5link` (byte-identical to `ps5-native-tool` for this title, PT_TLS
   included: checked on the PC on 2026-12-27).

From Pit Stop (MIT, see `LICENSE-pitstop`): `compile.cpp`, `compile.h`, `link.cpp`, `link.h`, `hooks.c`,
`ps5link/`. The rest is this repository's.
