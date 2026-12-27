// Names Pit Stop's PS5 layer calls into its own runtime, answered for YATMB's; codec entry points the PS5 build has no
// library for yet (dav1d, libvpx's VP8): the movies that need them are skipped.
#include "platform.h"
#include <stddef.h>
#include <stdint.h>

void cfg_save_drain(void) {}
void gfx_window_system_hold(int out) { (void)out; }
int vk_lifecycle_quiesce(uint64_t timeout_ns) { (void)timeout_ns; return 1; }
void vk_lifecycle_resume(void) {}
void rt_log_flush(void) {}
void pgo_exit(void) {}
void mkw_trophies_shutdown(void) {}
int race_scene_on(void) { return 0; }

const void *plat_file_map(PlatFile *f) { (void)f; return NULL; }   // RomFS then uses positional reads

int sceSystemServiceLoadExec(const char *path, const char *const *argv);
_Noreturn void plat_reexec(void) {
    plat_exit(3);   // a title cannot start itself again; memory.c only asks when the address space was taken
}

// ---- dav1d (AV1 movies): not built for the PS5 yet; dav1d_open fails, so ov_codec.c reports no decoder.
typedef struct Dav1dSettings Dav1dSettings;
int dav1d_open(void **c, const Dav1dSettings *s) { (void)c; (void)s; return -38; }
void dav1d_close(void **c) { (void)c; }
void dav1d_default_settings(Dav1dSettings *s) { (void)s; }
uint8_t *dav1d_data_create(void *data, size_t sz) { (void)data; (void)sz; return NULL; }
void dav1d_data_unref(void *data) { (void)data; }
int dav1d_send_data(void *c, void *in) { (void)c; (void)in; return -38; }
int dav1d_get_picture(void *c, void *out) { (void)c; (void)out; return -38; }
void dav1d_picture_unref(void *p) { (void)p; }
void *vpx_codec_vp8_dx(void) { return 0; }
