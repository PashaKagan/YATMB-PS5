// What st-recomp's Rust standard library (FreeBSD target, built with the FreeBSD 11 libc ABI: ps5/build_recomp_ps5.py)
// asks of libc that a PS5 title's libc does not have. None of it is on the builder's path (no processes, sockets,
// users or terminals); the calls fail cleanly. The FreeBSD 11 versioned names (stat@FBSD_1.0 and the like) are renamed
// to the plain ones by the build script: the console's libc is that ABI.
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

#define NOSYS(ret) do { errno = ENOSYS; return (ret); } while (0)
int accept4(int s, void *a, void *l, int f) { (void)s; (void)a; (void)l; (void)f; NOSYS(-1); }
int getpeereid(int s, unsigned *u, unsigned *g) { (void)s; (void)u; (void)g; NOSYS(-1); }
int killpg(int p, int s) { (void)p; (void)s; NOSYS(-1); }
int mkfifo(const char *p, unsigned m) { (void)p; (void)m; NOSYS(-1); }
int setgid(unsigned g) { (void)g; errno = EPERM; return -1; }
int isatty(int fd) { (void)fd; errno = ENOTTY; return 0; }
int posix_spawn_file_actions_addchdir(void *a, const char *p) { (void)a; (void)p; return ENOSYS; }
int posix_spawn_file_actions_addchdir_np(void *a, const char *p) { (void)a; (void)p; return ENOSYS; }
int pthread_setname_np(void *t, const char *n) { (void)t; (void)n; return 0; }
int getaddrinfo(const char *n, const char *s, const void *h, void **r) { (void)n; (void)s; (void)h; *r = NULL; return 4; /* EAI_FAIL */ }
void freeaddrinfo(void *r) { (void)r; }
const char *gai_strerror(int e) { (void)e; return "no name resolution in the builder"; }
int dl_iterate_phdr(int (*cb)(void *, size_t, void *), void *d) { (void)cb; (void)d; return 0; }   // backtraces only
int pipe2(int f[2], int fl) { (void)fl; return pipe(f); }
