// Linux (glibc) ABI for the shader translator's NativeAOT runtime on the PS5.
//
// The translator (tools/xlate, Ryujinx's shader compiler) is C#. ps5/xlate_lib builds it with NativeAOT for linux-x64 into a
// static library; Microsoft's prebuilt runtime archives (GC, System.Native, minipal) come with it. Those objects were
// compiled against glibc headers, so every call whose structures, flags, signal numbers or errno values differ from the
// PS5's FreeBSD 11 libc is renamed to lx_<name> in the archives (ps5/xlate_lib/rename.syms, ps5/build_xlate_ps5.py) and
// implemented here. Calls whose ABI is the same on both (string and memory functions, malloc, the opaque pthread types'
// lock/unlock, stdio on a FILE *) are left as they are.
//
// Hardware faults: the runtime's SIGSEGV/SIGBUS/SIGFPE/SIGILL handlers (null references in managed code) are kept here,
// not installed; ps5_guest_memory's handler owns those signals and offers faults it does not own to ps5_aot_fault().
#if defined(__PROSPERO__) && defined(YATMB_PS5)
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <pthread_np.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#define LX extern __attribute__((visibility("hidden")))

// ---- errno ------------------------------------------------------------------------------------------------------------
static _Thread_local int lx_errno_slot;
LX int *lx___errno_location(void) { return &lx_errno_slot; }

static int bsd2lx_errno(int e) {
    if (e <= 10 || (e >= 12 && e <= 34)) return e;   // 1-10 and 12-34 are the same numbers on both
    switch (e) {
    case EDEADLK: return 35; case EAGAIN: return 11; case EINPROGRESS: return 115; case EALREADY: return 114;
    case ENOTSOCK: return 88; case EOPNOTSUPP: return 95; case ETIMEDOUT: return 110; case ECONNREFUSED: return 111;
    case ELOOP: return 40; case ENAMETOOLONG: return 36; case ENOTEMPTY: return 39; case ENOSYS: return 38;
    case EOVERFLOW: return 75; case ECANCELED: return 125; case EILSEQ: return 84; case ENOLCK: return 37;
    case EADDRINUSE: return 98; case ECONNRESET: return 104; case ENOBUFS: return 105; case EISCONN: return 106;
    case ENOTCONN: return 107; case EHOSTUNREACH: return 113; case ENETUNREACH: return 101; case EPROTONOSUPPORT: return 93;
    default: return e;
    }
}
#define LX_ENOSYS 38
#define LX_EOPNOTSUPP 95
#define LX_ENOTTY 25
#define LX_EPERM 1
#define LX_ENOENT 2
#define LX_EINVAL 22
// Every failure is logged (stderr goes to the console's klog), the first 200: the runtime's own errors say little.
// The log is a file of its own (/data/yatmb-ps5/logs/aot.log): standard error from these threads never reached the klog.
static volatile int n_fail_logged, aot_log_fd = -1;
static void aot_log(const char *fmt, ...) {
    if (aot_log_fd < 0) {
        int fd = open("/data/yatmb-ps5/logs/aot.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (fd < 0) return;
        if (!__sync_bool_compare_and_swap(&aot_log_fd, -1, fd)) close(fd);
    }
    char b[512]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (n > 0) write(aot_log_fd, b, (size_t)(n < (int)sizeof b ? n : (int)sizeof b - 1));
    fsync(aot_log_fd);   // the console itself went down once: keep every line
}
static void log_fail(const char *fn, int lx_err) {
    if (__atomic_fetch_add(&n_fail_logged, 1, __ATOMIC_RELAXED) < 400) aot_log("%s failed: errno %d\n", fn, lx_err);
}
#define TR(...) aot_log(__VA_ARGS__)
#define FAIL(rc) do { lx_errno_slot = bsd2lx_errno(errno); log_fail(__func__, lx_errno_slot); return (rc); } while (0)
#define RET(expr) do { long r_ = (long)(expr); if (r_ < 0) { lx_errno_slot = bsd2lx_errno(errno); log_fail(__func__, lx_errno_slot); } return r_; } while (0)
#define SETERR(e, rc) do { lx_errno_slot = (e); log_fail(__func__, lx_errno_slot); return (rc); } while (0)
#define rc_x(rc) rc_x_(__func__, (rc))
static int rc_x_(const char *fn, int rc) { if (rc) log_fail(fn, bsd2lx_errno(rc)); return rc ? bsd2lx_errno(rc) : 0; }   // pthread-style return codes

// ---- process data -----------------------------------------------------------------------------------------------------
extern char **environ;
#define LXDATA __attribute__((visibility("hidden")))
LXDATA char **lx_environ, **lx___environ;
LXDATA FILE *lx_stdout, *lx_stderr, *lx_stdin;
__attribute__((constructor(101))) static void lx_init_data(void) {
    lx_environ = lx___environ = environ;
    lx_stdout = stdout, lx_stderr = stderr, lx_stdin = stdin;
}

// ---- strings ----------------------------------------------------------------------------------------------------------
LX char *lx_strerror(int e) { return strerror(e); }
LX char *lx_strerror_r(int e, char *buf, size_t n) {   // GNU variant: returns the message
    if (n) { snprintf(buf, n, "%s", strerror(e)); }
    return buf;
}
LX const char *lx_gai_strerror(int e) { (void)e; return "name resolution error"; }
LX void lx_syslog(int pri, const char *fmt, ...) { (void)pri; (void)fmt; }

// ---- signals ----------------------------------------------------------------------------------------------------------
// glibc x86_64 layouts.
typedef struct { uint64_t v[16]; } lx_sigset_t;
struct lx_sigaction { void *handler; lx_sigset_t mask; int flags; void *restorer; };
typedef struct { int si_signo, si_errno, si_code, pad; union { struct { int pid; unsigned uid; } kill; void *addr; uint64_t raw[14]; } u; } lx_siginfo_t;
typedef struct {
    uint64_t uc_flags; void *uc_link;
    struct { void *ss_sp; int ss_flags; size_t ss_size; } uc_stack;
    struct { uint64_t gregs[23]; void *fpregs; uint64_t reserved[8]; } mc;
    lx_sigset_t uc_sigmask;
    uint8_t fpregs_mem[512] __attribute__((aligned(16)));
    uint64_t ssp[4];
} lx_ucontext_t;
enum { LX_R8, LX_R9, LX_R10, LX_R11, LX_R12, LX_R13, LX_R14, LX_R15, LX_RDI, LX_RSI, LX_RBP, LX_RBX, LX_RDX, LX_RAX, LX_RCX,
       LX_RSP, LX_RIP, LX_EFL, LX_CSGSFS, LX_ERR, LX_TRAPNO, LX_OLDMASK, LX_CR2 };
#define LX_SA_SIGINFO 4
#define LX_SA_ONSTACK 0x08000000
#define LX_SA_RESTART 0x10000000
#define LX_SA_NODEFER 0x40000000
#define LX_SA_RESETHAND 0x80000000u
#define LX_SIGRTMIN 34
#define LX_NSIG 65

// The runtime's thread activation signal (SIGRTMIN on Linux) goes out as this one.
static int act_bsd_sig = SIGUSR2;
LX int lx___libc_current_sigrtmin(void) { return LX_SIGRTMIN; }
LX int lx___libc_current_sigrtmax(void) { return 64; }

static int lx2bsd_sig(int s) {
    switch (s) {
    case 0: return 0; case 1: return SIGHUP; case 2: return SIGINT; case 3: return SIGQUIT; case 4: return SIGILL;
    case 5: return SIGTRAP; case 6: return SIGABRT; case 7: return SIGBUS; case 8: return SIGFPE; case 9: return SIGKILL;
    case 10: return SIGUSR1; case 11: return SIGSEGV; case 12: return SIGUSR2; case 13: return SIGPIPE; case 14: return SIGALRM;
    case 15: return SIGTERM; case 17: return SIGCHLD; case 18: return SIGCONT; case 19: return SIGSTOP; case 20: return SIGTSTP;
    case 21: return SIGTTIN; case 22: return SIGTTOU; case 23: return SIGURG; case 24: return SIGXCPU; case 25: return SIGXFSZ;
    case 26: return SIGVTALRM; case 27: return SIGPROF; case 28: return SIGWINCH; case 29: return SIGIO; case 31: return SIGSYS;
    case LX_SIGRTMIN: return act_bsd_sig;
    default: return -1;
    }
}
static int bsd2lx_sig(int s) {
    if (s == act_bsd_sig) return LX_SIGRTMIN;
    for (int l = 1; l < 32; l++) if (lx2bsd_sig(l) == s) return l;
    return s;
}
LX int lx_sigemptyset(lx_sigset_t *s) { memset(s, 0, sizeof *s); return 0; }
LX int lx_sigfillset(lx_sigset_t *s) { memset(s, 0xff, sizeof *s); return 0; }
LX int lx_sigaddset(lx_sigset_t *s, int sig) {
    if (sig <= 0 || sig >= LX_NSIG) SETERR(LX_EINVAL, -1);
    s->v[(sig - 1) / 64] |= 1ull << ((sig - 1) % 64);
    return 0;
}
static void lx2bsd_set(const lx_sigset_t *in, sigset_t *out) {
    sigemptyset(out);
    for (int s = 1; s < LX_NSIG; s++)
        if (in->v[(s - 1) / 64] >> ((s - 1) % 64) & 1) { int b = lx2bsd_sig(s); if (b > 0 && b != SIGKILL && b != SIGSTOP) sigaddset(out, b); }
}
static void bsd2lx_set(const sigset_t *in, lx_sigset_t *out) {
    lx_sigemptyset(out);
    for (int b = 1; b < 128; b++) if (sigismember(in, b) == 1) { int l = bsd2lx_sig(b); if (l > 0 && l < LX_NSIG) lx_sigaddset(out, l); }
}

static struct lx_sigaction lx_handlers[LX_NSIG];
static struct lx_sigaction lx_fault_handlers[LX_NSIG];   // SIGSEGV & co: kept, offered by ps5_aot_fault

static void bsd2lx_ctx(const ucontext_t *b, lx_ucontext_t *l) {
    const mcontext_t *m = &b->uc_mcontext;
    memset(l, 0, sizeof *l);
    uint64_t *g = l->mc.gregs;
    g[LX_R8] = m->mc_r8, g[LX_R9] = m->mc_r9, g[LX_R10] = m->mc_r10, g[LX_R11] = m->mc_r11, g[LX_R12] = m->mc_r12;
    g[LX_R13] = m->mc_r13, g[LX_R14] = m->mc_r14, g[LX_R15] = m->mc_r15, g[LX_RDI] = m->mc_rdi, g[LX_RSI] = m->mc_rsi;
    g[LX_RBP] = m->mc_rbp, g[LX_RBX] = m->mc_rbx, g[LX_RDX] = m->mc_rdx, g[LX_RAX] = m->mc_rax, g[LX_RCX] = m->mc_rcx;
    g[LX_RSP] = m->mc_rsp, g[LX_RIP] = m->mc_rip, g[LX_EFL] = m->mc_rflags, g[LX_ERR] = m->mc_err, g[LX_TRAPNO] = m->mc_trapno;
    g[LX_CR2] = m->mc_addr;
    memcpy(l->fpregs_mem, m->mc_fpstate, sizeof l->fpregs_mem);   // both are the fxsave image
    l->mc.fpregs = l->fpregs_mem;
    bsd2lx_set(&b->uc_sigmask, &l->uc_sigmask);
}
static void lx2bsd_ctx(const lx_ucontext_t *l, ucontext_t *b) {
    mcontext_t *m = &b->uc_mcontext;
    const uint64_t *g = l->mc.gregs;
    m->mc_r8 = g[LX_R8], m->mc_r9 = g[LX_R9], m->mc_r10 = g[LX_R10], m->mc_r11 = g[LX_R11], m->mc_r12 = g[LX_R12];
    m->mc_r13 = g[LX_R13], m->mc_r14 = g[LX_R14], m->mc_r15 = g[LX_R15], m->mc_rdi = g[LX_RDI], m->mc_rsi = g[LX_RSI];
    m->mc_rbp = g[LX_RBP], m->mc_rbx = g[LX_RBX], m->mc_rdx = g[LX_RDX], m->mc_rax = g[LX_RAX], m->mc_rcx = g[LX_RCX];
    m->mc_rsp = g[LX_RSP], m->mc_rip = g[LX_RIP], m->mc_rflags = g[LX_EFL];
    memcpy(m->mc_fpstate, l->fpregs_mem, sizeof l->fpregs_mem);
}
static void bsd2lx_info(int lsig, const siginfo_t *b, lx_siginfo_t *l) {
    memset(l, 0, sizeof *l);
    l->si_signo = lsig, l->si_errno = b ? b->si_errno : 0, l->si_code = b ? b->si_code : 0;
    if (b && (lsig == 11 || lsig == 7 || lsig == 8 || lsig == 4)) l->u.addr = b->si_addr;
    else if (b) l->u.kill.pid = b->si_pid, l->u.kill.uid = b->si_uid;
    if (lsig == LX_SIGRTMIN && b && b->si_pid == 0) l->u.kill.pid = getpid();   // thr_kill sends no pid
    if (lsig == LX_SIGRTMIN && b && b->si_code == SI_LWP) l->u.kill.pid = getpid();
}
static void call_lx(const struct lx_sigaction *a, int lsig, siginfo_t *bi, void *buc) {
    lx_siginfo_t li; lx_ucontext_t lu;
    bsd2lx_info(lsig, bi, &li);
    bsd2lx_ctx((ucontext_t *)buc, &lu);
    if (a->flags & LX_SA_SIGINFO) ((void (*)(int, void *, void *))a->handler)(lsig, &li, &lu);
    else ((void (*)(int))a->handler)(lsig);
    lx2bsd_ctx(&lu, (ucontext_t *)buc);
}
static void bsd_trampoline(int bsig, siginfo_t *bi, void *buc) {
    int lsig = bsd2lx_sig(bsig);
    if (lsig <= 0 || lsig >= LX_NSIG) return;
    struct lx_sigaction a = lx_handlers[lsig];
    if (a.handler == (void *)SIG_DFL || a.handler == (void *)SIG_IGN) return;
    int saved = errno;
    call_lx(&a, lsig, bi, buc);
    errno = saved;
}

// A fault ps5_guest_memory does not own: 1 if the runtime's handler took it (it returns to a changed context).
int ps5_aot_fault(int bsig, siginfo_t *bi, void *buc) {
    int lsig = bsd2lx_sig(bsig);
    if (lsig <= 0 || lsig >= LX_NSIG) return 0;
    struct lx_sigaction a = lx_fault_handlers[lsig];
    if (!a.handler || a.handler == (void *)SIG_DFL || a.handler == (void *)SIG_IGN) return 0;
    extern char __start___managedcode[], __stop___managedcode[];
    uintptr_t rip = ((ucontext_t *)buc)->uc_mcontext.mc_rip;
    if (rip < (uintptr_t)__start___managedcode || rip >= (uintptr_t)__stop___managedcode) return 0;
    call_lx(&a, lsig, bi, buc);
    return 1;
}

LX int lx_sigaction(int lsig, const struct lx_sigaction *act, struct lx_sigaction *old) {
    TR("sigaction %d act %p\n", lsig, (void *)act);
    if (lsig <= 0 || lsig >= LX_NSIG) SETERR(LX_EINVAL, -1);
    if (lsig == 11 || lsig == 7 || lsig == 8 || lsig == 4) {
        if (old) *old = lx_fault_handlers[lsig].handler ? lx_fault_handlers[lsig] : (struct lx_sigaction){ .handler = (void *)SIG_DFL };
        if (act) lx_fault_handlers[lsig] = *act;
        return 0;
    }
    int bsig = lx2bsd_sig(lsig);
    if (bsig <= 0) SETERR(LX_EINVAL, -1);
    if (old) {
        if (lx_handlers[lsig].handler) *old = lx_handlers[lsig];
        else { memset(old, 0, sizeof *old); struct sigaction bo; if (!sigaction(bsig, NULL, &bo)) old->handler = (void *)bo.sa_handler; }
    }
    if (!act) return 0;
    struct sigaction ba; memset(&ba, 0, sizeof ba);
    lx2bsd_set(&act->mask, &ba.sa_mask);
    if (act->flags & LX_SA_RESTART) ba.sa_flags |= SA_RESTART;
    if (act->flags & LX_SA_NODEFER) ba.sa_flags |= SA_NODEFER;
    if (act->flags & LX_SA_ONSTACK) ba.sa_flags |= SA_ONSTACK;
    if (act->handler == (void *)SIG_DFL || act->handler == (void *)SIG_IGN) {
        ba.sa_handler = (void (*)(int))act->handler;
        lx_handlers[lsig] = (struct lx_sigaction){ 0 };
    } else {
        lx_handlers[lsig] = *act;
        ba.sa_sigaction = bsd_trampoline, ba.sa_flags |= SA_SIGINFO;
    }
    RET(sigaction(bsig, &ba, NULL));
}
LX void *lx_signal(int lsig, void *h) {
    struct lx_sigaction a = { .handler = h }, o;
    if (lx_sigaction(lsig, &a, &o)) return (void *)SIG_ERR;
    return o.handler;
}
LX int lx_pthread_sigmask(int how, const lx_sigset_t *set, lx_sigset_t *old) {
    int bhow = how == 0 ? SIG_BLOCK : how == 1 ? SIG_UNBLOCK : SIG_SETMASK;
    sigset_t bs, bo;
    if (set) lx2bsd_set(set, &bs);
    int rc = pthread_sigmask(bhow, set ? &bs : NULL, &bo);
    if (!rc && old) bsd2lx_set(&bo, old);
    return rc_x(rc);
}
LX int lx_pthread_kill(pthread_t t, int lsig) {
    int b = lx2bsd_sig(lsig);
    if (b < 0) return LX_EINVAL;
    return rc_x(pthread_kill(t, b));
}
LX int lx_kill(pid_t p, int lsig) {
    int b = lx2bsd_sig(lsig);
    if (b < 0) SETERR(LX_EINVAL, -1);
    RET(kill(p, b));
}

// ---- threads ----------------------------------------------------------------------------------------------------------
LX int lx_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*f)(void *), void *arg) {
    TR("pthread_create\n"); return rc_x(pthread_create(t, a, f, arg)); }
LX int lx_pthread_getattr_np(pthread_t t, pthread_attr_t *a) {
    int rc = pthread_attr_init(a);
    return rc_x(rc ? rc : pthread_attr_get_np(t, a));
}
LX int lx_pthread_setname_np(pthread_t t, const char *n) { pthread_set_name_np(t, n); return 0; }
static clockid_t lx2bsd_clock(int c) {
    switch (c) {
    case 0: return CLOCK_REALTIME; case 1: case 4: return CLOCK_MONOTONIC; case 2: return CLOCK_PROCESS_CPUTIME_ID;
    case 3: return CLOCK_THREAD_CPUTIME_ID; case 5: return CLOCK_REALTIME_FAST; case 6: return CLOCK_MONOTONIC_FAST;
    case 7: return CLOCK_UPTIME; default: return CLOCK_MONOTONIC;
    }
}
// glibc's pthread_mutexattr_t and pthread_condattr_t are 4 bytes; FreeBSD's are a pointer (8), so its init overran the
// runtime's stack copies (SYSTEM_STACK_CHECK_FAILURE in GCEvent::CreateOSManualEventNoThrow). The 4 bytes hold the
// setting here (mutex type + 1, clock id + 1; 0 = default) and the FreeBSD attribute exists only inside the init call.
LX int lx_pthread_mutexattr_init(uint32_t *a) { *a = 0; return 0; }
LX int lx_pthread_mutexattr_destroy(uint32_t *a) { (void)a; return 0; }
LX int lx_pthread_mutexattr_settype(uint32_t *a, int type) { if (type < 0 || type > 3) return LX_EINVAL; *a = (uint32_t)type + 1; return 0; }
LX int lx_pthread_mutex_init(pthread_mutex_t *m, const uint32_t *a) {
    if (!a || !*a) return rc_x(pthread_mutex_init(m, NULL));
    int type = (int)*a - 1;
    pthread_mutexattr_t ba; pthread_mutexattr_init(&ba);
    pthread_mutexattr_settype(&ba, type == 1 ? PTHREAD_MUTEX_RECURSIVE : type == 2 ? PTHREAD_MUTEX_ERRORCHECK : PTHREAD_MUTEX_NORMAL);
    int rc = pthread_mutex_init(m, &ba);
    pthread_mutexattr_destroy(&ba);
    return rc_x(rc);
}
LX int lx_pthread_condattr_init(uint32_t *a) { *a = 0; return 0; }
LX int lx_pthread_condattr_destroy(uint32_t *a) { (void)a; return 0; }
LX int lx_pthread_condattr_setclock(uint32_t *a, int c) { *a = (uint32_t)c + 1; return 0; }
LX int lx_pthread_cond_init(pthread_cond_t *c, const uint32_t *a) {
    if (!a || !*a) return rc_x(pthread_cond_init(c, NULL));
    pthread_condattr_t ba; pthread_condattr_init(&ba);
    pthread_condattr_setclock(&ba, lx2bsd_clock((int)*a - 1));
    int rc = pthread_cond_init(c, &ba);
    pthread_condattr_destroy(&ba);
    return rc_x(rc);
}
LX int lx_pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t) { return rc_x(pthread_cond_timedwait(c, m, t)); }
LX int lx_pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { return rc_x(pthread_cond_wait(c, m)); }
LX int lx_pthread_mutex_lock(pthread_mutex_t *m) { return rc_x(pthread_mutex_lock(m)); }
LX int lx_pthread_setcancelstate(int s, int *o) { (void)s; if (o) *o = 0; return 0; }

// ---- time -------------------------------------------------------------------------------------------------------------
LX int lx_clock_gettime(int c, struct timespec *t) { RET(clock_gettime(lx2bsd_clock(c), t)); }
LX int lx_clock_nanosleep(int c, int flags, const struct timespec *req, struct timespec *rem) {
    struct timespec rel = *req;
    if (flags & 1) {   // TIMER_ABSTIME
        struct timespec now; clock_gettime(lx2bsd_clock(c), &now);
        rel.tv_sec = req->tv_sec - now.tv_sec, rel.tv_nsec = req->tv_nsec - now.tv_nsec;
        if (rel.tv_nsec < 0) rel.tv_nsec += 1000000000, rel.tv_sec--;
        if (rel.tv_sec < 0) return 0;
    }
    return nanosleep(&rel, rem) ? bsd2lx_errno(errno) : 0;
}

// ---- memory -----------------------------------------------------------------------------------------------------------
// An anonymous mmap takes the title's flexible memory, of which little is left (the GC's 1 GiB PROT_NONE reservation was
// refused with ENOMEM). So the runtime's reservations are virtual ranges (sceKernelReserveVirtualRange) and its commits
// (mprotect to readable or writable inside one) are direct memory, mapped there in 64 KiB units; a decommit (mmap
// MAP_FIXED PROT_NONE) or munmap gives the units back.
#include <ps5platform/kernel.h>
#define AOT_UNIT ((size_t)0x10000)
#define AOT_COMMIT_CAP ((size_t)320 << 20)   // the GC's 256 MiB hard limit and its bookkeeping
int ps5_mem_dmem_take(size_t bytes, int64_t *physical);   // ps5_memory.c
void ps5_mem_dmem_give(int64_t physical, size_t bytes);
static size_t aot_committed;   // aot_res_lock
typedef struct { uintptr_t base; size_t size; int64_t *phys; uint8_t *prot; } AotRes;   // phys -1: not committed
static AotRes aot_res[64];
static pthread_mutex_t aot_res_lock = PTHREAD_MUTEX_INITIALIZER;
static AotRes *res_find(uintptr_t a) {
    for (int i = 0; i < 64; i++) if (aot_res[i].size && a >= aot_res[i].base && a < aot_res[i].base + aot_res[i].size) return &aot_res[i];
    return NULL;
}
static int ps5_prot(int prot) {
    return (prot & PROT_READ ? PS5_KERNEL_PROT_CPU_READ : 0) | (prot & PROT_WRITE ? PS5_KERNEL_PROT_CPU_READ | PS5_KERNEL_PROT_CPU_WRITE : 0)
         | (prot & PROT_EXEC ? PS5_KERNEL_PROT_CPU_EXEC | PS5_KERNEL_PROT_CPU_READ : 0);
}
static void *res_new(size_t n) {   // lock held
    n = (n + AOT_UNIT - 1) & ~(AOT_UNIT - 1);
    int i = 0;
    while (i < 64 && aot_res[i].size) i++;
    if (i == 64) return NULL;
    void *va = NULL;
    if (sceKernelReserveVirtualRange(&va, n, 0, AOT_UNIT)) return NULL;
    size_t units = n / AOT_UNIT;
    aot_res[i] = (AotRes){ (uintptr_t)va, n, malloc(units * sizeof(int64_t)), calloc(units, 1) };
    for (size_t u = 0; u < units; u++) aot_res[i].phys[u] = -1;
    TR("reserve %#zx at %p\n", n, va);
    return va;
}
static int unit_commit(AotRes *r, size_t u, int prot) {   // lock held
    uintptr_t at = r->base + u * AOT_UNIT;
    if (r->phys[u] < 0) TR("commit %#lx prot %d (%zu MiB)\n", (unsigned long)at, prot, aot_committed >> 20);
    if (r->phys[u] >= 0) {
        if (r->prot[u] != prot && sceKernelMprotect((void *)at, AOT_UNIT, ps5_prot(prot))) return -1;
        r->prot[u] = (uint8_t)prot;
        return 0;
    }
    int64_t phys;
    if (aot_committed + AOT_UNIT > AOT_COMMIT_CAP) { TR("commit cap reached (%zu MiB)\n", aot_committed >> 20); return -1; }
    if (ps5_mem_dmem_take(AOT_UNIT, &phys)) { TR("no direct memory for a unit\n"); return -1; }
    void *addr = (void *)at;
    if (sceKernelMapDirectMemory(&addr, AOT_UNIT, ps5_prot(prot ? prot : PROT_READ | PROT_WRITE), PS5_KERNEL_MAP_FIXED, phys, AOT_UNIT)) {
        ps5_mem_dmem_give(phys, AOT_UNIT);
        TR("map unit at %#lx failed\n", (unsigned long)at);
        return -1;
    }
    aot_committed += AOT_UNIT;
    memset(addr, 0, AOT_UNIT);   // anonymous memory reads as zeros
    if (!prot) sceKernelMprotect(addr, AOT_UNIT, 0);
    r->phys[u] = phys, r->prot[u] = (uint8_t)prot;
    return 0;
}
static void unit_drop(AotRes *r, size_t u, int keep_va) {   // lock held
    if (r->phys[u] < 0) return;
    void *at = (void *)(r->base + u * AOT_UNIT);
    sceKernelMunmap(at, AOT_UNIT);
    ps5_mem_dmem_give(r->phys[u], AOT_UNIT);
    aot_committed -= AOT_UNIT;
    r->phys[u] = -1, r->prot[u] = 0;
    if (keep_va) { void *va = at; sceKernelReserveVirtualRange(&va, AOT_UNIT, PS5_KERNEL_MAP_FIXED, 0); }
}
// The units wholly inside [a, a+n): the first and one past the last.
static void units_in(AotRes *r, uintptr_t a, size_t n, size_t *u0, size_t *u1) {
    uintptr_t lo = a < r->base ? r->base : a, hi = a + n > r->base + r->size ? r->base + r->size : a + n;
    *u0 = (lo - r->base + AOT_UNIT - 1) / AOT_UNIT, *u1 = (hi - r->base) / AOT_UNIT;
}

LX void *lx_mmap64(void *a, size_t n, int prot, int lflags, int fd, off_t off) {
    int anon = (lflags & 0x20) != 0, fixed = (lflags & 0x10) != 0;
    if (anon && !fixed && (prot == 0 || n >= (1u << 20))) {   // a reservation, or a large allocation: direct memory
        pthread_mutex_lock(&aot_res_lock);
        void *va = res_new(n);
        if (va && prot) {
            AotRes *r = res_find((uintptr_t)va);
            for (size_t u = 0; u < r->size / AOT_UNIT; u++)
                if (unit_commit(r, u, prot)) { va = NULL; break; }
        }
        pthread_mutex_unlock(&aot_res_lock);
        TR("mmap %#zx prot %d -> %p (reserved)\n", n, prot, va);
        if (!va) SETERR(12, MAP_FAILED);
        return va;
    }
    if (anon && fixed) {
        pthread_mutex_lock(&aot_res_lock);
        AotRes *r = res_find((uintptr_t)a);
        if (r) {   // decommit (PROT_NONE) or commit inside a reservation
            size_t u0, u1; units_in(r, (uintptr_t)a, n, &u0, &u1);
            int bad = 0;
            for (size_t u = u0; u < u1; u++) {
                if (prot == 0) unit_drop(r, u, 1);
                else bad |= unit_commit(r, u, prot);
            }
            pthread_mutex_unlock(&aot_res_lock);
            if (bad) SETERR(12, MAP_FAILED);
            return a;
        }
        pthread_mutex_unlock(&aot_res_lock);
    }
    int f = lflags & (MAP_SHARED | MAP_PRIVATE | MAP_FIXED);
    if (anon) f |= MAP_ANON;
    if (lflags & 0x20000) f |= MAP_STACK;
    void *p = mmap(a, n, prot, f, fd, off);
    if (p == MAP_FAILED) lx_errno_slot = bsd2lx_errno(errno), log_fail("mmap", lx_errno_slot);
    return p;
}
LX int lx_munmap(void *a, size_t n) {
    pthread_mutex_lock(&aot_res_lock);
    AotRes *r = res_find((uintptr_t)a);
    if (r) {
        size_t u0, u1; units_in(r, (uintptr_t)a, n, &u0, &u1);
        for (size_t u = u0; u < u1; u++) unit_drop(r, u, 0);
        sceKernelMunmap(a, n);   // the virtual range itself
        uintptr_t lo = (uintptr_t)a, hi = lo + n, end = r->base + r->size;
        if (lo <= r->base && hi >= end) { free(r->phys); free(r->prot); r->size = 0; }
        else if (lo <= r->base) {   // the head: the reservation starts later
            size_t k = (hi - r->base) / AOT_UNIT, units = r->size / AOT_UNIT;
            memmove(r->phys, r->phys + k, (units - k) * sizeof *r->phys), memmove(r->prot, r->prot + k, units - k);
            r->base += k * AOT_UNIT, r->size -= k * AOT_UNIT;
        } else if (hi >= end) r->size = (lo - r->base + AOT_UNIT - 1) & ~(AOT_UNIT - 1);   // the tail
        pthread_mutex_unlock(&aot_res_lock);
        return 0;
    }
    pthread_mutex_unlock(&aot_res_lock);
    RET(munmap(a, n));
}
LX int lx_mprotect(void *a, size_t n, int prot) {
    pthread_mutex_lock(&aot_res_lock);
    AotRes *r = res_find((uintptr_t)a);
    if (r) {
        // every unit the range touches: a commit of a part of a unit commits the unit
        uintptr_t lo = (uintptr_t)a, hi = lo + n;
        size_t u0 = (lo - r->base) / AOT_UNIT, u1 = (hi - r->base + AOT_UNIT - 1) / AOT_UNIT;
        if (u1 > r->size / AOT_UNIT) u1 = r->size / AOT_UNIT;
        int bad = 0;
        for (size_t u = u0; u < u1; u++) {
            if (prot == 0 && r->phys[u] < 0) continue;
            bad |= unit_commit(r, u, prot);
        }
        pthread_mutex_unlock(&aot_res_lock);
        if (bad) { TR("mprotect commit %p %#zx failed\n", a, n); SETERR(12, -1); }
        return 0;
    }
    pthread_mutex_unlock(&aot_res_lock);
    RET(mprotect(a, n, prot));
}
LX int lx_madvise(void *a, size_t n, int adv) {
    pthread_mutex_lock(&aot_res_lock);
    AotRes *r = res_find((uintptr_t)a);
    pthread_mutex_unlock(&aot_res_lock);
    if (r) return 0;   // a hint: the GC's "reset" pages keep their memory
    if (adv == 4) RET(madvise(a, n, MADV_DONTNEED));
    if (adv == 8) RET(madvise(a, n, MADV_FREE));
    return 0;   // DONTDUMP, HUGEPAGE and the rest: no-ops here
}
LX int lx_mlock(const void *a, size_t n) { (void)a; (void)n; return 0; }
LX int lx_munlock(const void *a, size_t n) { (void)a; (void)n; return 0; }
LX int lx_msync(void *a, size_t n, int f) { (void)a; (void)n; (void)f; return 0; }

// ---- system information -----------------------------------------------------------------------------------------------
LX long lx_sysconf(int name) {
    TR("sysconf %d\n", name);
    switch (name) {
    case 0: return 262144;                     // ARG_MAX
    case 2: return 100;                        // CLK_TCK
    case 4: return 1024;                       // OPEN_MAX
    case 30: return sysconf(_SC_PAGESIZE);     // PAGESIZE
    case 83: return sysconf(_SC_NPROCESSORS_CONF);
    case 84: return sysconf(_SC_NPROCESSORS_ONLN);
    case 85: { long p = sysconf(_SC_PHYS_PAGES); return p > 0 ? p : (8l << 30) / sysconf(_SC_PAGESIZE); }
    case 86: { long p = sysconf(_SC_PHYS_PAGES); return (p > 0 ? p : (8l << 30) / sysconf(_SC_PAGESIZE)) / 2; }
    case 188: return 32 << 10; case 189: return 8; case 190: return 64;     // L1D size, assoc, line
    case 191: return 512 << 10; case 192: return 8; case 193: return 64;    // L2
    case 194: return 4 << 20; case 195: return 16; case 196: return 64;     // L3 (one CCX)
    default: SETERR(LX_EINVAL, -1);
    }
}
LX long lx_pathconf(const char *p, int name) { (void)p; return name == 4 ? 4096 : name == 3 ? 255 : -1; }
LX unsigned long lx_getauxval(unsigned long type) {
    TR("getauxval %lu\n", type); return type == 6 ? (unsigned long)sysconf(_SC_PAGESIZE) : 0; }
struct lx_sysinfo { long uptime; unsigned long loads[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
                    unsigned short procs, pad; unsigned long totalhigh, freehigh; unsigned mem_unit; char f[4]; };
LX int lx_sysinfo(struct lx_sysinfo *s) {
    memset(s, 0, sizeof *s);
    s->totalram = (unsigned long)lx_sysconf(85) * (unsigned long)sysconf(_SC_PAGESIZE);
    s->freeram = s->totalram / 2, s->procs = 1, s->mem_unit = 1;
    return 0;
}
struct lx_utsname { char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65]; };
LX int lx_uname(struct lx_utsname *u) {
    memset(u, 0, sizeof *u);
    strcpy(u->sysname, "Linux"), strcpy(u->nodename, "ps5"), strcpy(u->release, "5.15.0"), strcpy(u->version, "#1");
    strcpy(u->machine, "x86_64");
    return 0;
}
static int lx2bsd_rlim(int r) { return r == 7 ? RLIMIT_NOFILE : r == 9 ? RLIMIT_AS : r == 6 ? RLIMIT_NPROC : r == 8 ? RLIMIT_MEMLOCK : r; }
LX int lx_getrlimit64(int r, struct rlimit *l) {
    TR("getrlimit %d\n", r); RET(getrlimit(lx2bsd_rlim(r), l)); }
LX int lx_setrlimit64(int r, const struct rlimit *l) { (void)r; (void)l; return 0; }
LX int lx_getpriority(int w, int who) { (void)w; (void)who; return 0; }
LX int lx_setpriority(int w, int who, int p) { (void)w; (void)who; (void)p; return 0; }
LX int lx_prctl(int o, ...) { (void)o; return 0; }
LX long lx_syscall(long n, ...) {
    TR("syscall %ld\n", n);
    if (n == 186) return (long)pthread_getthreadid_np();   // SYS_gettid
    SETERR(LX_ENOSYS, -1);
}
LX int lx_sched_getcpu(void) { return 0; }
LX int lx_sched_getaffinity(int pid, size_t sz, void *set) {
    TR("sched_getaffinity %zu\n", sz);
    (void)pid;
    memset(set, 0, sz);
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    for (long i = 0; i < n && (size_t)i < sz * 8; i++) ((uint8_t *)set)[i / 8] |= (uint8_t)(1u << (i % 8));
    return 0;
}
LX int lx_sched_setaffinity(int pid, size_t sz, const void *set) { (void)pid; (void)sz; (void)set; return 0; }
LX int lx___sched_cpucount(size_t sz, const void *set) {
    int c = 0;
    for (size_t i = 0; i < sz; i++) c += __builtin_popcount(((const uint8_t *)set)[i]);
    return c;
}
LX void *lx___sched_cpualloc(size_t n) { return calloc(1, (n + 63) / 64 * 8); }
LX void lx___sched_cpufree(void *p) { free(p); }

// ---- dynamic linking: one module, the eboot ---------------------------------------------------------------------------
typedef struct { uint32_t p_type, p_flags; uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align; } lx_phdr;
struct lx_dl_phdr_info { uint64_t dlpi_addr; const char *dlpi_name; const lx_phdr *dlpi_phdr; uint16_t dlpi_phnum;
                         unsigned long long adds, subs; size_t tls_modid; void *tls_data; };
extern char __aot_image_base[] __attribute__((weak));
extern char __eh_frame_hdr_start[], __eh_frame_hdr_end[], __aot_text_end[] __attribute__((weak));
static uintptr_t image_base(void) { return (uintptr_t)__aot_image_base; }
LX int lx_dl_iterate_phdr(int (*cb)(struct lx_dl_phdr_info *, size_t, void *), void *data) {
    TR("dl_iterate_phdr base %p text_end %p ehh %p\n", (void *)image_base(), (void *)__aot_text_end, (void *)__eh_frame_hdr_start);
    static lx_phdr ph[2];
    uintptr_t base = image_base();
    ph[0] = (lx_phdr){ .p_type = 1 /* PT_LOAD */, .p_flags = 5, .p_vaddr = 0, .p_memsz = (uintptr_t)__aot_text_end - base,
                       .p_filesz = (uintptr_t)__aot_text_end - base };
    ph[1] = (lx_phdr){ .p_type = 0x6474e550 /* PT_GNU_EH_FRAME */, .p_flags = 4, .p_vaddr = (uintptr_t)__eh_frame_hdr_start - base,
                       .p_memsz = (uintptr_t)(__eh_frame_hdr_end - __eh_frame_hdr_start),
                       .p_filesz = (uintptr_t)(__eh_frame_hdr_end - __eh_frame_hdr_start) };
    struct lx_dl_phdr_info info = { .dlpi_addr = base, .dlpi_name = "", .dlpi_phdr = ph, .dlpi_phnum = 2, .adds = 1 };
    return cb(&info, sizeof info, data);
}
typedef struct { const char *dli_fname; void *dli_fbase; const char *dli_sname; void *dli_saddr; } lx_Dl_info;
LX int lx_dladdr(const void *a, lx_Dl_info *i) {
    TR("dladdr %p\n", a);
    (void)a;
    i->dli_fname = "/app0/eboot.bin", i->dli_fbase = (void *)image_base(), i->dli_sname = NULL, i->dli_saddr = NULL;
    return 1;
}
LX void *lx_dlopen(const char *f, int m) {
    TR("dlopen %s\n", f ? f : "(null)"); (void)f; (void)m; return NULL; }
LX void *lx_dlsym(void *h, const char *s) {
    TR("dlsym %s\n", s); (void)h; (void)s; return NULL; }
LX int lx_dlclose(void *h) { (void)h; return 0; }

// ---- files ------------------------------------------------------------------------------------------------------------
static int lx2bsd_oflags(int l) {
    int b = l & 3;
    if (l & 0x40) b |= O_CREAT;
    if (l & 0x80) b |= O_EXCL;
    if (l & 0x100) b |= O_NOCTTY;
    if (l & 0x200) b |= O_TRUNC;
    if (l & 0x400) b |= O_APPEND;
    if (l & 0x800) b |= O_NONBLOCK;
    if (l & 0x10000) b |= O_DIRECTORY;
    if (l & 0x20000) b |= O_NOFOLLOW;
    if (l & 0x80000) b |= O_CLOEXEC;
    if (l & 0x101000) b |= O_SYNC;
    return b;
}
static int bsd2lx_oflags(int b) {
    int l = b & 3;
    if (b & O_APPEND) l |= 0x400;
    if (b & O_NONBLOCK) l |= 0x800;
    return l;
}
LX int lx_open64(const char *p, int fl, ...) {
    TR("open %s %#x\n", p, fl);
    int mode = 0;
    if (fl & 0x40) { va_list ap; va_start(ap, fl); mode = va_arg(ap, int); va_end(ap); }
    RET(open(p, lx2bsd_oflags(fl), mode));
}
struct lx_stat {
    uint64_t st_dev, st_ino, st_nlink; uint32_t st_mode, st_uid, st_gid, pad0; uint64_t st_rdev; int64_t st_size, st_blksize, st_blocks;
    struct timespec st_atim, st_mtim, st_ctim; int64_t reserved[3];
};
static void bsd2lx_stat(const struct stat *b, struct lx_stat *l) {
    memset(l, 0, sizeof *l);
    l->st_dev = b->st_dev, l->st_ino = b->st_ino, l->st_nlink = b->st_nlink, l->st_mode = b->st_mode, l->st_uid = b->st_uid;
    l->st_gid = b->st_gid, l->st_rdev = b->st_rdev, l->st_size = b->st_size, l->st_blksize = b->st_blksize;
    l->st_blocks = b->st_blocks, l->st_atim = b->st_atim, l->st_mtim = b->st_mtim, l->st_ctim = b->st_ctim;
}
LX int lx___xstat64(int v, const char *p, struct lx_stat *l) { (void)v; struct stat b; if (stat(p, &b)) FAIL(-1); bsd2lx_stat(&b, l); return 0; }
LX int lx___lxstat64(int v, const char *p, struct lx_stat *l) { (void)v; struct stat b; if (lstat(p, &b)) FAIL(-1); bsd2lx_stat(&b, l); return 0; }
LX int lx___fxstat64(int v, int fd, struct lx_stat *l) { (void)v; struct stat b; if (fstat(fd, &b)) FAIL(-1); bsd2lx_stat(&b, l); return 0; }
LX int lx_statfs64(const char *p, void *s) { (void)p; (void)s; SETERR(LX_ENOSYS, -1); }
LX int lx_fstatfs64(int fd, void *s) { (void)fd; (void)s; SETERR(LX_ENOSYS, -1); }
struct lx_dirent64 { uint64_t d_ino; int64_t d_off; uint16_t d_reclen; uint8_t d_type; char d_name[256]; };
LX void *lx_opendir(const char *p) { DIR *d = opendir(p); if (!d) lx_errno_slot = bsd2lx_errno(errno); return d; }
LX int lx_closedir(void *d) { RET(closedir((DIR *)d)); }
LX struct lx_dirent64 *lx_readdir64(void *d) {
    static _Thread_local struct lx_dirent64 out;
    errno = 0;
    struct dirent *e = readdir((DIR *)d);
    if (!e) { if (errno) lx_errno_slot = bsd2lx_errno(errno); return NULL; }
    out.d_ino = e->d_fileno, out.d_off = 0, out.d_reclen = sizeof out, out.d_type = e->d_type;
    snprintf(out.d_name, sizeof out.d_name, "%s", e->d_name);
    return &out;
}
LX int lx_close(int fd) { RET(close(fd)); }
LX long lx_read(int fd, void *b, size_t n) { RET(read(fd, b, n)); }
LX long lx_write(int fd, const void *b, size_t n) {
    if (fd == 1 || fd == 2) { aot_log("%.*s", (int)(n < 480 ? n : 480), (const char *)b); return (long)n; }   // to the klog, as stderr
    RET(write(fd, b, n));
}
LX long lx_pread64(int fd, void *b, size_t n, off_t o) { RET(pread(fd, b, n, o)); }
LX long lx_pwrite64(int fd, const void *b, size_t n, off_t o) { RET(pwrite(fd, b, n, o)); }
LX long lx_preadv64(int fd, const struct iovec *v, int c, off_t o) {
    long t = 0;
    for (int i = 0; i < c; i++) { long r = pread(fd, v[i].iov_base, v[i].iov_len, o + t); if (r < 0) FAIL(-1); t += r; if ((size_t)r < v[i].iov_len) break; }
    return t;
}
LX long lx_pwritev64(int fd, const struct iovec *v, int c, off_t o) {
    long t = 0;
    for (int i = 0; i < c; i++) { long r = pwrite(fd, v[i].iov_base, v[i].iov_len, o + t); if (r < 0) FAIL(-1); t += r; if ((size_t)r < v[i].iov_len) break; }
    return t;
}
LX long lx_lseek64(int fd, off_t o, int w) { RET(lseek(fd, o, w)); }
LX int lx_ftruncate64(int fd, off_t n) { RET(ftruncate(fd, n)); }
LX int lx_fsync(int fd) { RET(fsync(fd)); }
LX void lx_sync(void) {}
LX int lx_fallocate64(int fd, int m, off_t o, off_t n) { (void)fd; (void)m; (void)o; (void)n; SETERR(LX_EOPNOTSUPP, -1); }
LX int lx_posix_fadvise64(int fd, off_t o, off_t n, int a) { (void)fd; (void)o; (void)n; (void)a; return 0; }
LX long lx_sendfile64(int o, int i, off_t *off, size_t n) { (void)o; (void)i; (void)off; (void)n; SETERR(LX_ENOSYS, -1); }
LX int lx_flock(int fd, int op) { RET(flock(fd, op)); }
LX int lx_fcntl(int fd, int cmd, ...) {
    va_list ap; va_start(ap, cmd); long arg = va_arg(ap, long); va_end(ap);
    switch (cmd) {
    case 0: RET(fcntl(fd, F_DUPFD, (int)arg));
    case 1030: RET(fcntl(fd, F_DUPFD_CLOEXEC, (int)arg));
    case 1: RET(fcntl(fd, F_GETFD));
    case 2: RET(fcntl(fd, F_SETFD, (int)arg));
    case 3: { int r = fcntl(fd, F_GETFL); if (r < 0) FAIL(-1); return bsd2lx_oflags(r); }
    case 4: RET(fcntl(fd, F_SETFL, lx2bsd_oflags((int)arg) & (O_APPEND | O_NONBLOCK)));
    default: SETERR(LX_EINVAL, -1);
    }
}
LX int lx_ioctl(int fd, unsigned long r, ...) { (void)fd; (void)r; SETERR(LX_ENOTTY, -1); }
LX int lx_isatty(int fd) { (void)fd; lx_errno_slot = LX_ENOTTY; return 0; }
LX int lx_tcgetattr(int fd, void *t) { (void)fd; (void)t; SETERR(LX_ENOTTY, -1); }
LX int lx_tcsetattr(int fd, int a, const void *t) { (void)fd; (void)a; (void)t; SETERR(LX_ENOTTY, -1); }
LX int lx_poll(struct pollfd *f, nfds_t n, int t) { RET(poll(f, n, t)); }
LX int lx_pipe(int f[2]) { RET(pipe(f)); }
LX int lx_pipe2(int f[2], int fl) {
    if (pipe(f)) FAIL(-1);
    if (fl & 0x80000) fcntl(f[0], F_SETFD, FD_CLOEXEC), fcntl(f[1], F_SETFD, FD_CLOEXEC);
    if (fl & 0x800) fcntl(f[0], F_SETFL, O_NONBLOCK), fcntl(f[1], F_SETFL, O_NONBLOCK);
    return 0;
}
LX int lx_dup2(int a, int b) { RET(dup2(a, b)); }
LX int lx_access(const char *p, int m) { RET(access(p, m)); }
LX int lx_chmod(const char *p, mode_t m) { RET(chmod(p, m)); }
LX int lx_fchmod(int fd, mode_t m) { RET(fchmod(fd, m)); }
LX int lx_chdir(const char *p) { RET(chdir(p)); }
LX char *lx_getcwd(char *b, size_t n) { char *r = getcwd(b, n); if (!r) lx_errno_slot = bsd2lx_errno(errno); return r; }
LX int lx_mkdir(const char *p, mode_t m) { RET(mkdir(p, m)); }
LX int lx_rmdir(const char *p) { RET(rmdir(p)); }
LX int lx_unlink(const char *p) { RET(unlink(p)); }
LX int lx_rename(const char *a, const char *b) { RET(rename(a, b)); }
LX int lx_link(const char *a, const char *b) { (void)a; (void)b; SETERR(LX_EPERM, -1); }
LX int lx_symlink(const char *a, const char *b) { (void)a; (void)b; SETERR(LX_EPERM, -1); }
LX long lx_readlink(const char *p, char *b, size_t n) { (void)p; (void)b; (void)n; SETERR(LX_EINVAL, -1); }
LX char *lx_realpath(const char *p, char *out) {
    if (!out) out = malloc(1024);
    if (!out) return NULL;
    snprintf(out, 1024, "%s", p);   // the paths the translator uses are absolute already
    return out;
}
LX int lx_futimens(int fd, const struct timespec t[2]) { (void)fd; (void)t; return 0; }
LX int lx_utimensat(int d, const char *p, const struct timespec t[2], int f) { (void)d; (void)p; (void)t; (void)f; return 0; }
LX int lx_mkfifo(const char *p, mode_t m) { (void)p; (void)m; SETERR(LX_EPERM, -1); }
LX int lx___xmknod(int v, const char *p, mode_t m, void *d) { (void)v; (void)p; (void)m; (void)d; SETERR(LX_EPERM, -1); }
LX char *lx_mkdtemp(char *t) {
    size_t n = strlen(t);
    if (n < 6) SETERR(LX_EINVAL, NULL);
    for (int tries = 0; tries < 100; tries++) {
        for (size_t i = n - 6; i < n; i++) t[i] = "abcdefghijklmnopqrstuvwxyz0123456789"[arc4random_uniform(36)];
        if (!mkdir(t, 0700)) return t;
        if (errno != EEXIST) break;
    }
    lx_errno_slot = bsd2lx_errno(errno);
    return NULL;
}
LX int lx_mkstemps64(char *t, int suffix) {
    size_t n = strlen(t);
    if (n < 6 + (size_t)suffix) SETERR(LX_EINVAL, -1);
    for (int tries = 0; tries < 100; tries++) {
        for (size_t i = n - 6 - suffix; i < n - suffix; i++) t[i] = "abcdefghijklmnopqrstuvwxyz0123456789"[arc4random_uniform(36)];
        int fd = open(t, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) return fd;
        if (errno != EEXIST) break;
    }
    FAIL(-1);
}
LX FILE *lx_fopen64(const char *p, const char *m) {
    TR("fopen %s\n", p); FILE *f = fopen(p, m); if (!f) lx_errno_slot = bsd2lx_errno(errno); return f; }
LX ssize_t lx___getdelim(char **l, size_t *n, int d, FILE *f) { return getdelim(l, n, d, f); }
LX int lx___isoc99_fscanf(FILE *f, const char *fmt, ...) { va_list ap; va_start(ap, fmt); int r = vfscanf(f, fmt, ap); va_end(ap); return r; }

// ---- users, processes, IPC: not used by the translator ----------------------------------------------------------------
LX int lx_getpwuid_r(unsigned u, void *pw, char *b, size_t n, void **res) { (void)u; (void)pw; (void)b; (void)n; *res = NULL; return LX_ENOENT; }
LX int lx_getpwnam_r(const char *s, void *pw, char *b, size_t n, void **res) { (void)s; (void)pw; (void)b; (void)n; *res = NULL; return LX_ENOENT; }
LX int lx_getgrgid_r(unsigned g, void *gr, char *b, size_t n, void **res) { (void)g; (void)gr; (void)b; (void)n; *res = NULL; return LX_ENOENT; }
LX int lx_getgrouplist(const char *u, unsigned g, unsigned *gs, int *n) { (void)u; if (*n < 1) { *n = 1; return -1; } gs[0] = g; *n = 1; return 1; }
LX int lx_getgroups(int n, unsigned *g) { (void)n; (void)g; return 0; }
LX int lx_setuid(unsigned u) { (void)u; SETERR(LX_EPERM, -1); }
LX int lx_seteuid(unsigned u) { (void)u; SETERR(LX_EPERM, -1); }
LX int lx_setgid(unsigned g) { (void)g; SETERR(LX_EPERM, -1); }
LX int lx_setgroups(size_t n, const unsigned *g) { (void)n; (void)g; SETERR(LX_EPERM, -1); }
LX int lx_fork(void) { SETERR(LX_ENOSYS, -1); }
LX int lx_vfork(void) { SETERR(LX_ENOSYS, -1); }
LX int lx_execv(const char *p, char *const a[]) { (void)p; (void)a; SETERR(LX_ENOSYS, -1); }
LX int lx_execve(const char *p, char *const a[], char *const e[]) { (void)p; (void)a; (void)e; SETERR(LX_ENOSYS, -1); }
LX int lx_waitpid(int p, int *s, int o) { (void)p; (void)s; (void)o; SETERR(10 /* ECHILD */, -1); }
LX int lx_waitid(int t, unsigned id, void *i, int o) { (void)t; (void)id; (void)i; (void)o; SETERR(10, -1); }
LX int lx_inotify_init1(int f) { (void)f; SETERR(LX_ENOSYS, -1); }
LX int lx_inotify_add_watch(int fd, const char *p, uint32_t m) { (void)fd; (void)p; (void)m; SETERR(LX_ENOSYS, -1); }
LX int lx_inotify_rm_watch(int fd, int w) { (void)fd; (void)w; SETERR(LX_ENOSYS, -1); }
LX int lx_shm_open(const char *n, int f, mode_t m) { (void)n; (void)f; (void)m; SETERR(LX_ENOSYS, -1); }
LX int lx_shm_unlink(const char *n) { (void)n; SETERR(LX_ENOSYS, -1); }
LX int lx_getsockopt(int s, int l, int o, void *v, void *n) { (void)s; (void)l; (void)o; (void)v; (void)n; SETERR(88, -1); }

// ---- OpenSSL interop the managed code references (random numbers only) ------------------------------------------------
int CryptoNative_EnsureOpenSslInitialized(void) { return 0; }
int CryptoNative_GetRandomBytes(uint8_t *b, int n) { arc4random_buf(b, (size_t)n); return 1; }
unsigned long CryptoNative_ErrGetExceptionError(int32_t *is_alloc_failure) { if (is_alloc_failure) *is_alloc_failure = 0; return 0; }
void CryptoNative_ErrErrorStringN(unsigned long e, char *b, int n) { (void)e; if (n > 0) snprintf(b, (size_t)n, "no OpenSSL on the PS5"); }
int CryptoNative_GetMaxMdSize(void) { return 64; }
#endif
