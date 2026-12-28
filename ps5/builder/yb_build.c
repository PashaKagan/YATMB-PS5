// Yoshi built on the PS5 (see README.md): the player's .nup in, an installed title out, with no PC.
//
//   1. ExeFS out of the .nup                        st-recomp extract-nup (Rust, in this process)
//   2. lift, every chunk straight to the compilers  st-recomp lift + st_recomp_set_sink; N compile threads (cc1)
//   3. module glue and RomFS index                  st-recomp build --glue-only: modules.c, romfs_config.h, romfs-index.bin
//   4. compile the glue and the install-side runtime files (romfs.c, patches.c, ov_zstd.c) against it
//   5. link: lld -r, then the final -pie link, inputs and outputs in memory (ps5/kit.py's link, as recorded in the kit)
//   6. PS5 module and SELF (ps5link), written as TITLE/eboot.bin with the title's other files from the kit
//
// The kit (ps5/builder/kit.py) holds what is the same for every player: the runtime as one relocatable object, the
// headers, the link inputs and the argument lists, one argument per line with {kit} and {work} for the two folders.
#include "yb_build.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "compile.h"
#include "link.h"
#include "ps5link/module.h"
#include "ps5link/self.h"
#include "ps5link/sha256.h"

int st_recomp_run(int argc, const char *const *argv);
int st_recomp_set_sink(int (*cb)(const char *path, const char *text, size_t len, void *ctx), void *ctx);

// ---- small helpers

typedef struct {
    char **v;
    int n, cap;
} StrList;

static void sl_push(StrList *l, const char *s) {
    if (l->n + 1 >= l->cap) l->cap = l->cap ? l->cap * 2 : 64, l->v = realloc(l->v, sizeof *l->v * (size_t)l->cap);
    l->v[l->n++] = strdup(s);
    l->v[l->n] = NULL;
}
static void sl_free(StrList *l) {
    for (int i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    memset(l, 0, sizeof *l);
}

static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void *slurp(const char *path, size_t *n) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st)) return close(fd), NULL;
    char *p = malloc((size_t)st.st_size + 1);
    size_t got = 0;
    while (p && got < (size_t)st.st_size) {
        ssize_t r = read(fd, p + got, (size_t)st.st_size - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (!p || got != (size_t)st.st_size) return free(p), NULL;
    p[got] = 0;
    *n = got;
    return p;
}

static int spit(const char *path, const void *data, size_t n) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0777);   // 0777: the console refuses an eboot written 0666
    if (fd < 0) return 0;
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, (const char *)data + off, n - off > (8u << 20) ? (8u << 20) : n - off);
        if (w <= 0) return close(fd), unlink(tmp), 0;
        off += (size_t)w;
    }
    fchmod(fd, 0777);
    close(fd);
    return rename(tmp, path) == 0;
}

static void mkdirs(const char *path) {
    char b[1024];
    snprintf(b, sizeof b, "%s", path);
    for (char *p = b + 1; *p; p++)
        if (*p == '/') *p = 0, mkdir(b, 0777), *p = '/';
    mkdir(b, 0777);
}

// {kit} and {work} replaced; the result malloc'd.
static char *expand(const char *s, const char *kit, const char *work) {
    size_t cap = strlen(s) + strlen(kit) * 4 + strlen(work) * 4 + 1;
    char *o = malloc(cap), *w = o;
    while (*s) {
        if (!strncmp(s, "{kit}", 5)) w += sprintf(w, "%s", kit), s += 5;
        else if (!strncmp(s, "{work}", 6)) w += sprintf(w, "%s", work), s += 6;
        else *w++ = *s++;
    }
    *w = 0;
    return o;
}

// A kit argument file: one argument per line, blank lines and lines starting with '#' skipped.
static int read_args(const char *kit, const char *work, const char *name, StrList *out) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", kit, name);
    size_t n;
    char *t = slurp(path, &n);
    if (!t) return 0;
    for (char *line = strtok(t, "\n"); line; line = strtok(NULL, "\n")) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = 0;
        if (!l || line[0] == '#') continue;
        char *e = expand(line, kit, work);
        sl_push(out, e);
        free(e);
    }
    free(t);
    return 1;
}

// ---- progress and errors

typedef struct {
    YbProgress cb;
    void *ctx;
    char *err;
    size_t errn;
    double t0;
} Run;

// fmt NULL: progress only, no log line
static void say(Run *r, const char *stage, long done, long total, const char *fmt, ...) {
    char line[1024] = "";
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        int k = snprintf(line, sizeof line, "[%6.1f s] ", now_s() - r->t0);
        vsnprintf(line + k, sizeof line - (size_t)k, fmt, ap);
        va_end(ap);
        fprintf(stderr, "[builder] %s\n", line);
    }
    if (r->cb) r->cb(stage, done, total, fmt ? line : NULL, r->ctx);
}

static int fail(Run *r, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->err, r->errn, fmt, ap);
    va_end(ap);
    say(r, "error", 0, 0, "%s", r->err);
    return 1;
}


// ---- compiling: a queue of chunks from the lifter, N threads of cc1

typedef struct {
    char *path;   // the chunk's path as the lifter names it (the object's name in the link)
    char *text;
    size_t len;
    void *obj;
    size_t obj_len;
} Unit;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t more, room;
    Unit **q;            // queued, not yet taken
    int qn, qcap;
    Unit **done;         // compiled (or failed: obj NULL)
    int dn, dcap;
    long queued, compiled, failed;
    size_t queued_bytes;   // the C waiting in the queue: the lifter waits above the limit
    int closed;
    volatile int *cancel;
    char first_error[2048];
    // the cc1 arguments without the input (the driver's, with "-main-file-name X" and the input at the end replaced)
    StrList cc1;
    int input_at, main_name_at;
    long expected;              // the chunk count the kit's PC build had (the progress bar's total until the lift ends)
    const CompileFile *extra;   // layout.h and patches.h from memory
    int nextra;
    Run *run;
} Compiler;

#define QUEUE_LIMIT ((size_t)1536 << 20)   // C waiting to be compiled, at most

static int sink(const char *path, const char *text, size_t len, void *ctx) {
    Compiler *c = ctx;
    size_t pl = strlen(path);
    if (pl < 2 || strcmp(path + pl - 2, ".c")) return 0;   // layout.h, patches.h, manifests: to the disk as usual
    if (c->cancel && *c->cancel) return 1;                  // stopping: the rest of the lift goes nowhere
    Unit *u = calloc(1, sizeof *u);
    u->path = strdup(path);
    u->text = malloc(len + 1);
    memcpy(u->text, text, len);
    u->text[len] = 0;
    u->len = len;
    pthread_mutex_lock(&c->mu);
    while (c->queued_bytes > QUEUE_LIMIT) pthread_cond_wait(&c->room, &c->mu);
    if (c->qn == c->qcap) c->qcap = c->qcap ? c->qcap * 2 : 256, c->q = realloc(c->q, sizeof *c->q * (size_t)c->qcap);
    c->q[c->qn++] = u;
    c->queued++;
    c->queued_bytes += len;
    pthread_cond_signal(&c->more);
    pthread_mutex_unlock(&c->mu);
    return 1;
}

static void compile_unit(Compiler *c, Unit *u, const StrList *cc1, int input_at, int main_name_at,
                         const CompileFile *extra, int nextra) {
    const char **args = malloc(sizeof *args * (size_t)(cc1->n + 1));
    const char *base = strrchr(u->path, '/');
    base = base ? base + 1 : u->path;
    for (int i = 0; i < cc1->n; i++) args[i] = cc1->v[i];
    args[input_at] = u->path;
    if (main_name_at >= 0) args[main_name_at] = base;
    char *diag = NULL;
    u->obj = cc1_compile_with(args, cc1->n, u->path, u->text, u->len, extra, nextra, &u->obj_len, &diag);
    if (!u->obj) {
        pthread_mutex_lock(&c->mu);
        if (!c->first_error[0]) snprintf(c->first_error, sizeof c->first_error, "%s: %s", u->path, diag ? diag : "cc1 failed");
        pthread_mutex_unlock(&c->mu);
    }
    free(diag);
    free(args);
}

static void *compile_thread(void *arg) {
    Compiler *c = arg;
    for (;;) {
        pthread_mutex_lock(&c->mu);
        while (!c->qn && !c->closed) pthread_cond_wait(&c->more, &c->mu);
        if (!c->qn) { pthread_mutex_unlock(&c->mu); return NULL; }
        Unit *u = c->q[--c->qn];
        pthread_mutex_unlock(&c->mu);
        if (!(c->cancel && *c->cancel)) compile_unit(c, u, &c->cc1, c->input_at, c->main_name_at, c->extra, c->nextra);
        pthread_mutex_lock(&c->mu);
        c->queued_bytes -= u->len;
        free(u->text), u->text = NULL;
        if (c->dn == c->dcap) c->dcap = c->dcap ? c->dcap * 2 : 256, c->done = realloc(c->done, sizeof *c->done * (size_t)c->dcap);
        c->done[c->dn++] = u;
        if (u->obj) c->compiled++; else c->failed++;
        long d = c->compiled + c->failed, q = c->queued;
        pthread_cond_broadcast(&c->room);
        pthread_mutex_unlock(&c->mu);
        long total = c->expected > q ? c->expected : q;
        say(c->run, YB_STEP_COMPILE, d, total, d % 20 ? NULL : "compiled %ld of %ld chunks queued so far", d, q);
    }
}

// The cc1 arguments for `driver_args` with a placeholder input; input_at and main_name_at point at the slots to fill.
static int cc1_for(Run *r, const StrList *driver_args, const char *placeholder, StrList *out, int *input_at,
                   int *main_name_at) {
    StrList a = {0};
    for (int i = 0; i < driver_args->n; i++) sl_push(&a, driver_args->v[i]);
    sl_push(&a, "-c");
    sl_push(&a, placeholder);
    sl_push(&a, "-o");
    sl_push(&a, "/dev/null");
    int n = 0;
    char *diag = NULL;
    char **cc1 = cc1_driver_args((const char *const *)a.v, a.n, &n, &diag);
    sl_free(&a);
    if (!cc1) {
        int rc = fail(r, "clang driver: %s", diag ? diag : "no cc1 job");
        free(diag);
        return rc;
    }
    free(diag);
    *input_at = *main_name_at = -1;
    for (int i = 0; i < n; i++) {
        if (!strcmp(cc1[i], placeholder)) *input_at = out->n;
        if (i && !strcmp(cc1[i - 1], "-main-file-name")) *main_name_at = out->n;
        sl_push(out, cc1[i]);
        free(cc1[i]);
    }
    free(cc1);
    if (*input_at < 0) return fail(r, "clang driver: no input in the cc1 job");
    return 0;
}

// ---- the defined f_* functions in the game objects (which runtime replacements to wrap)

static int sym_defined_in(const uint8_t *o, size_t n, const char *name) {
    if (n < 64 || memcmp(o, "\177ELF", 4)) return 0;
    uint64_t shoff = *(const uint64_t *)(o + 0x28);
    uint16_t shentsize = *(const uint16_t *)(o + 0x3a), shnum = *(const uint16_t *)(o + 0x3c);
    for (int i = 0; i < shnum; i++) {
        const uint8_t *sh = o + shoff + (size_t)i * shentsize;
        if (*(const uint32_t *)(sh + 4) != 2) continue;   // SHT_SYMTAB
        uint64_t off = *(const uint64_t *)(sh + 0x18), size = *(const uint64_t *)(sh + 0x20);
        uint32_t link = *(const uint32_t *)(sh + 0x28);
        const uint8_t *strsh = o + shoff + (size_t)link * shentsize;
        const char *str = (const char *)o + *(const uint64_t *)(strsh + 0x18);
        for (uint64_t s = 24; s + 24 <= size; s += 24) {
            const uint8_t *sym = o + off + s;
            uint16_t shndx = *(const uint16_t *)(sym + 6);
            if (!shndx || (sym[4] >> 4) == 0) continue;   // undefined or local
            if (!strcmp(str + *(const uint32_t *)sym, name)) return 1;
        }
    }
    return 0;
}

// ---- the dump: ExeFS out of the .nup, checked against the kit's expected.json

// work/exefs holds the ExeFS of nup already (work/exefs/.from names the .nup it came from)
static int exefs_from(const char *work, const char *nup) {
    char path[1024];
    snprintf(path, sizeof path, "%s/exefs/.from", work);
    size_t n;
    char *t = slurp(path, &n);
    int same = t && !strcmp(t, nup);
    free(t);
    snprintf(path, sizeof path, "%s/exefs/main", work);
    return same && !access(path, R_OK);
}

static int extract_exefs(const char *nup, const char *work, char *why, size_t wn) {
    if (exefs_from(work, nup)) return 1;
    StrList a = {0};
    sl_push(&a, "st-recomp"), sl_push(&a, "extract-nup"), sl_push(&a, nup), sl_push(&a, "--out"), sl_push(&a, work);
    sl_push(&a, "--only"), sl_push(&a, "exefs"), sl_push(&a, "--overlay-update");
    int rc = st_recomp_run(a.n, (const char *const *)a.v);
    sl_free(&a);
    if (rc) return snprintf(why, wn, "the ExeFS could not be read from this file (st-recomp extract-nup: %d)", rc), 0;
    char path[1024];
    snprintf(path, sizeof path, "%s/exefs/.from", work);
    spit(path, nup, strlen(nup));
    return 1;
}

// The value of "key": "..." after `after` in a JSON text (expected.json's flat strings), into out; 1 when found.
static int json_str(const char *text, const char *after, const char *key, char *out, size_t n) {
    const char *t = after ? strstr(text, after) : text;
    if (!t) return 0;
    char k[128];
    snprintf(k, sizeof k, "\"%s\"", key);
    const char *q = strstr(t, k);
    if (!q) return 0;
    q = strchr(q + strlen(k), '"');
    if (!q) return 0;
    const char *e = strchr(++q, '"');
    if (!e || (size_t)(e - q) >= n) return 0;
    memcpy(out, q, (size_t)(e - q));
    out[e - q] = 0;
    return 1;
}

int yb_check_dump(const char *kit, const char *nup, const char *work, char *version, size_t vn, char *why, size_t wn) {
    char path[1024];
    mkdirs(work);
    if (!extract_exefs(nup, work, why, wn)) return YB_DUMP_BAD;
    snprintf(path, sizeof path, "%s/expected.json", kit);
    size_t n;
    char *exp = slurp(path, &n);
    if (!exp) return snprintf(why, wn, "the kit has no expected.json"), YB_DUMP_BAD;
    if (!json_str(exp, NULL, "display_version", version, vn)) snprintf(version, vn, "?");
    // whose game: main.npdm names the program id (little-endian in its ACI0 and ACID), the same in every version
    char tid[32] = "";
    if (json_str(exp, NULL, "title_id", tid, sizeof tid)) {
        uint64_t id = strtoull(tid, NULL, 16);
        snprintf(path, sizeof path, "%s/exefs/main.npdm", work);
        uint8_t *npdm = slurp(path, &n);
        int found = 0;
        for (size_t i = 0; npdm && i + 8 <= n && !found; i++) found = !memcmp(npdm + i, &id, 8);
        free(npdm);
        if (!found) {
            free(exp);
            snprintf(why, wn, "this is not Yoshi and the Mysterious Book (its program id is not %s)", tid);
            return YB_DUMP_OTHER;
        }
    }
    const char *mods[] = {"main", "rtld", "subsdk0", "subsdk1", "subsdk2", "subsdk3", "sdk"};
    int ok = 1, checked = 0;
    for (size_t i = 0; i < sizeof mods / sizeof *mods && ok; i++) {
        char want[80];
        if (!json_str(exp, "\"exefs_sha256\"", mods[i], want, sizeof want)) continue;
        snprintf(path, sizeof path, "%s/exefs/%s", work, mods[i]);
        uint8_t *f = slurp(path, &n);
        if (!f) { snprintf(why, wn, "this dump has no %s module", mods[i]); ok = 0; break; }
        uint8_t h[32];
        pl_sha256(f, n, h);
        free(f);
        char hex[65];
        for (int k = 0; k < 32; k++) sprintf(hex + 2 * k, "%02x", h[k]);
        if (strcmp(hex, want)) {
            snprintf(why, wn, "this is Yoshi and the Mysterious Book, but not version %s (its %s differs): dump the "
                     "game again with update %s installed, as one .nup with the update merged", version, mods[i], version);
            ok = 0;
        }
        checked++;
    }
    free(exp);
    if (ok && !checked) return snprintf(why, wn, "the kit's expected.json lists no modules"), YB_DUMP_BAD;
    return ok ? YB_DUMP_OK : YB_DUMP_OLD;
}

// ---- the build

int yb_build(const YbParams *p, YbProgress progress, void *ctx, char *err, size_t errn) {
    Run run = {progress, ctx, err, errn, now_s()}, *r = &run;
    err[0] = 0;
    const char *kit = p->kit, *work = p->work;
    char path[1024], exefs[1024], gen[1024];
    mkdirs(work);
    snprintf(exefs, sizeof exefs, "%s", p->exefs ? p->exefs : "");
    if (!p->exefs) snprintf(exefs, sizeof exefs, "%s/exefs", work);
    snprintf(gen, sizeof gen, "%s/gen", work);
    say(r, YB_STEP_EXEFS, 0, 0, "building from %s", p->nup);
#define CANCELLED() (p->cancel && *p->cancel)

    // 1. ExeFS (the check has usually extracted it already)
    if (!p->exefs) {
        char why[512];
        if (!extract_exefs(p->nup, work, why, sizeof why)) return fail(r, "%s", why);
    }
    if (CANCELLED()) return fail(r, "cancelled");

    // 2. lift into the compilers
    StrList game_driver = {0};
    if (!read_args(kit, work, "cc_game.args", &game_driver)) return fail(r, "the kit has no cc_game.args");
    Compiler c = {0};
    pthread_mutex_init(&c.mu, NULL), pthread_cond_init(&c.more, NULL), pthread_cond_init(&c.room, NULL);
    c.run = r;
    c.cancel = p->cancel;
    {
        StrList b = {0};
        if (read_args(kit, work, "build.txt", &b))
            for (int i = 0; i < b.n; i++) if (!strncmp(b.v[i], "chunks=", 7)) c.expected = atol(b.v[i] + 7);
        sl_free(&b);
    }
    if (cc1_for(r, &game_driver, "/yb/input.c", &c.cc1, &c.input_at, &c.main_name_at)) return 1;
    int jobs = p->jobs > 0 ? p->jobs : 12;
    pthread_t *th = calloc((size_t)jobs, sizeof *th);
    setenv("ST_FIRST_BASE", "2800000000", 1);   // the PS5 module base (the runtime's ps5-high144 layout)
    st_recomp_set_sink(sink, &c);
    // layout.h and patches.h are written by the lift before its first chunk: the compilers read them from disk
    for (int i = 0; i < jobs; i++) {
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 16u << 20);   // clang recurses deeply on the bigger functions
        pthread_create(&th[i], &at, compile_thread, &c);
        pthread_attr_destroy(&at);
    }
    {
        StrList a = {0};
        char j[16];
        snprintf(j, sizeof j, "%d", jobs > 4 ? 4 : jobs);
        sl_push(&a, "st-recomp"), sl_push(&a, "lift"), sl_push(&a, "--exefs"), sl_push(&a, exefs);
        sl_push(&a, "--out"), sl_push(&a, gen), sl_push(&a, "--jobs"), sl_push(&a, j), sl_push(&a, "--quiet");
        say(r, YB_STEP_COMPILE, 0, c.expected, "lifting the game code to C, compiling as it comes");
        int rc = st_recomp_run(a.n, (const char *const *)a.v) ? fail(r, "st-recomp lift failed") : 0;
        sl_free(&a);
        pthread_mutex_lock(&c.mu);
        c.closed = 1;
        pthread_cond_broadcast(&c.more);
        pthread_mutex_unlock(&c.mu);
        for (int i = 0; i < jobs; i++) pthread_join(th[i], NULL);
        free(th);
        if (rc) return 1;
    }
    if (CANCELLED()) return fail(r, "cancelled");
    if (c.failed) return fail(r, "%ld chunks did not compile; the first: %s", c.failed, c.first_error);
    size_t game_bytes = 0;
    for (int i = 0; i < c.dn; i++) game_bytes += c.done[i]->obj_len;
    say(r, YB_STEP_COMPILE, c.compiled, c.compiled, "%ld chunks compiled, %zu MiB of objects", c.compiled, game_bytes >> 20);

    // 3. glue: modules.c, romfs_config.h, romfs-index.bin
    {
        StrList a = {0};
        char exp[1024], prof[] = "/data/yatmb-ps5/profile";
        snprintf(exp, sizeof exp, "%s/expected.json", kit);
        sl_push(&a, "st-recomp"), sl_push(&a, "build"), sl_push(&a, "--glue-only");
        sl_push(&a, "--gen-dir"), sl_push(&a, gen), sl_push(&a, "--out"), sl_push(&a, work);
        sl_push(&a, "--exefs"), sl_push(&a, "/app0/exefs"), sl_push(&a, "--romfs"), sl_push(&a, p->nup);
        sl_push(&a, "--profile"), sl_push(&a, prof), sl_push(&a, "--expected"), sl_push(&a, exp);
        const char *dummy[] = {"--runtime", "--runtime-lib", "--toolchain", "--deps", "--ninja"};
        for (size_t i = 0; i < sizeof dummy / sizeof *dummy; i++) sl_push(&a, dummy[i]), sl_push(&a, "/nonexistent");
        say(r, YB_STEP_GLUE, 0, 0, "modules.c, romfs_config.h, romfs-index.bin");
        int rc = st_recomp_run(a.n, (const char *const *)a.v) ? fail(r, "st-recomp build --glue-only failed") : 0;
        sl_free(&a);
        if (rc) return 1;
    }

    // 4. modules.c and the install-side runtime files, with the runtime's flags (build_runtime.py compiles them so)
    StrList glue_objs_names = {0};
    Unit glue[4] = {0};
    {
        StrList rt_driver = {0}, rt_cc1 = {0};
        if (!read_args(kit, work, "cc_rt.args", &rt_driver)) return fail(r, "the kit has no cc_rt.args");
        int rt_in, rt_main;
        if (cc1_for(r, &rt_driver, "/yb/input.c", &rt_cc1, &rt_in, &rt_main)) return 1;
        const char *files[4][2] = {{"modules.c", "{work}"}, {"romfs.c", "{kit}/install"}, {"patches.c", "{kit}/install"},
                                   {"ov_zstd.c", "{kit}/install"}};
        for (int i = 0; i < 4; i++) {
            char *dir = expand(files[i][1], kit, work);
            snprintf(path, sizeof path, "%s/%s", dir, files[i][0]);
            free(dir);
            glue[i].path = strdup(path);
            glue[i].text = slurp(path, &glue[i].len);
            if (!glue[i].text) return fail(r, "cannot read %s", path);
            compile_unit(&c, &glue[i], &rt_cc1, rt_in, rt_main, NULL, 0);   // all four as the runtime (build_runtime.py)
            if (!glue[i].obj) return fail(r, "%s", c.first_error);
            free(glue[i].text), glue[i].text = NULL;
        }
        sl_free(&rt_driver), sl_free(&rt_cc1);
        say(r, YB_STEP_GLUE, 4, 4, "glue and install-side runtime compiled");
        if (CANCELLED()) return fail(r, "cancelled");
    }

    // 5. link
    char msgs_buf[4096];
    size_t pie_len = 0;
    void *pie = NULL;
    {
        // every object by name in memory
        StrList inputs = {0};
        for (int i = 0; i < c.dn; i++) {
            snprintf(path, sizeof path, "/yb/obj/%d.o", i);
            lld_mem_input(path, c.done[i]->obj, c.done[i]->obj_len);
            sl_push(&inputs, path);
        }
        for (int i = 0; i < 4; i++) {
            snprintf(path, sizeof path, "/yb/obj/glue%d.o", i);
            lld_mem_input(path, glue[i].obj, glue[i].obj_len);
            sl_push(&inputs, path);
        }
        // the runtime's replacements of guest functions this game has (link_game.py's wraps)
        StrList wraps = {0}, rargs = {0}, fargs = {0};
        if (!read_args(kit, work, "wraps.txt", &wraps)) return fail(r, "the kit has no wraps.txt");
        StrList wrap_flags = {0}, defsyms = {0};
        for (int w = 0; w < wraps.n; w++) {
            int have = 0;
            for (int i = 0; i < c.dn && !have; i++) have = sym_defined_in(c.done[i]->obj, c.done[i]->obj_len, wraps.v[w]);
            char f[512];
            if (have) {
                snprintf(f, sizeof f, "--wrap=%s", wraps.v[w]), sl_push(&wrap_flags, f);
                snprintf(f, sizeof f, "__wrap_%s", wraps.v[w]), sl_push(&defsyms, f);   // kept through -r (-u)
            } else {
                snprintf(f, sizeof f, "--defsym=__real_%s=0", wraps.v[w]), sl_push(&wrap_flags, f);
            }
        }
        sl_free(&wraps);
        // relocatable link
        if (!read_args(kit, work, "link_r.args", &rargs)) return fail(r, "the kit has no link_r.args");
        StrList a = {0};
        for (int i = 0; i < rargs.n; i++) {
            if (!strcmp(rargs.v[i], "@KEEP")) { for (int k = 0; k < defsyms.n; k++) sl_push(&a, "-u"), sl_push(&a, defsyms.v[k]); }
            else if (!strcmp(rargs.v[i], "@GAME")) { for (int k = 0; k < inputs.n; k++) sl_push(&a, inputs.v[k]); }
            else sl_push(&a, rargs.v[i]);
        }
        sl_push(&a, "-o"), sl_push(&a, "/yb/combined.o");
        lld_mem_output("/yb/combined.o");
        say(r, YB_STEP_LINK, 0, 2, "relocatable link of %d objects", inputs.n + 1);
        char *msgs = NULL;
        int rc = lld_link((const char *const *)a.v, a.n, &msgs);
        sl_free(&a);
        if (rc) {
            snprintf(msgs_buf, sizeof msgs_buf, "%s", msgs ? msgs : "");
            free(msgs);
            return fail(r, "lld -r: %s", msgs_buf);
        }
        free(msgs);
        size_t comb_len = 0;
        void *comb = lld_take_output("/yb/combined.o", &comb_len);
        if (!comb) return fail(r, "lld -r wrote nothing");
        // the game objects are in the combined one now
        for (int i = 0; i < c.dn; i++) free(c.done[i]->obj), c.done[i]->obj = NULL;
        for (int i = 0; i < 4; i++) free(glue[i].obj), glue[i].obj = NULL;
        lld_mem_clear();
        lld_mem_input("/yb/combined.o", comb, comb_len);
        // final link
        if (!read_args(kit, work, "link_final.args", &fargs)) return fail(r, "the kit has no link_final.args");
        for (int i = 0; i < fargs.n; i++) {
            if (!strcmp(fargs.v[i], "@WRAPS")) { for (int k = 0; k < wrap_flags.n; k++) sl_push(&a, wrap_flags.v[k]); }
            else sl_push(&a, fargs.v[i]);
        }
        sl_push(&a, "-o"), sl_push(&a, "/yb/pie.elf");
        lld_mem_output("/yb/pie.elf");
        say(r, YB_STEP_LINK, 1, 2, "final link (%zu MiB in)", comb_len >> 20);
        msgs = NULL;
        rc = lld_link((const char *const *)a.v, a.n, &msgs);
        sl_free(&a);
        if (rc) {
            snprintf(msgs_buf, sizeof msgs_buf, "%s", msgs ? msgs : "");
            free(msgs);
            return fail(r, "lld: %s", msgs_buf);
        }
        free(msgs);
        pie = lld_take_output("/yb/pie.elf", &pie_len);
        lld_mem_clear();
        free(comb);
        sl_free(&inputs), sl_free(&wrap_flags), sl_free(&defsyms), sl_free(&rargs), sl_free(&fargs);
        if (!pie) return fail(r, "lld wrote nothing");
        say(r, YB_STEP_LINK, 2, 2, "linked: %zu MiB", pie_len >> 20);
    }
    sl_free(&glue_objs_names);

    // 6. PS5 module, SELF, the title folder
    {
        StrList stubs_l = {0};
        if (!read_args(kit, work, "stubs.txt", &stubs_l)) return fail(r, "the kit has no stubs.txt");
        Ps5Stub *stubs = calloc((size_t)stubs_l.n, sizeof *stubs);
        char e[256];
        for (int i = 0; i < stubs_l.n; i++) {
            size_t n;
            uint8_t *so = slurp(stubs_l.v[i], &n);
            if (!so || !stub_read(so, n, &stubs[i], e, sizeof e)) return fail(r, "stub %s: %s", stubs_l.v[i], so ? e : "unreadable");
            free(so);
        }
        ModuleOptions mo = {"eboot.elf", 0x02000009, 0x08050001, NULL, 0};
        size_t mod_len = 0, self_len = 0;
        uint8_t *mod = module_write(pie, pie_len, stubs, (size_t)stubs_l.n, &mo, &mod_len, e, sizeof e);
        free(pie);
        for (int i = 0; i < stubs_l.n; i++) stub_free(&stubs[i]);
        free(stubs), sl_free(&stubs_l);
        if (!mod) return fail(r, "ps5link module: %s", e);
        SelfOptions so = {SELF_DEFAULT_AUTHORITY, 0, 0};
        uint8_t *self = self_write(mod, mod_len, &so, &self_len, e, sizeof e);
        free(mod);
        if (!self) return fail(r, "ps5link self: %s", e);
        mkdirs(p->title);
        say(r, YB_STEP_INSTALL, 0, 0, "PS5 module and SELF written");
        // the builder's own eboot is kept as builder/builder.bin: put back as eboot.bin, it builds again (an update)
        snprintf(path, sizeof path, "%s/builder/builder.bin", p->title);
        char cur[1024];
        snprintf(cur, sizeof cur, "%s/eboot.bin", p->title);
        if (access(path, R_OK) && !access(cur, R_OK)) {
            char b[1024];
            snprintf(b, sizeof b, "%s/builder", p->title);
            if (!access(b, F_OK) && rename(cur, path)) say(r, YB_STEP_INSTALL, 0, 0, "could not keep the builder's eboot");
        }
        snprintf(path, sizeof path, "%s/eboot.bin", p->title);
        if (!spit(path, self, self_len)) return free(self), fail(r, "cannot write %s", path);
        free(self);
        say(r, YB_STEP_INSTALL, 1, 2, "wrote %s (%zu MiB)", path, self_len >> 20);
        // romfs-index.bin next to the eboot, and the ExeFS the runtime reads (/app0/exefs)
        size_t n;
        snprintf(path, sizeof path, "%s/romfs-index.bin", work);
        void *idx = slurp(path, &n);
        char dst[1024];
        snprintf(dst, sizeof dst, "%s/romfs-index.bin", p->title);
        if (!idx && access(p->nup, R_OK)) say(r, YB_STEP_INSTALL, 1, 2, "no RomFS index (no .nup at %s: a test build)", p->nup);
        else if (!idx || !spit(dst, idx, n)) return free(idx), fail(r, "cannot install romfs-index.bin");
        free(idx);
        snprintf(dst, sizeof dst, "%s/exefs", p->title);
        mkdirs(dst);
        const char *names[] = {"main", "rtld", "subsdk0", "subsdk1", "subsdk2", "subsdk3", "sdk", "main.npdm"};
        for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
            snprintf(path, sizeof path, "%s/%s", exefs, names[i]);
            void *f = slurp(path, &n);
            if (!f) continue;
            snprintf(dst, sizeof dst, "%s/exefs/%s", p->title, names[i]);
            int ok = spit(dst, f, n);
            free(f);
            if (!ok) return fail(r, "cannot install %s", dst);
        }
    }
    say(r, "done", 1, 1, "built in %.0f s", now_s() - r->t0);
    for (int i = 0; i < c.dn; i++) free(c.done[i]->path), free(c.done[i]);
    free(c.done), free(c.q);
    for (int i = 0; i < 4; i++) free(glue[i].path);
    sl_free(&c.cc1), sl_free(&game_driver);
    return 0;
}
