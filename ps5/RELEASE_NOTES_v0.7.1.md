# Yoshi and the Mysterious Book - PS5 0.7.1

The first release of the PS5 port of [SteelTemple YATMB](https://github.com/STS78721/YATMB): the game is built on your
jailbroken PS5 from your own dump, with no PC.

> **No game files are included.** You need your own dump of *Yoshi and the Mysterious Book* with **update 1.0.2**, as
> one `.nup` file.

## Download

**`PPSA99260.zip`**: the title folder. Extract it and upload `PPSA99260` to `/data/homebrew/` on the PS5 (FTP), put
your `.nup` on the console, start the title and pick the dump. Full steps: [README](../README.md#install).

## Requirements

- A jailbroken PS5 with a payload loader (etaHEN or elfldr), kstuff and ShadowMountPlus 1.7 Beta 5 or newer.
  Developed and tested on firmware 14.42.
- Your dump as one `.nup` with update 1.0.2 merged (about 19.5 GB). It stays on the console: the game reads it in place.
- About 1.5 GB free for the build, plus about 0.8 GB for the object cache.
- An FTP server on the PS5 or an exFAT USB drive, and a DualSense.

## What's in it

- **Build on the PS5:** the title lifts the game's ARM64 code to C, compiles it with clang and links it with lld inside
  the title (about 30 minutes; 1768 s on the developer's console), signs it and replaces itself with the game.
- **A real screen for it:** a file browser over the console's storage and USB drives; every `.nup` is checked (program
  ID and ExeFS SHA-256) and marked ready, wrong version, another game or unreadable; then the steps, a progress bar,
  the time left and the log; Circle stops a build.
- **Fast rebuilds:** compiled chunks are kept in an object cache, so a rebuild after an update of the port compiles
  only what changed (about a minute when little did). An interrupted build continues where it stopped. The same
  input makes the same eboot.
- **Rebuild any time:** hold L1 + R1 while the game starts to bring the builder back; Triangle in it returns to the
  game.
- **Installs anywhere:** the builder finds its own folder by its title ID, on the console, the M.2 SSD, extended
  storage or USB; a `.nup` inside the title folder is played through `/app0`, so it moves with the title.
- **Shaders on the console:** `st-sm86-spirv`, the PC release's translator, runs inside the title.
- **Home screen art:** icon and backdrop (`pic0.dds`, `pic1.dds`).
- **Store-ready:** a RecompStore listing draft in `ps5/recompstore/`; `LEGAL.txt` with every part's source.

## Known issues

- Tested on one console so far.
- Menus run at about 30 fps, gameplay close to 60.
- Not yet confirmed on the console: the L1 + R1 rebuild (fixed in this release after a first test), the home screen
  backdrop, installs outside `/data/homebrew`.
- The confirm screen may show free space as unknown.
- New shaders stutter briefly the first time they are seen.

## Credits

SteelTemple YATMB by STS78721 (recompiler, shader translator, runtime); Pit Stop by exploitizm, the PS5 port of
mkw-recomp by Adrià (PS5 platform layer, toolchain, on-console build design); Mihawk's PS5_VulkanTemplate, PS5_Mesa,
PS5_Vulkan and PS5_PayloadSDK; John Törnblom's ps5-payload-dev SDK; ShadowMountPlus; Cloudiny's totk-ps5-recomp (heap
guard); Longshot Oberon (TLS layout); LLVM, Dear ImGui, OpenH264, libopus, libvpx, zstd, Roboto. Full list in the
README.

Licensed under the GPL v3 or later. *Yoshi and the Mysterious Book* is a trademark of Nintendo; PlayStation and PS5 are
trademarks of Sony Interactive Entertainment. Unofficial fan project, not affiliated with or endorsed by either.
