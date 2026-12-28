# RecompStore submission (recompstore.com/submit)

Sign in with GitHub first (the PashaKagan account: the form requires the account the project belongs to).

| Field | Value |
|---|---|
| What is it? | Game port |
| Name | Yoshi and the Mysterious Book |
| Made by | Pasha Kagan (PS5 port), STS78721 (SteelTemple YATMB) |
| Email | (the developer account's email) |
| GitHub repository | https://github.com/PashaKagan/YATMB-PS5 |
| Release file | `PPSA99260.zip` |
| Version | 0.7.1 |
| Title ID | PPSA99260 |
| One-line summary | Native PS5 port of the YATMB recomp, built on your PS5 from your own dump. No PC needed. |
| Original console | Nintendo Switch 2 |
| Web link | https://github.com/PashaKagan/YATMB-PS5 |
| Web link | https://github.com/STS78721/YATMB |
| Web link | https://github.com/exploitizm/mkw-pit-stop |

**Description**

A native PS5 port of SteelTemple YATMB, the static recompilation of Yoshi and the Mysterious Book. Not an emulator: the game's code is recompiled for the PS5's CPU, and its graphics run on Vulkan.

The title builds the game on your console from your own dump. Start it, pick your .nup (every file is checked and marked ready, wrong version or another game), confirm, and it lifts, compiles, links and installs the game in about 30 minutes, with a progress screen. Later rebuilds reuse what was compiled before and take about a minute. Hold L1 + R1 while the game starts to bring the builder back.

The .nup is played in place: keep it on the console after the build. Saves are kept in /data/yatmb-ps5/profile.

**What players need**

Your own dump of Yoshi and the Mysterious Book as one .nup with update 1.0.2 merged (about 19.5 GB), and about 1.5 GB free for the build (plus about 0.8 GB for the object cache). ShadowMountPlus to show the title on the home screen.

**Credits**

SteelTemple YATMB by STS78721 (recompiler, shader translator, runtime). Pit Stop by exploitizm, the PS5 port of mkw-recomp by Adrià (PS5 platform layer, toolchain, on-console build design). Mihawk's PS5_VulkanTemplate, PS5_Mesa, PS5_Vulkan and PS5_PayloadSDK; John Törnblom's ps5-payload-dev SDK; ShadowMountPlus; Cloudiny's totk-ps5-recomp; LLVM, Dear ImGui, OpenH264.

**Pictures** (raw.githubusercontent.com/PashaKagan/YATMB-PS5/main/...)

- Cover 600x900: `ps5/recompstore/art/cover.png`
- Backdrop 3840x2160: `ps5/pic0.png`
- Icon 512x512: `ps5/icon0.png`
- Logo (transparent): `ps5/recompstore/art/logo.png`
- Screenshots: none yet (up to 4 from the PS5 can be added later)

**Anything else?**

Tested end to end on one console (firmware 14.42): install, on-console build (1768 s), play, saves. The listing's setup slot in ps5/recompstore/listing.json (a .nup file slot, moved into the title folder) matches how the builder looks for the dump.
