// The builder on the PC (ps5/builder/build_host.py): the same yb_build as the console's, with the host's clang and lld
// libraries, to run the whole pipeline before the console does. yb_host KIT EXEFS NUP WORK TITLE [JOBS]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compile.h"
#include "yb_build.h"

// yb_host --cc1 DRIVER_ARGS_FILE: the cc1 arguments clang's driver makes of a kit argument file (its {kit} and {work}
// left as they are) for one input, /yb/input.c, one per line. The kit stores them (cc1_game.args, cc1_rt.args), so the
// console runs cc1 only and never clang's driver (as Pit Stop's builder). The working directory the driver records
// (-fdebug-compilation-dir, -fcoverage-compilation-dir) becomes /.
static int cc1_mode(const char *file) {
    FILE *f = fopen(file, "r");
    if (!f) return perror(file), 2;
    const char *argv[512];
    int argc = 0;
    char line[4096];
    while (fgets(line, sizeof line, f) && argc < 500) {
        line[strcspn(line, "\r\n")] = 0;
        if (!*line || *line == '#') continue;
        argv[argc++] = strdup(line);
    }
    fclose(f);
    argv[argc++] = "-c", argv[argc++] = "/yb/input.c", argv[argc++] = "-o", argv[argc++] = "/dev/null";
    int n = 0;
    char *diag = NULL;
    char **cc1 = cc1_driver_args(argv, argc, &n, &diag);
    if (!cc1) return fprintf(stderr, "driver: %s\n", diag ? diag : "no cc1 job"), 1;
    for (int i = 0; i < n; i++) {
        if (!strncmp(cc1[i], "-fdebug-compilation-dir=", 24)) puts("-fdebug-compilation-dir=/");
        else if (!strncmp(cc1[i], "-fcoverage-compilation-dir=", 27)) puts("-fcoverage-compilation-dir=/");
        else puts(cc1[i]);
    }
    return 0;
}

static void progress(const char *stage, long done, long total, const char *line, void *ctx) {
    (void)stage, (void)done, (void)total, (void)ctx;
    if (!line) return;   // a progress count only
    printf("%s\n", line);
    fflush(stdout);
}

int main(int argc, char **argv) {
    if (argc == 3 && !strcmp(argv[1], "--cc1")) return cc1_mode(argv[2]);
    if (argc < 6) return fprintf(stderr, "usage: yb_host KIT EXEFS NUP WORK TITLE [JOBS]\n"), 2;
    YbParams p = {argv[1], argv[3], argv[4], argv[5], argc > 6 ? atoi(argv[6]) : 2, argv[2]};
    char err[4096];
    int rc = yb_build(&p, progress, NULL, err, sizeof err);
    if (rc) fprintf(stderr, "FAILED: %s\n", err);
    return rc;
}
