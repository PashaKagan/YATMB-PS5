// The shader translator inside the title: the same request and reply lines as `ns2_xlate --serve`, as a call. On the PC
// gfx_shader.c talks to translator child processes; a PS5 title starts no processes, so every request is a call on the
// caller's thread, to st-sm86-spirv (crates/), the Linux release's translator, linked in from build/xlate-rs-ps5
// (ps5/xlate-rs). It translated all 1032 of Yoshi's shader variants with no failure on the PC. (A port of the PC's
// Ryujinx translator through .NET NativeAOT was tried first and dropped: see the git history of ps5/build_xlate_ps5.py.)
#if defined(__PROSPERO__) && defined(YATMB_PS5)
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "../host.h"
#include "../cfg.h"

int st_xlate_line(const char *line, char *reply, int cap) __attribute__((weak));

// What gfx_shader.c hashes into the cache keys when no xlate_id is configured.
const char *ps5_xlate_identity(void) { return "st-sm86-spirv 0.3.0 ps5"; }

int ps5_xlate_available(void) { return st_xlate_line != NULL; }

int ps5_xlate_call(const char *line, char *reply, int cap) {
    if (!st_xlate_line) { snprintf(reply, (size_t)cap, "fail ? no translator in this build"); return 1; }
    return st_xlate_line(line, reply, cap);
}

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void *selftest(void *arg) {
    (void)arg;
    sleep(20);   // after the game's own start, not racing it
    mkdir("/data/yatmb-ps5/xlate-test", 0777);
    const char *req = "{\"job\":{\"key\":\"f2i_byte\",\"stage\":\"ps\",\"code\":\"/app0/xlate-test/f2i_byte.bin\",\"debug\":false},"
                      "\"out\":\"/data/yatmb-ps5/xlate-test\"}";
    char reply[512];
    if (!st_xlate_line) { rt_log("xlate selftest: no translator linked in"); return NULL; }
    double t0 = now_ms();
    int rc = st_xlate_line(req, reply, sizeof reply);
    rt_log("xlate selftest: rc %d, '%s', %.1f ms", rc, reply, now_ms() - t0);
    FILE *f = fopen("/data/yatmb-ps5/xlate-test/f2i_byte.spv", "rb");
    if (!f) { rt_log("xlate selftest: no output"); return NULL; }
    uint8_t buf[65536]; size_t n = fread(buf, 1, sizeof buf, f); fclose(f);
    uint8_t h[32]; rt_sha256(buf, n, h);
    rt_log("xlate selftest: f2i_byte.spv %zu bytes, sha256 %02x%02x%02x%02x... (PC: 740baded)", n, h[0], h[1], h[2], h[3]);
    return NULL;
}

void ps5_xlate_selftest_start(void) {
    const char *v = cfg_get("TOTK_XLATE_SELFTEST");
    if (!v || *v != '1') return;
    pthread_attr_t a; pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 4u << 20);
    pthread_t t;
    if (pthread_create(&t, &a, selftest, NULL)) {
        pthread_attr_setstacksize(&a, 2u << 20);
        if (pthread_create(&t, &a, selftest, NULL)) { rt_log("xlate selftest: no thread"); return; }
    }
    pthread_detach(t);
}
#endif
