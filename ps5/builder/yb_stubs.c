// libc functions LLVM refers to that a PS5 title's libc lacks; none is on the builder's path.
#include <errno.h>
#include <stddef.h>
#include <string.h>
int getpwnam_r(const char *n, void *pw, char *b, size_t s, void **r) { (void)n; (void)pw; (void)b; (void)s; *r = NULL; return ENOENT; }
int posix_madvise(void *a, size_t n, int adv) { (void)a; (void)n; (void)adv; return 0; }
int mallctl(const char *n, void *o, size_t *ol, void *nw, size_t nl) { (void)n; (void)o; (void)ol; (void)nw; (void)nl; return ENOENT; }
char *strsignal(int s) { (void)s; return (char *)"signal"; }
