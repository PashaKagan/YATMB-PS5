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

int _fstatfs(int fd, void *buf);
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

void ps5_rebuild_check(void) {
    char title[512] = "", from[700], to[700];
    if (access("/app0/builder", F_OK)) return;   // not built on the console
    // the title folder, wherever it is installed: what /app0 is mounted from (as yb_main.c finds it), else target.txt
    int fd = open("/app0", O_RDONLY | O_DIRECTORY);
    if (fd >= 0) {
        _Alignas(8) unsigned char st[4096] = {0};
        if (!_fstatfs(fd, st)) {
            char m[89] = {0}, e[200];
            memcpy(m, st + 296, 88);
            snprintf(e, sizeof e, "%s/eboot.bin", m);
            if (m[0] == '/' && strcmp(m, "/app0") && !access(e, R_OK)) snprintf(title, sizeof title, "%s", m);
        }
        close(fd);
    }
    if (!*title) {
        FILE *t = fopen("/app0/builder/target.txt", "r");
        if (!t) return;
        if (!fgets(title, sizeof title, t)) title[0] = 0;
        fclose(t);
        title[strcspn(title, "\r\n")] = 0;
    }
    snprintf(from, sizeof from, "%s/builder/builder.bin", title);
    if (!*title || access(from, R_OK)) return;
    // the pad: opened here, read for half a second (its first reads can be empty); sdl_ps5.c's own open later finds
    // it open and takes its handle
    sceUserServiceInitialize(NULL);
    scePadInit();
    int32_t user = -1;
    sceUserServiceGetInitialUser(&user);
    int h = scePadOpen(user, 0, 0, NULL);
    if (h < 0) h = scePadGetHandle(user, 0, 0);
    if (h < 0) return;
    int held = 0;
    for (int i = 0; i < 10 && !held; i++) {
        uint8_t st[128] = {0};
        uint32_t b = 0;
        if (scePadReadState(h, st) == 0) memcpy(&b, st, 4);
        held = (b & (PAD_L1 | PAD_R1)) == (PAD_L1 | PAD_R1);
        if (!held) usleep(50000);
    }
    if (!held) return;
    snprintf(to, sizeof to, "%s/builder/game.bin", title);
    char eboot[600];
    snprintf(eboot, sizeof eboot, "%s/eboot.bin", title);
    if (rename(eboot, to)) { rt_log("rebuild: cannot keep the game's eboot"); return; }
    if (rename(from, eboot)) { rename(to, eboot); rt_log("rebuild: cannot put the builder back"); return; }
    rt_log("rebuild: L1+R1 at start, the builder is back as eboot.bin");
    notify("Yoshi: the builder is back. Start the title again to rebuild the game (or to go back to it).");
    sleep(3);
    exit(0);
}
#endif
