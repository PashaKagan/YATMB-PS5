// The builder's screen: a file picker for the player's .nup, a check of its version, a confirm screen, the build's
// progress (steps, bar, time left, log) and the result. Drawn with Dear ImGui on RADV's display surface, read from
// the DualSense. The screens follow Pit Stop's ps5_build_ui.cpp (runtime/ui/menu, MIT).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *kit;      // the builder's kit (/app0/builder/kit)
    const char *title;    // the title folder the game is built into (builder/target.txt)
    const char *work;     // the build's scratch folder (/data/yatmb-ps5/build)
    const char *found;    // a .nup found at start ("" when none): the picker opens on it
    int jobs;             // compile threads
} YbUiParams;

// Runs the screens until the player leaves. 0 when the game was built, 1 when the player left without a build,
// -1 when there is no screen (no display, Vulkan failed): the caller builds without one.
int yb_ui_run(const YbUiParams *p);

// From yb_main.c: a line to builder.log, and a console notification.
void yb_log(const char *fmt, ...);
void yb_notify(const char *fmt, ...);

#ifdef __cplusplus
}
#endif
