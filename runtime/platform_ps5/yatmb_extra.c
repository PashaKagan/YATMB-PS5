// Platform calls YATMB's runtime has and Pit Stop's PS5 layer does not.
#include "platform.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

uint32_t plat_cpu_usable(void) { return plat_cpu_count(); }

void plat_event_reset(PlatEvent *e) {
    plat_mutex_lock(&e->m);
    e->set = 0;
    plat_mutex_unlock(&e->m);
}

int plat_file_replace_nosync(const char *from, const char *to) { return rename(from, to) == 0; }

int plat_file_write_cache(const char *path, const void *data, size_t n) {
    char tmp[PLAT_PATH_MAX + 48];
    int len = snprintf(tmp, sizeof tmp, "%s.%u.%u.tmp", path, plat_process_id(), plat_thread_id());
    if (len < 0 || len >= (int)sizeof tmp) return 0;
    if (!plat_file_write(tmp, data, n)) { unlink(tmp); return 0; }
    if (rename(tmp, path) != 0) { unlink(tmp); return 0; }
    return 1;
}

int plat_file_flush(const char *path) {
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    int ok = fsync(fd) == 0;
    close(fd);
    return ok;
}

int plat_file_truncate(const char *path, uint64_t size) { return truncate(path, (off_t)size) == 0; }

void plat_commit_info(double *proc_mb, double *used_mb, double *limit_mb) {
    if (proc_mb) *proc_mb = -1;
    if (used_mb) *used_mb = -1;
    if (limit_mb) *limit_mb = -1;
}

// A PS5 title cannot start other programs: the shader translator child (ns2_xlate) runs in-process or not at all.
PlatChild *plat_child_start(const char *exe, const char *arg, uint32_t *err) {
    (void)exe; (void)arg;
    if (err) *err = ENOSYS;
    return NULL;
}
void plat_child_stop(PlatChild *c) { (void)c; }
int plat_child_write(PlatChild *c, const void *data, size_t n) { (void)c; (void)data; (void)n; return 0; }
long plat_child_read(PlatChild *c, void *buf, size_t cap) { (void)c; (void)buf; (void)cap; return -1; }
