// Yoshi built on the PS5 (see README.md): the player's .nup in, an installed title out, with no PC.
//
//   1. ExeFS out of the .nup                        st-recomp extract-nup (Rust, in this process)
//   2. lift, every chunk straight to the compilers  st-recomp lift + st_recomp_set_sink; N compile threads (cc1)
//   3. module glue and RomFS index                  st-recomp build --glue-only: modules.c, romfs_config.h, romfs-index.bin
//   4. compile the glue and the install-side runtime files (romfs.c, patches.c, ov_zstd.c) against it
//   5. link: lld -r of the game objects in groups (read back from objects.pack), then the final -pie link with the
//      runtime, the groups and the glue; inputs and outputs in memory (ps5/kit.py's link, as recorded in the kit)
//   6. PS5 module and SELF (ps5link), written as TITLE/eboot.bin with the title's other files from the kit
//
// The kit (ps5/builder/kit.py) holds what is the same for every player: the runtime as one relocatable object, the
// headers, the link inputs and the argument lists, one argument per line with {kit} and {work} for the two folders.
#include "yb_build.h"

#include <ctype.h>
#include <dirent.h>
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
size_t st_recomp_last_error(char *buf, size_t cap);   // the message of the last failed st_recomp_run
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


static int recomp_fail(Run *r, const char *what) {
    char msg[1200] = "";
    st_recomp_last_error(msg, sizeof msg);
    return fail(r, "st-recomp %s failed: %s", what, *msg ? msg : "(no message)");
}

// ---- compiling: a queue of chunks from the lifter, N threads of cc1

typedef struct {
    char *path;   // the chunk's path as the lifter names it (the object's name in the link)
    char *text;
    size_t len;
    void *obj;
    size_t obj_len;
    long off;     // where the object is in the pack file (game chunks: written there and freed once compiled)
    char *cached; // the object cache file holding it instead (objcache/<key>.o), when there is one
} Unit;

static int unit_by_path(const void *a, const void *b) {
    return strcmp((*(Unit *const *)a)->path, (*(Unit *const *)b)->path);
}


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
    // the compiled chunks go to one file on the disk (one sequential write: a title's writes of many small files are
    // slow), each freed once written: no object stays in memory until the link reads its group back
    FILE *pack;
    long pack_end;
    int pack_failed;
    // the runtime's replacements of guest functions (wraps.txt): which ones the chunks define, found as they come
    StrList wraps;
    char *have;
    // the object cache (objcache/ in the work folder): an object is kept under the SHA-256 of what made it (the kit's
    // headers and flags, the lifter's layout.h and patches.h, the chunk's name and C), so a rebuild after an update
    // of the port compiles only the chunks that changed. kit_id comes from the kit (build.txt), gen_id is read once.
    char cache_dir[1024], gen_dir[1024], kit_id[80];
    uint8_t gen_id[32];
    int gen_id_ready, cache_on;
    long cache_hits;
} Compiler;

// C waiting to be compiled, at most: the lifter waits above it (Pit Stop held all ~0.9 GB of its C; ours is twice that)
#define QUEUE_LIMIT ((size_t)256 << 20)
// The game objects are linked relocatably in groups of about this size, each read back from the pack for its link
#define GROUP_BYTES ((size_t)224 << 20)

static int sym_defined_in(const uint8_t *o, size_t n, const char *name);

// gen_id: layout.h and patches.h, which the lift writes before its first chunk (called with c->mu held)
static void gen_id_once(Compiler *c) {
    if (c->gen_id_ready) return;
    Sha256 h;
    pl_sha256_init(&h);
    const char *names[] = {"layout.h", "patches.h"};
    for (int i = 0; i < 2; i++) {
        char p[1200];
        snprintf(p, sizeof p, "%s/%s", c->gen_dir, names[i]);
        size_t n = 0;
        void *t = slurp(p, &n);
        pl_sha256_update(&h, names[i], strlen(names[i]) + 1);
        if (t) pl_sha256_update(&h, t, n);
        free(t);
    }
    pl_sha256_final(&h, c->gen_id);
    c->gen_id_ready = 1;
}

static void cache_path(Compiler *c, const Unit *u, char *out, size_t n) {
    Sha256 h;
    pl_sha256_init(&h);
    pl_sha256_update(&h, "yb-objcache-1", 13);
    pl_sha256_update(&h, c->kit_id, strlen(c->kit_id));
    pl_sha256_update(&h, c->gen_id, 32);
    pl_sha256_update(&h, u->path, strlen(u->path) + 1);
    pl_sha256_update(&h, u->text, u->len);
    uint8_t d[32];
    pl_sha256_final(&h, d);
    char hex[65];
    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", d[i]);
    snprintf(out, n, "%s/%s.o", c->cache_dir, hex);
}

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
        char cp[1200] = "";
        if (c->cache_on) {
            pthread_mutex_lock(&c->mu);
            gen_id_once(c);
            pthread_mutex_unlock(&c->mu);
            cache_path(c, u, cp, sizeof cp);
            struct stat st;
            if (!stat(cp, &st) && st.st_size > 0) {   // compiled before with the same input: taken as it is
                u->obj_len = (size_t)st.st_size;
                u->obj = (void *)1;
                u->cached = strdup(cp);
                pthread_mutex_lock(&c->mu);
                c->cache_hits++;
                pthread_mutex_unlock(&c->mu);
            }
        }
        if (!u->cached && !(c->cancel && *c->cancel)) {
            compile_unit(c, u, &c->cc1, c->input_at, c->main_name_at, c->extra, c->nextra);
            if (u->obj && *cp) {   // kept for the next build: written whole, then renamed into place
                char tmp[1300];
                snprintf(tmp, sizeof tmp, "%s.tmp", cp);
                if (spit(tmp, u->obj, u->obj_len) && !rename(tmp, cp)) u->cached = strdup(cp);
                else remove(tmp);
            }
        }
        pthread_mutex_lock(&c->mu);
        c->queued_bytes -= u->len;
        free(u->text), u->text = NULL;
        if (u->obj) {
            // the object's bytes: in memory when compiled now, else read from the cache for the wraps scan
            void *bytes = u->obj;
            int from_cache = bytes == (void *)1;
            if (from_cache) {
                size_t n = 0;
                pthread_mutex_unlock(&c->mu);
                bytes = slurp(u->cached, &n);
                pthread_mutex_lock(&c->mu);
                if (!bytes || n != u->obj_len) { free(bytes); bytes = NULL; c->pack_failed = 1; }
            }
            for (int w = 0; bytes && w < c->wraps.n; w++)
                if (!c->have[w] && sym_defined_in(bytes, u->obj_len, c->wraps.v[w])) c->have[w] = 1;
            if (!u->cached && bytes) {   // no cache file: to the pack, read back from there by the link
                u->off = c->pack_end;
                if (fwrite(bytes, 1, u->obj_len, c->pack) != u->obj_len) c->pack_failed = 1;
                c->pack_end += (long)u->obj_len;
            }
            free(bytes == (void *)1 ? NULL : bytes);
            u->obj = (void *)1;   // written: the link reads it back from the cache file or the pack
        }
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
// The cc1 arguments for one kind of file, with the input at *input_at and the name after -main-file-name at
// *main_name_at: read from the kit (cc1_NAME.args, made on the PC by clang's driver, ps5/builder/kit.py), so the
// console runs cc1 alone, as Pit Stop's builder does. clang's driver inside the title crashed it (2026-12-28).
static int cc1_for(Run *r, const char *kit, const char *work, const char *name, StrList *out, int *input_at,
                   int *main_name_at) {
    char file[128];
    snprintf(file, sizeof file, "cc1_%s.args", name);
    if (!read_args(kit, work, file, out)) return fail(r, "the kit has no %s", file);
    *input_at = *main_name_at = -1;
    for (int i = 0; i < out->n; i++) {
        if (!strcmp(out->v[i], "/yb/input.c")) *input_at = i;
        if (i && !strcmp(out->v[i - 1], "-main-file-name")) *main_name_at = i;
    }
    if (*input_at < 0) return fail(r, "%s names no input (/yb/input.c)", file);
    say(r, YB_STEP_COMPILE, 0, 0, "compiler flags for %s: %d arguments", name, out->n);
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
    if (rc) {
        char msg[700] = "";
        st_recomp_last_error(msg, sizeof msg);
        return snprintf(why, wn, "the ExeFS could not be read from this file: %s", *msg ? msg : "st-recomp extract-nup failed"), 0;
    }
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

// The title's yatmb.ini with `romfs = value` under [paths] (any earlier romfs line there replaced): the game reads
// its RomFS from the .nup in place, by the path the title sees
static int ini_set_romfs(const char *title, const char *value) {
    char path[1024];
    snprintf(path, sizeof path, "%s/yatmb.ini", title);
    size_t n = 0;
    char *t = slurp(path, &n);
    size_t cap = n + strlen(value) + 64;
    char *o = malloc(cap), *w = o;
    int in_paths = 0, done = 0;
    const char *line = t ? t : "";
    while (*line) {
        const char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line + 1) : strlen(line);
        const char *k = line;
        while (*k == ' ' || *k == '\t') k++;
        if (*k == '[') {
            if (in_paths && !done) w += sprintf(w, "romfs = %s\n", value), done = 1;
            in_paths = !strncmp(k, "[paths]", 7);
        }
        int is_romfs = in_paths && !strncmp(k, "romfs", 5) && (k[5] == ' ' || k[5] == '=' || k[5] == '\t');
        if (!is_romfs) memcpy(w, line, len), w += len;
        if (len && line[len - 1] != '\n' && !nl) *w++ = '\n';
        if (in_paths && !done && !strncmp(k, "[paths]", 7)) w += sprintf(w, "romfs = %s\n", value), done = 1;
        line += len;
    }
    if (!done) w += sprintf(w, "\n[paths]\nromfs = %s\n", value);
    int ok = spit(path, o, (size_t)(w - o));
    free(o), free(t);
    return ok;
}

// ---- the build

// The home screen shows a homebrew title's icon, name and backdrop from copies the console took when the title was
// first registered (/user/appmeta/<title id>, and param.json in /system_data/priv/appmeta/<title id>), and deleting
// the tile and restarting did not renew them (console, 29/12/2026: Yoshi's copies dated from its first install, without
// the backdrop flag or pictures). So the install refreshes them from the title's sce_sys where this process may write
// there; elsewhere it changes nothing (the console's title sandbox, 29/12/2026: no access, the FTP server has it).
static void refresh_appmeta(Run *r, const char *title) {
    char path[1024], dir[256], tid[32] = "";
    size_t n;
    snprintf(path, sizeof path, "%s/sce_sys/param.json", title);
    char *pj = slurp(path, &n);
    if (!pj) return;
    char *z = realloc(pj, n + 1);
    if (!z) { free(pj); return; }
    pj = z, pj[n] = 0;
    int ok = json_str(pj, NULL, "titleId", tid, sizeof tid) && strlen(tid) == 9;
    free(pj);
    if (!ok) return;
    static const char *const user_files[] = {"param.json", "icon0.png", "pic0.dds", "pic1.dds"};
    int copied = 0, tried = 0;
    for (int pass = 0; pass < 2; pass++) {
        snprintf(dir, sizeof dir, pass ? "/system_data/priv/appmeta/%s" : "/user/appmeta/%s", tid);
        if (access(dir, W_OK)) continue;
        for (int i = 0; i < (pass ? 1 : 4); i++) {
            snprintf(path, sizeof path, "%s/sce_sys/%s", title, user_files[i]);
            void *f = slurp(path, &n);
            if (!f) continue;
            char dst[512];
            snprintf(dst, sizeof dst, "%s/%s", dir, user_files[i]);
            tried++;
            copied += spit(dst, f, n);
            free(f);
        }
    }
    if (tried) say(r, YB_STEP_INSTALL, 1, 2, "home screen copies of the icon, name and backdrop: %d of %d renewed", copied, tried);
}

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
    if (cc1_for(r, kit, work, "game", &c.cc1, &c.input_at, &c.main_name_at)) return 1;
    if (!read_args(kit, work, "wraps.txt", &c.wraps)) return fail(r, "the kit has no wraps.txt");
    c.have = calloc((size_t)c.wraps.n + 1, 1);
    snprintf(c.gen_dir, sizeof c.gen_dir, "%s/gen", work);
    snprintf(c.cache_dir, sizeof c.cache_dir, "%s/objcache", work);
    {
        StrList b = {0};
        if (read_args(kit, work, "build.txt", &b))
            for (int i = 0; i < b.n; i++)
                if (!strncmp(b.v[i], "kit_id=", 7)) snprintf(c.kit_id, sizeof c.kit_id, "%s", b.v[i] + 7);
        sl_free(&b);
    }
    c.cache_on = c.kit_id[0] && !getenv("YB_NO_OBJCACHE");
    if (c.cache_on) mkdirs(c.cache_dir);
    char pack_path[1024];
    snprintf(pack_path, sizeof pack_path, "%s/objects.pack", work);
    c.pack = fopen(pack_path, "w+b");
    if (!c.pack) return fail(r, "cannot write %s: %s", pack_path, strerror(errno));
    setvbuf(c.pack, NULL, _IOFBF, 4 << 20);
    int jobs = p->jobs > 0 ? p->jobs : 12;
    pthread_t *th = calloc((size_t)jobs, sizeof *th);
    setenv("ST_FIRST_BASE", "2800000000", 1);   // the PS5 module base (the runtime's ps5-high144 layout)
    st_recomp_set_sink(sink, &c);
    // layout.h and patches.h are written by the lift before its first chunk: the compilers read them from disk
    for (int i = 0; i < jobs; i++) {
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 16u << 20);   // clang recurses deeply on the bigger functions
        int e = pthread_create(&th[i], &at, compile_thread, &c);
        pthread_attr_destroy(&at);
        if (e) return fail(r, "could not start compile thread %d (%d)", i, e);
    }
    say(r, YB_STEP_COMPILE, 0, c.expected, "%d compile threads started", jobs);
    {
        StrList a = {0};
        char j[16];
        snprintf(j, sizeof j, "%d", jobs > 4 ? 4 : jobs);
        sl_push(&a, "st-recomp"), sl_push(&a, "lift"), sl_push(&a, "--exefs"), sl_push(&a, exefs);
        sl_push(&a, "--out"), sl_push(&a, gen), sl_push(&a, "--jobs"), sl_push(&a, j), sl_push(&a, "--quiet");
        say(r, YB_STEP_COMPILE, 0, c.expected, "lifting the game code to C, compiling as it comes");
        int rc = st_recomp_run(a.n, (const char *const *)a.v) ? recomp_fail(r, "lift") : 0;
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
    if (c.pack_failed || fflush(c.pack)) return fail(r, "writing the objects failed (is the drive full?): %s", strerror(errno));
    // linked in the chunks' order, not the order they finished in: the same input makes the same eboot
    qsort(c.done, (size_t)c.dn, sizeof *c.done, unit_by_path);
    size_t game_bytes = 0;
    for (int i = 0; i < c.dn; i++) game_bytes += c.done[i]->obj_len;
    say(r, YB_STEP_COMPILE, c.compiled, c.compiled, "%ld chunks compiled (%ld of them from the object cache), %zu MiB of objects",
        c.compiled, c.cache_hits, game_bytes >> 20);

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
        int rc = st_recomp_run(a.n, (const char *const *)a.v) ? recomp_fail(r, "build --glue-only") : 0;
        sl_free(&a);
        if (rc) return 1;
    }

    // 4. modules.c and the install-side runtime files, with the runtime's flags (build_runtime.py compiles them so)
    StrList glue_objs_names = {0};
    Unit glue[4] = {0};
    {
        StrList rt_cc1 = {0};
        int rt_in, rt_main;
        if (cc1_for(r, kit, work, "rt", &rt_cc1, &rt_in, &rt_main)) return 1;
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
        sl_free(&rt_cc1);
        say(r, YB_STEP_GLUE, 4, 4, "glue and install-side runtime compiled");
        if (CANCELLED()) return fail(r, "cancelled");
    }

    // 5. link
    char msgs_buf[4096];
    size_t pie_len = 0;
    void *pie = NULL;
    {
        // the game objects, relocatably in groups: each group's objects read back from the pack, linked into one
        // object in memory, then freed (the peak is a group and its output, not every object and the whole output)
        StrList wrap_flags = {0}, fargs = {0}, a = {0};
        for (int w = 0; w < c.wraps.n; w++) {
            char f[512];
            if (c.have[w]) snprintf(f, sizeof f, "--wrap=%s", c.wraps.v[w]);
            else snprintf(f, sizeof f, "--defsym=__real_%s=0", c.wraps.v[w]);
            sl_push(&wrap_flags, f);
        }
        void *groups[64] = {0};
        size_t group_len[64] = {0};
        int ng = 0;
        char *msgs = NULL;
        int rc;
        for (int i0 = 0; i0 < c.dn;) {
            if (ng == 64) return fail(r, "too many object groups");
            size_t bytes = 0;
            int i1 = i0;
            while (i1 < c.dn && (i1 == i0 || bytes + c.done[i1]->obj_len <= GROUP_BYTES)) bytes += c.done[i1++]->obj_len;
            void **bufs = calloc((size_t)(i1 - i0), sizeof *bufs);
            sl_push(&a, "-r");
            for (int i = i0; i < i1; i++) {
                Unit *u = c.done[i];
                if (u->cached) {
                    size_t got = 0;
                    bufs[i - i0] = slurp(u->cached, &got);
                    if (!bufs[i - i0] || got != u->obj_len) return fail(r, "reading %s back failed", u->cached);
                } else {
                    bufs[i - i0] = malloc(u->obj_len ? u->obj_len : 1);
                    if (fseek(c.pack, u->off, SEEK_SET) || fread(bufs[i - i0], 1, u->obj_len, c.pack) != u->obj_len)
                        return fail(r, "reading the objects back failed");
                }
                snprintf(path, sizeof path, "/yb/obj/%d.o", i);
                lld_mem_input(path, bufs[i - i0], u->obj_len);
                sl_push(&a, path);
            }
            snprintf(path, sizeof path, "/yb/group%d.o", ng);
            sl_push(&a, "-o"), sl_push(&a, path);
            lld_mem_output(path);
            say(r, YB_STEP_LINK, ng, 0, "relocatable link of objects %d-%d (%zu MiB)", i0, i1 - 1, bytes >> 20);
            rc = lld_link((const char *const *)a.v, a.n, &msgs);
            sl_free(&a);
            if (!rc) groups[ng] = lld_take_output(path, &group_len[ng]);
            lld_mem_clear();
            for (int i = 0; i < i1 - i0; i++) free(bufs[i]);
            free(bufs);
            if (rc || !groups[ng]) {
                snprintf(msgs_buf, sizeof msgs_buf, "%s", msgs ? msgs : "");
                free(msgs);
                return fail(r, "lld -r: %s", msgs_buf);
            }
            free(msgs), msgs = NULL;
            ng++, i0 = i1;
            if (CANCELLED()) return fail(r, "cancelled");
        }
        fclose(c.pack), c.pack = NULL;
        remove(pack_path);
        // the object cache keeps this build's objects only: any other file there is from an older port or game
        if (c.cache_on) {
            DIR *d = opendir(c.cache_dir);
            long pruned = 0;
            if (d) {
                struct dirent *e;
                while ((e = readdir(d))) {
                    if (e->d_name[0] == '.') continue;
                    char full[1400];
                    snprintf(full, sizeof full, "%s/%s", c.cache_dir, e->d_name);
                    int used = 0;
                    for (int i = 0; i < c.dn && !used; i++) used = c.done[i]->cached && !strcmp(c.done[i]->cached, full);
                    if (!used && !remove(full)) pruned++;
                }
                closedir(d);
            }
            if (pruned) say(r, YB_STEP_LINK, ng, ng + 1, "object cache: %ld old objects removed", pruned);
        }
        // the final link: the runtime (rt.o), the groups and the glue where the kit's arguments name /yb/combined.o
        size_t in_bytes = 0;
        for (int g = 0; g < ng; g++) {
            snprintf(path, sizeof path, "/yb/group%d.o", g);
            lld_mem_input(path, groups[g], group_len[g]);
            in_bytes += group_len[g];
        }
        for (int i = 0; i < 4; i++) {
            snprintf(path, sizeof path, "/yb/obj/glue%d.o", i);
            lld_mem_input(path, glue[i].obj, glue[i].obj_len);
        }
        if (!read_args(kit, work, "link_final.args", &fargs)) return fail(r, "the kit has no link_final.args");
        for (int i = 0; i < fargs.n; i++) {
            if (!strcmp(fargs.v[i], "@WRAPS")) { for (int k = 0; k < wrap_flags.n; k++) sl_push(&a, wrap_flags.v[k]); }
            else if (!strcmp(fargs.v[i], "/yb/combined.o")) {
                char *rt = expand("{kit}/link/rt.o", kit, work);
                sl_push(&a, rt), free(rt);
                for (int g = 0; g < ng; g++) snprintf(path, sizeof path, "/yb/group%d.o", g), sl_push(&a, path);
                for (int k = 0; k < 4; k++) snprintf(path, sizeof path, "/yb/obj/glue%d.o", k), sl_push(&a, path);
            } else sl_push(&a, fargs.v[i]);
        }
        sl_push(&a, "-o"), sl_push(&a, "/yb/pie.elf");
        lld_mem_output("/yb/pie.elf");
        say(r, YB_STEP_LINK, ng, ng + 1, "final link (%zu MiB of game objects in)", in_bytes >> 20);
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
        for (int g = 0; g < ng; g++) free(groups[g]);
        for (int i = 0; i < 4; i++) free(glue[i].obj), glue[i].obj = NULL;
        sl_free(&wrap_flags), sl_free(&fargs);
        if (!pie) return fail(r, "lld wrote nothing");
        say(r, YB_STEP_LINK, ng + 1, ng + 1, "linked: %zu MiB", pie_len >> 20);
        {   // YB_KEEP_PIE=<file> (PC harness): the linked game with its symbols, to read profiles against (prof_ps5.c)
            const char *keep = getenv("YB_KEEP_PIE");
            FILE *k = keep && *keep ? fopen(keep, "wb") : NULL;
            if (k) fwrite(pie, 1, pie_len, k), fclose(k);
        }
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
        // the running eboot is this builder: kept as builder/builder.bin (replacing an older one), so L1+R1 at the
        // game's start can bring it back (runtime/platform_ps5/ps5_rebuild.c). A test title without builder/ keeps none.
        snprintf(path, sizeof path, "%s/builder", p->title);
        char cur[1024], keep[1024];
        snprintf(cur, sizeof cur, "%s/eboot.bin", p->title);
        snprintf(keep, sizeof keep, "%s/builder/builder.bin", p->title);
        if (!access(path, F_OK) && !access(cur, R_OK) && rename(cur, keep))
            say(r, YB_STEP_INSTALL, 0, 0, "could not keep the builder's eboot: %s", strerror(errno));
        snprintf(path, sizeof path, "%s/eboot.bin", p->title);
        if (!spit(path, self, self_len)) return free(self), fail(r, "cannot write %s", path);
        free(self);
        say(r, YB_STEP_INSTALL, 1, 2, "wrote %s (%zu MiB)", path, self_len >> 20);
        snprintf(path, sizeof path, "%s/builder/game.bin", p->title);
        if (!access(path, F_OK)) remove(path);   // the game this build replaces, kept by L1+R1: not needed now
        // romfs-index.bin next to the eboot, and the ExeFS the runtime reads (/app0/exefs)
        size_t n;
        snprintf(path, sizeof path, "%s/romfs-index.bin", work);
        void *idx = slurp(path, &n);
        char dst[1024];
        snprintf(dst, sizeof dst, "%s/romfs-index.bin", p->title);
        if (!idx && access(p->nup, R_OK)) say(r, YB_STEP_INSTALL, 1, 2, "no RomFS index (no .nup at %s: a test build)", p->nup);
        else if (!idx || !spit(dst, idx, n)) return free(idx), fail(r, "cannot install romfs-index.bin");
        free(idx);
        // the RomFS: the .nup in place, by /app0/... when it is in the title folder (it moves with the title)
        {
            char rom[1200];
            size_t tl = strlen(p->title);
            if (!strncmp(p->nup, p->title, tl) && p->nup[tl] == '/') snprintf(rom, sizeof rom, "/app0%s", p->nup + tl);
            else snprintf(rom, sizeof rom, "%s", p->nup);
            if (!ini_set_romfs(p->title, rom)) return fail(r, "cannot write the title's yatmb.ini");
            say(r, YB_STEP_INSTALL, 1, 2, "yatmb.ini: romfs = %s", rom);
        }
        refresh_appmeta(r, p->title);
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
    sl_free(&c.cc1);
    return 0;
}
