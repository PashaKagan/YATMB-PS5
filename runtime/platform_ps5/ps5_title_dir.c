// The folder a PS5 title runs from, wherever it is installed: a store can put it on the console, the M.2 SSD,
// extended storage or a USB drive, and under another title ID when its own is taken. /app0 is that folder mounted
// into the title's sandbox, but a title's statfs of /app0 names no source (on the console it fails: 2026-12-28), so:
// the title ID /app0/sce_sys/param.json gives, looked for under each drive's homebrew folder (RecompStore's and
// ShadowMountPlus's roots), the one whose eboot.bin is /app0's (same size and modification time; the same inode
// too when several match). Shared by the on-console builder (ps5/builder/yb_main.c) and the game
// (ps5_rebuild.c). Plain libc only.
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int title_id_of(const char *param_json, char *id, size_t n) {
    FILE *f = fopen(param_json, "r");
    if (!f) return 0;
    char buf[8192];
    size_t len = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[len] = 0;
    const char *k = strstr(buf, "\"titleId\"");
    if (!k) return 0;
    k = strchr(k + 9, '"');
    if (!k) return 0;
    const char *e = strchr(++k, '"');
    if (!e || e - k < 4 || (size_t)(e - k) >= n) return 0;
    memcpy(id, k, (size_t)(e - k));
    id[e - k] = 0;
    return 1;
}

// 1 with the folder in out; 0 when none matched (out untouched)
int ps5_title_dir(char *out, size_t n) {
    char id[32];
    struct stat me;
    if (!title_id_of("/app0/sce_sys/param.json", id, sizeof id) || stat("/app0/eboot.bin", &me)) return 0;
    char roots[12][24] = {"/data/homebrew", "/mnt/ext1/homebrew", "/mnt/ext0/homebrew"};
    int nr = 3;
    for (int i = 0; i < 8; i++) snprintf(roots[nr++], sizeof roots[0], "/mnt/usb%d/homebrew", i);
    char best[256] = "";
    int matches = 0, best_ino = 0;
    for (int i = 0; i < nr; i++) {
        char dir[256], eboot[300];
        snprintf(dir, sizeof dir, "%s/%s", roots[i], id);
        snprintf(eboot, sizeof eboot, "%s/eboot.bin", dir);
        struct stat st;
        if (stat(eboot, &st) || st.st_size != me.st_size || st.st_mtime != me.st_mtime) continue;
        int same_ino = st.st_ino == me.st_ino;
        if (!matches || (same_ino && !best_ino)) snprintf(best, sizeof best, "%s", dir), best_ino = same_ino;
        matches++;
    }
    if (!matches) return 0;
    snprintf(out, n, "%s", best);
    return 1;
}
