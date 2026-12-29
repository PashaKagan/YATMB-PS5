// L1+R1 held while a console-built Yoshi starts: the on-console builder comes back. The build kept the builder's
// eboot as builder/builder.bin in the title folder (ps5/builder/yb_build.c); this swaps the two (the game's eboot is
// kept as builder/game.bin, so the builder can put it back without a rebuild) and leaves: the next start is the
// builder, to rebuild from a new dump or after an update of the port. Titles built on a PC have no builder/ folder and
// skip all of it.
#if defined(__PROSPERO__) && defined(YATMB_PS5)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>

int ps5_title_dir(char *out, size_t n);
extern void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int sceUserServiceInitialize(const void *params);
int sceUserServiceGetInitialUser(int32_t *user_id);
int scePadInit(void);
int scePadOpen(int32_t user_id, int32_t port_type, int32_t index, const void *params);
int scePadGetHandle(int32_t user_id, int32_t port_type, int32_t index);
int scePadReadState(int32_t handle, void *data);
typedef struct {
    char reserved[45];
    char message[3075];
} NotifyRequest;
int sceKernelSendNotificationRequest(int device, NotifyRequest *req, size_t size, int blocking);

#define PAD_L1 0x400u
#define PAD_R1 0x800u

static void notify(const char *msg) {
    NotifyRequest req;
    memset(&req, 0, sizeof req);
    snprintf(req.message, sizeof req.message, "%s", msg);
    sceKernelSendNotificationRequest(0, &req, sizeof req, 0);
}

static char g_title[512];
static void *watch(void *arg);

void ps5_rebuild_check(void) {
    char title[512] = "", from[700];
    if (access("/app0/builder", F_OK)) return;   // not built on the console
    // the title folder, wherever it is installed (ps5_title_dir.c), else target.txt
    ps5_title_dir(title, sizeof title);
    if (!*title) {
        FILE *t = fopen("/app0/builder/target.txt", "r");
        if (!t) return;
        if (!fgets(title, sizeof title, t)) title[0] = 0;
        fclose(t);
        title[strcspn(title, "\r\n")] = 0;
    }
    snprintf(from, sizeof from, "%s/builder/builder.bin", title);
    if (!*title || access(from, R_OK)) {
        rt_log("rebuild check: no builder to bring back (title folder '%s', builder/builder.bin missing)", title);
        return;
    }
    // the pad: opened here; sdl_ps5.c's own open later finds it open and takes its handle
    sceUserServiceInitialize(NULL);
    scePadInit();
    int32_t user = -1;
    sceUserServiceGetInitialUser(&user);
    int h = scePadOpen(user, 0, 0, NULL);
    if (h < 0) h = scePadGetHandle(user, 0, 0);
    if (h < 0) {
        rt_log("rebuild check: the pad could not be opened (user %d, 0x%x)", (int)user, (unsigned)h);
        return;
    }
    // Readings while the launch animation still has the screen come back "intercepted" (bit 31) with the buttons
    // cleared, and the pad reports connected from the first reading (console log 2026-12-29: 0x80000000 only, the
    // check over after 150 ms although L1 + R1 were held). So the check runs beside the game for its first 20 s:
    // L1 + R1 held together for 1 s in a reading that is not intercepted brings the builder back.
    static int handle;
    handle = h;
    snprintf(g_title, sizeof g_title, "%s", title);
    pthread_t t;
    if (pthread_create(&t, NULL, watch, &handle)) rt_log("rebuild check: no watch thread");
    else pthread_detach(t);
}

static void bring_back(void) {
    char from[700], to[700], eboot[600];
    const char *title = g_title;
    snprintf(from, sizeof from, "%s/builder/builder.bin", title);
    snprintf(to, sizeof to, "%s/builder/game.bin", title);
    snprintf(eboot, sizeof eboot, "%s/eboot.bin", title);
    if (rename(eboot, to)) { rt_log("rebuild: cannot keep the game's eboot"); return; }
    if (rename(from, eboot)) { rename(to, eboot); rt_log("rebuild: cannot put the builder back"); return; }
    rt_log("rebuild: L1+R1 at start, the builder is back as eboot.bin");
    notify("Yoshi: the builder is back. Start the title again to rebuild the game (or to go back to it).");
    sleep(3);
    _exit(0);
}

static void *watch(void *arg) {
    int h = *(int *)arg, held_ms = 0, ms = 0;
    uint32_t seen = 0;
    for (; ms < 20000; ms += 20) {
        uint8_t st[192] = {0};
        uint32_t b = 0;
        if (scePadReadState(h, st) == 0) {
            memcpy(&b, st, 4);
            seen |= b;
            int both = !(b & 0x80000000u) && (b & (PAD_L1 | PAD_R1)) == (PAD_L1 | PAD_R1);
            held_ms = both ? held_ms + 20 : 0;
            if (held_ms >= 1000) {
                rt_log("rebuild check: L1 + R1 held for 1 s, %d ms after start", ms);
                bring_back();
                return NULL;
            }
        }
        usleep(20000);
    }
    rt_log("rebuild check: no L1 + R1 in the first 20 s (all buttons seen 0x%x)", (unsigned)seen);
    return NULL;
}
#endif
