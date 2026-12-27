// The shader translator inside the title: the same request and reply lines as `ns2_xlate --serve`, as a call. On the PC
// gfx_shader.c talks to translator child processes; a PS5 title starts no processes, so every request is a call on the
// caller's thread, to one of two engines linked in:
//   ryujinx  tools/xlate (Ryujinx's shader compiler, C#) through NativeAOT: build/xlate-ps5/xlate_aot.o
//            (ps5/build_xlate_ps5.py). Its output is the PC's, so a shader cache made on the PC stays valid.
//   rust     st-sm86-spirv (crates/), the Linux release's translator: build/xlate-rs (ps5/xlate-rs). No runtime under it.
// TOTK_XLATE_ENGINE picks one; by default ryujinx when the ini names the PC's translator (xlate_id), else rust.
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

int ns2_xlate_line(const char *line, char *reply, int cap) __attribute__((weak));   // ryujinx
int st_xlate_line(const char *line, char *reply, int cap) __attribute__((weak));    // rust

static pthread_once_t engine_once = PTHREAD_ONCE_INIT;
static int use_rust;
static void pick_engine(void) {
    const char *e = cfg_get("TOTK_XLATE_ENGINE"), *id = cfg_get("TOTK_XLATE_ID");
    if (e && !strcmp(e, "rust")) use_rust = st_xlate_line != NULL;
    else if (e && !strcmp(e, "ryujinx")) use_rust = ns2_xlate_line == NULL;
    else use_rust = st_xlate_line != NULL && (!(id && *id) || ns2_xlate_line == NULL);
    rt_log("xlate: in-title translator %s", use_rust ? "st-sm86-spirv (rust)" : "Ryujinx (NativeAOT)");
}
// What gfx_shader.c hashes into the cache keys when no xlate_id is configured.
const char *ps5_xlate_identity(void) {
    pthread_once(&engine_once, pick_engine);
    return use_rust ? "st-sm86-spirv 0.3.0 ps5" : "Ryujinx 1.3.2 ns2_xlate ps5";
}

static pthread_once_t env_once = PTHREAD_ONCE_INIT;
static void set_env(void) {
    // NativeAOT's GC: a small heap with a bounded reservation (its default reserves 256 GB of address space for regions,
    // and 4 GB of bookkeeping for them, which the PS5 refuses). Hex digits without 0x: RhConfig reads no prefix.
    setenv("DOTNET_GCHeapHardLimit", "10000000", 0);    // 256 MiB
    setenv("DOTNET_GCRegionRange", "40000000", 0);      // 1 GiB of address space
    setenv("DOTNET_GCgen0size", "2000000", 0);           // 32 MiB
}

int ps5_xlate_available(void) { return ns2_xlate_line != NULL || st_xlate_line != NULL; }

int ps5_xlate_call(const char *line, char *reply, int cap) {
    pthread_once(&engine_once, pick_engine);
    if (use_rust) return st_xlate_line(line, reply, cap);
    if (!ns2_xlate_line) { snprintf(reply, (size_t)cap, "fail ? no translator in this build"); return 1; }
    pthread_once(&env_once, set_env);
    { extern char **environ; extern char **lx_environ, **lx___environ; lx_environ = lx___environ = environ; }   // setenv may have moved it
    return ns2_xlate_line(line, reply, cap);
}

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

static void *selftest(void *arg) {
    (void)arg;
    sleep(20);   // after the game's own start, not racing it
    mkdir("/data/yatmb-ps5/xlate-test", 0777);
    const char *req = "{\"job\":{\"key\":\"f2i_byte\",\"stage\":\"ps\",\"code\":\"/app0/xlate-test/f2i_byte.bin\",\"debug\":false},"
                      "\"out\":\"/data/yatmb-ps5/xlate-test\"}";
    char reply[512];
    if (st_xlate_line) {   // the rust engine first: no runtime under it to go wrong
        double t0 = now_ms();
        int rc = st_xlate_line(req, reply, sizeof reply);
        rt_log("xlate selftest (rust): rc %d, '%s', %.1f ms", rc, reply, now_ms() - t0);
    }
    for (int i = 0; i < 3 && ns2_xlate_line; i++) {
        double t0 = now_ms();
        rt_log("xlate selftest %d: calling the Ryujinx translator", i);
        pthread_once(&env_once, set_env);
        int rc = ns2_xlate_line(req, reply, sizeof reply);
        rt_log("xlate selftest %d (ryujinx): rc %d, '%s', %.1f ms", i, rc, reply, now_ms() - t0);
    }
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
