// The "Build on this PS5" title for Yoshi: installed as PPSA99260 before the game exists. On launch it shows the
// builder's screens (yb_ui.cpp: pick the .nup, its version checked, confirm, progress, result), builds the game into
// its own title folder (yb_build.c) and replaces its eboot.bin with the game's (the builder is kept as
// builder/builder.bin); the next launch is the game. Without a screen (Vulkan failed) it builds the .nup it finds,
// reporting through the console's notifications. Everything is logged to /data/yatmb-ps5/logs/builder.log.
#include <dirent.h>
#include <stdalign.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "yb_build.h"
#include "yb_ui.h"

typedef struct {
    char reserved[45];
    char message[3075];
} NotifyRequest;
int sceKernelSendNotificationRequest(int device, NotifyRequest *req, size_t size, int blocking);
int sceSystemServiceHideSplashScreen(void);

static FILE *logf_;

void yb_log(const char *fmt, ...) {
    if (!logf_) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(logf_, fmt, ap);
    va_end(ap);
    fputc('\n', logf_);
    fflush(logf_);
}

void yb_notify(const char *fmt, ...) {
    NotifyRequest req;
    memset(&req, 0, sizeof req);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(req.message, sizeof req.message, fmt, ap);
    va_end(ap);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
    yb_log("[notify] %s", req.message);
}

static void notify(const char *fmt, ...) {
    NotifyRequest req;
    memset(&req, 0, sizeof req);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(req.message, sizeof req.message, fmt, ap);
    va_end(ap);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
    if (logf_) fprintf(logf_, "[notify] %s\n", req.message), fflush(logf_);
}

static time_t last_note;
static void progress(const char *stage, long done, long total, const char *line, void *ctx) {
    (void)ctx;
    if (line) yb_log("%s", line);
    time_t now = time(NULL);
    if (now - last_note < 60) return;
    last_note = now;
    if (total > 0) notify("Yoshi: %s, %ld of %ld", stage, done, total);
    else notify("Yoshi: %s", stage);
}

static int has_yoshi_name(const char *n) {
    size_t l = strlen(n);
    return l > 4 && !strcasecmp(n + l - 4, ".nup");
}

// The first .nup in dir (any name when any is set, else one named for Yoshi's title id or name)
static int nup_in(const char *dir, int any, char *out, size_t n) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int found = 0;
    while (!found && (e = readdir(d))) {
        if (!has_yoshi_name(e->d_name)) continue;
        if (!any && !strcasestr(e->d_name, "0400245021D2C000") && !strcasestr(e->d_name, "yoshi")) continue;
        snprintf(out, n, "%s/%s", dir, e->d_name);
        found = 1;
    }
    closedir(d);
    return found;
}

// The player's dump: first the title's own folder (where a store's setup puts it), then the usual places
static int find_nup(const char *title, char *out, size_t n) {
    if (nup_in(title, 1, out, n)) return 1;
    const char *dirs[] = {"/data/yatmb-ps5", "/data/homebrew", "/data/eglantineps5/roms", "/data", "/mnt/usb0",
                          "/mnt/usb1", "/mnt/ext0", "/mnt/ext1"};
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++)
        if (nup_in(dirs[i], 0, out, n)) return 1;
    return 0;
}

int _fstatfs(int fd, void *buf);

// The title folder this eboot runs from, wherever it is installed (/data/homebrew, extended storage, another title
// id): /app0 is that folder mounted into the title's sandbox, and its statfs names the folder it is mounted from
// (f_mntfromname at 296, MNAMELEN 88, FreeBSD 11's struct statfs). Then builder/target.txt, then the usual place.
static void find_title(char *title, size_t n) {
    int fd = open("/app0", O_RDONLY | O_DIRECTORY);
    if (fd >= 0) {
        alignas(8) unsigned char st[4096] = {0};
        int r = _fstatfs(fd, st);
        close(fd);
        char from[89] = {0}, eboot[200];
        memcpy(from, st + 296, 88);
        snprintf(eboot, sizeof eboot, "%s/eboot.bin", from);
        yb_log("title: /app0 is mounted from '%s' (%d)", from, r);
        if (!r && from[0] == '/' && strcmp(from, "/app0") && !access(eboot, R_OK)) {
            snprintf(title, n, "%s", from);
            return;
        }
    }
    FILE *t = fopen("/app0/builder/target.txt", "r");
    if (t) {
        if (fgets(title, (int)n, t)) title[strcspn(title, "\r\n")] = 0;
        fclose(t);
    }
}

// Without a screen: the .nup found, checked, built; notifications say how it goes
static int headless(const char *title, const char *nup) {
    if (!*nup) {
        notify("Yoshi: no game dump found. Put the .nup (base game + update 1.0.2) in /data/yatmb-ps5 and start "
               "this title again.");
        sleep(10);
        return 1;
    }
    char version[32], why[1024];
    if (yb_check_dump("/app0/builder/kit", nup, "/data/yatmb-ps5/build", version, sizeof version, why, sizeof why) !=
        YB_DUMP_OK) {
        notify("Yoshi: %s can't be used: %s", strrchr(nup, '/') + 1, why);
        sleep(15);
        return 1;
    }
    notify("Yoshi: building the game on this PS5 from %s. This takes about half an hour; keep the title open.",
           strrchr(nup, '/') + 1);
    YbParams p = {"/app0/builder/kit", nup, "/data/yatmb-ps5/build", title, 8, NULL, NULL};
    char err[2048];
    if (yb_build(&p, progress, NULL, err, sizeof err)) {
        notify("Yoshi: the build failed: %s (details in /data/yatmb-ps5/logs/builder.log)", err);
        sleep(15);
        return 1;
    }
    notify("Yoshi is built. Close this title and start it again to play.");
    sleep(15);
    return 0;
}

int main(void) {
    sceSystemServiceHideSplashScreen();
    mkdir("/data/yatmb-ps5", 0777);
    mkdir("/data/yatmb-ps5/logs", 0777);
    logf_ = fopen("/data/yatmb-ps5/logs/builder.log", "a");
    // everything printed to stdout and stderr (st-recomp's messages, clang's and lld's) into the log as well: a
    // title's own output goes nowhere a player sees
    if (logf_) {
        setvbuf(logf_, NULL, _IOLBF, 0);
        dup2(fileno(logf_), 1);
        dup2(fileno(logf_), 2);
    }
    yb_log("---- builder start");
    char title[512] = "/data/homebrew/PPSA99260", nup[1024] = "";
    find_title(title, sizeof title);
    find_nup(title, nup, sizeof nup);
    yb_log("title folder %s, dump found: %s", title, *nup ? nup : "none");
    YbUiParams up = {"/app0/builder/kit", title, "/data/yatmb-ps5/build", nup, 8};
    int rc = yb_ui_run(&up);
    if (rc >= 0) return rc;
    yb_log("no screen: building without one");
    return headless(title, nup);
}
