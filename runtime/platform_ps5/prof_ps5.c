// TOTK_PROFILE=1 (yatmb.ini profile = 1) on the PS5: a sampling profiler on sigsample.c's SIGPROF. Every registered
// thread is sampled each millisecond; a sample weighs the thread's CPU time since its previous one, so a thread blocked
// in a wait weighs nothing. Every ~10 s (TOTK_PROFILE_FRAMES presents, default 600) the hottest instructions of each
// busy thread go to the log as offsets in the executable ("prof: <thread> <share>% exe+0x..."), read back on a PC
// against the linked game (ps5/tools/prof_symbols.py). Diagnostic: the tables are racy by design (a sample may land
// in the window being written), never wrong by more than a few samples.
#if defined(__PROSPERO__)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "prof.h"
#include "platform.h"

#include <pthread.h>
#include <signal.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
int sceKernelUsleep(unsigned int us);
int sceKernelMprotect(void *addr, size_t len, int prot);
int sceKernelQueryMemoryProtection(void *addr, void **start, void **end, uint32_t *prot);

static uintptr_t base;   // the executable's load address

// Where the system functions the runtime calls landed: the hot "abs" lines are system code, named by the nearest of
// these below them (an import's address here is the one the loader bound, ps5_lifecycle.c bound()).
static void log_system_addresses(void) {
    static const struct { const char *name; void *fn; } f[] = {
        {"pthread_mutex_lock", (void *)pthread_mutex_lock}, {"pthread_mutex_unlock", (void *)pthread_mutex_unlock},
        {"pthread_mutex_trylock", (void *)pthread_mutex_trylock}, {"pthread_cond_wait", (void *)pthread_cond_wait},
        {"pthread_cond_timedwait", (void *)pthread_cond_timedwait}, {"pthread_cond_signal", (void *)pthread_cond_signal},
        {"pthread_cond_broadcast", (void *)pthread_cond_broadcast}, {"pthread_kill", (void *)pthread_kill},
        {"pthread_self", (void *)pthread_self}, {"sched_yield", (void *)sched_yield}, {"nanosleep", (void *)nanosleep},
        {"usleep", (void *)usleep}, {"sceKernelUsleep", (void *)sceKernelUsleep}, {"clock_gettime", (void *)clock_gettime},
        {"sceKernelMprotect", (void *)sceKernelMprotect}, {"mprotect", (void *)mprotect},
        {"sceKernelQueryMemoryProtection", (void *)sceKernelQueryMemoryProtection},
    };
    for (unsigned i = 0; i < sizeof f / sizeof *f; i++) {
        void *volatile p = f[i].fn;
        rt_log("prof: system %s at %#llx (exe%+lld)", f[i].name, (unsigned long long)(uintptr_t)p,
               (long long)((uintptr_t)p - base));
    }
}

#define TAB 32768   // power of two
#define NSLOT 512
typedef struct { volatile uint64_t key; volatile uint64_t ns; } Ent;   // key: slot << 48 | offset + 1, 0 empty
static Ent tab[2][TAB];
static volatile uint64_t slot_ns[2][NSLOT];
static volatile int cur;
static volatile uint64_t lost;
static uint64_t every = 600, next_at;

static void hook(uint32_t tid, int slot, uint64_t rip, uint64_t caller, uint64_t cpu_ns) {
    (void)tid;
    if (slot < 0 || slot >= NSLOT) return;
    uint64_t w = cpu_ns ? cpu_ns : 1;
    int t = __atomic_load_n(&cur, __ATOMIC_RELAXED);
    __atomic_add_fetch(&slot_ns[t][slot], w, __ATOMIC_RELAXED);
    // Outside the executable (libkernel's waits and locks): the caller in the executable instead, flagged, so the line
    // names who calls the system; with no caller found, the address itself.
    uint64_t off;
    if (rip >= base && rip - base < (1ull << 39)) off = rip - base;
    else if (caller >= base && caller - base < (1ull << 39)) off = (1ull << 39) | (caller - base);
    else off = (1ull << 40) | (rip & 0xffffffffffull);
    uint64_t key = ((uint64_t)slot << 48) | (off + 1);
    uint64_t h = (key * 0x9E3779B97F4A7C15ull) >> 49;   // 15 bits
    for (int i = 0; i < 64; i++, h = (h + 1) & (TAB - 1)) {
        uint64_t k = __atomic_load_n(&tab[t][h].key, __ATOMIC_ACQUIRE);
        if (!k) {
            uint64_t z = 0;
            if (__atomic_compare_exchange_n(&tab[t][h].key, &z, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) k = key;
            else k = z;
        }
        if (k == key) { __atomic_add_fetch(&tab[t][h].ns, w, __ATOMIC_RELAXED); return; }
    }
    __atomic_add_fetch(&lost, 1, __ATOMIC_RELAXED);
}

int prof_sampler_start(void) {
    const char *e = cfg_get("TOTK_PROFILE");
    if (!e || !*e || !strcmp(e, "0")) return 0;
    const char *f = cfg_get("TOTK_PROFILE_FRAMES");
    if (f && atoi(f) > 0) every = (uint64_t)atoi(f);
    base = plat_exe_base();
    if (!plat_sample_start(1000, hook)) { rt_log("prof: the sampler did not start"); return 0; }
    log_system_addresses();
    rt_log("prof: sampling every thread each 1 ms, written every %llu frames; executable at %#llx",
           (unsigned long long)every, (unsigned long long)base);
    return 1;
}

static int by_ns(const void *a, const void *b) {
    uint64_t x = ((const Ent *)a)->ns, y = ((const Ent *)b)->ns;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void write_table(int t, double secs) {
    static Ent copy[TAB];
    int n = 0;
    for (int i = 0; i < TAB; i++)
        if (tab[t][i].key && tab[t][i].ns) copy[n++] = (Ent){tab[t][i].key, tab[t][i].ns};
    qsort(copy, (size_t)n, sizeof *copy, by_ns);
    uint64_t all = 0;
    for (int s = 0; s < NSLOT; s++) all += slot_ns[t][s];
    rt_log("prof: window %.1f s, %.2f CPU-seconds sampled, %llu samples lost", secs, all / 1e9,
           (unsigned long long)__atomic_exchange_n(&lost, 0, __ATOMIC_RELAXED));
    for (int s = 0; s < NSLOT; s++) {
        uint64_t sn = slot_ns[t][s];
        if (sn < (uint64_t)(secs * 0.05e9)) continue;   // threads busy under 5% of a core
        char name[48] = "?";
        plat_sample_slot_name(s, name, sizeof name);
        rt_log("prof: thread %d '%s': %.1f%% of a core", s, name, 100.0 * sn / (secs * 1e9));
        int shown = 0;
        for (int i = 0; i < n && shown < 40; i++) {
            if ((int)(copy[i].key >> 48) != s) continue;
            uint64_t off = (copy[i].key & ((1ull << 48) - 1)) - 1;
            double pct = 100.0 * copy[i].ns / sn;
            if (pct < 0.4) break;
            if (off >> 40) rt_log("prof:   %5.1f%% abs+0x%llx", pct, (unsigned long long)(off & 0xffffffffffull));
            else if (off >> 39) rt_log("prof:   %5.1f%% sys from exe+0x%llx", pct, (unsigned long long)(off & ((1ull << 39) - 1)));
            else rt_log("prof:   %5.1f%% exe+0x%llx", pct, (unsigned long long)off);
            shown++;
        }
    }
}

void prof_sampler_frame(uint64_t frame, uint64_t now, uint64_t d) {
    (void)d;
    static uint64_t t0;
    if (!base) return;
    if (!next_at) { next_at = frame + every; t0 = now; return; }
    if (frame < next_at) return;
    next_at = frame + every;
    int t = cur;
    __atomic_store_n(&cur, t ^ 1, __ATOMIC_RELEASE);
    plat_sleep_ms(2);   // samples in flight land in the old table
    write_table(t, (now - t0) / 1e9);
    memset((void *)tab[t], 0, sizeof tab[t]);
    memset((void *)slot_ns[t], 0, sizeof slot_ns[t]);
    t0 = now;
}

void prof_sampler_write(void) {}
#endif
