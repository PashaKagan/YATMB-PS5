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
    volatile int *cancel;   // set to stop: the build ends at the next chunk or step with "cancelled" (NULL: none)
} YbParams;

// The steps, in order, as the progress callback names them (stage), and what each is called on screen.
#define YB_STEP_EXEFS "Reading the dump"
#define YB_STEP_COMPILE "Lifting and compiling the game code"
#define YB_STEP_GLUE "Generating the module glue"
#define YB_STEP_LINK "Linking"
#define YB_STEP_INSTALL "Signing and installing"

// Checks a .nup before a build: its ExeFS is extracted into work/exefs (kept for the build when it is the file built),
// main.npdm's program id is compared with Yoshi's and every module's SHA-256 with the kit's expected.json.
// version gets the version the kit builds ("1.0.2"); why says what is wrong.
#define YB_DUMP_OK 1          // Yoshi 1.0.2: ready to build
#define YB_DUMP_OLD 0         // Yoshi, another version (the update is missing or another one)
#define YB_DUMP_OTHER (-1)    // another game
#define YB_DUMP_BAD (-2)      // the ExeFS could not be read
int yb_check_dump(const char *kit, const char *nup, const char *work, char *version, size_t vn, char *why, size_t wn);

// Progress: a stage name, done and total (both 0 when the stage counts nothing), and a line for the log.
typedef void (*YbProgress)(const char *stage, long done, long total, const char *line, void *ctx);

// 0 on success; otherwise the failing stage's message in err.
int yb_build(const YbParams *p, YbProgress progress, void *ctx, char *err, size_t errn);
