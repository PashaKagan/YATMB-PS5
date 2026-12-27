# YATMB -> PS5 port (working notes)

Base: exploitizm/mkw-pit-stop (PPSA99193). Both runtimes descend from valentderah/totk-pc-recomp, so Pit Stop's
PS5 platform layer (runtime/platform/ps5_*.c), window/input/audio backends and build kit map onto YATMB's runtime.

Toolchain: Pit Stop 0.5.0 player builder kit (setup/ps5-bundle + zig 0.17.1): SDK headers, libc.prx, libps5platform.a,
libvulkan_radeon.ps5.a (patched RADV), libc++/abi/unwind, app_crt.o, ps5-pie.ld, ps5-native-tool (link + fake-sign).
Extra headers: Vulkan-Headers, VMA, zstd, opus, libvpx 1.14.1, dav1d (build libdav1d for PS5 still to do).

## Survey 2026-12-27
zig cc -target x86_64-freebsd -mcpu=znver2 -D__PROSPERO__ against the kit:
101 of 107 runtime/*.c compile unchanged. Left: input.c, dualsense.c, audout.c, audio_mixer.c (SDL3),
platform/linux.c (needs PS5 platform), romfs.c (generated romfs_config.h, expected).

## Plan
1. Platform: runtime/platform/ps5.c implementing YATMB platform.h with Pit Stop ps5_memory/ps5_threads/ps5_sys/
   ps5_mutex/ps5_fiber/ps5_guest_memory; recomp/layout.py profile ps5-high144 (from Pit Stop) for the lift.
2. Backends: gfx window on RADV VideoOut WSI, ScePad input + DualSense, SceAudioOut; drop DLSS/XeSS/Streamline/
   FSR4/Reflex/stereo paths behind !__PROSPERO__ (FSR 3.1 + FG via ffx stays).
3. C++ (menu/imgui) + libdav1d cross-build; first link of eboot with the kit; sce_sys/param.json (new title id).
4. Lift Yoshi 1.0.2 ExeFS with the PS5 layout, translate shaders (spirv.nup), pack romfs.nup (Pit Stop nup_writer).
5. Console bring-up: kernel probe -> title screen -> input -> movie -> gameplay; then memory (12 GiB) and perf.
