// The "Build on this PS5" title for Yoshi: installed as PPSA99260 before the game exists. On launch it shows the
// builder's screens (yb_ui.cpp: pick the .nup, its version checked, confirm, progress, result), builds the game into
// its own title folder (yb_build.c) and replaces its eboot.bin with the game's (the builder is kept as
// builder/builder.bin); the next launch is the game. Without a screen (Vulkan failed) it builds the .nup it finds,
// reporting through the console's notifications. Everything is logged to /data/yatmb-ps5/logs/builder.log.
#include <dirent.h>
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

// The player's dump: a .nup whose name carries Yoshi's title id or name, in the places dumps usually go.
static int find_nup(char *out, size_t n) {
    const char *dirs[] = {"/data/yatmb-ps5", "/data/homebrew", "/data/eglantineps5/roms", "/data", "/mnt/usb0",
                          "/mnt/usb1", "/mnt/ext0", "/mnt/ext1"};
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
        DIR *d = opendir(dirs[i]);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d))) {
            size_t l = strlen(e->d_name);
            if (l < 5 || strcasecmp(e->d_name + l - 4, ".nup")) continue;
            if (!strcasestr(e->d_name, "0400245021D2C000") && !strcasestr(e->d_name, "yoshi")) continue;
            snprintf(out, n, "%s/%s", dirs[i], e->d_name);
            closedir(d);
            return 1;
        }
        closedir(d);
    }
    return 0;
}

static void read_target(char *title, size_t n) {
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
    yb_log("---- builder start");
    char title[512] = "/data/homebrew/PPSA99260", nup[1024] = "";
    read_target(title, sizeof title);
    find_nup(nup, sizeof nup);
    YbUiParams up = {"/app0/builder/kit", title, "/data/yatmb-ps5/build", nup, 8};
    int rc = yb_ui_run(&up);
    if (rc >= 0) return rc;
    yb_log("no screen: building without one");
    return headless(title, nup);
}
