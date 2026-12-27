// Yoshi built on the PS5: the player's .nup in, an installed title out (yb_build.c). See README.md.
#pragma once
#include <stddef.h>

typedef struct {
    const char *kit;        // the builder kit (ps5/builder/kit.py's output), e.g. /app0/builder/kit
    const char *nup;        // the player's dump: base game and update in one .nup
    const char *work;       // a scratch folder (ExeFS, layout.h and the glue land here), e.g. /data/yatmb-ps5/build
    const char *title;      // the title folder to write, e.g. /data/homebrew/PPSA99260
    int jobs;               // compile threads (0: as many as the kit says)
    const char *exefs;      // an ExeFS folder to use instead of extracting one from the .nup (NULL: extract)
} YbParams;

// Progress: a stage name, done and total (both 0 when the stage counts nothing), and a line for the log.
typedef void (*YbProgress)(const char *stage, long done, long total, const char *line, void *ctx);

// 0 on success; otherwise the failing stage's message in err.
int yb_build(const YbParams *p, YbProgress progress, void *ctx, char *err, size_t errn);
