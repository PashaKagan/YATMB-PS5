// The builder on the PC (ps5/builder/build_host.py): the same yb_build as the console's, with the host's clang and lld
// libraries, to run the whole pipeline before the console does. yb_host KIT EXEFS NUP WORK TITLE [JOBS]
#include <stdio.h>
#include <stdlib.h>
#include "yb_build.h"

static void progress(const char *stage, long done, long total, const char *line, void *ctx) {
    (void)stage, (void)done, (void)total, (void)ctx;
    if (!line) return;   // a progress count only
    printf("%s\n", line);
    fflush(stdout);
}

int main(int argc, char **argv) {
    if (argc < 6) return fprintf(stderr, "usage: yb_host KIT EXEFS NUP WORK TITLE [JOBS]\n"), 2;
    YbParams p = {argv[1], argv[3], argv[4], argv[5], argc > 6 ? atoi(argv[6]) : 2, argv[2]};
    char err[4096];
    int rc = yb_build(&p, progress, NULL, err, sizeof err);
    if (rc) fprintf(stderr, "FAILED: %s\n", err);
    return rc;
}
