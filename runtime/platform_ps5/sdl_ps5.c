// The part of SDL3 YATMB's runtime uses, on the PS5: one full-screen "window" on RADV's VideoOut display, DualSense pads
// through libScePad (up to 4, one per signed-in user), and audio streams mixed into one AudioOut port. Lets input.c,
// dualsense.c, audout.c, audio_mixer.c, gfx_window_sdl.c and input_sdl.c build unchanged.
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <SDL3/SDL_hidapi.h>

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

extern void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

int sceUserServiceInitialize(const void *params);
int sceUserServiceGetInitialUser(int32_t *user_id);
typedef struct { int32_t user_id[4]; } UserList;
int sceUserServiceGetLoginUserIdList(UserList *list);
int scePadInit(void);
int scePadOpen(int32_t user_id, int32_t port_type, int32_t index, const void *params);
int scePadGetHandle(int32_t user_id, int32_t port_type, int32_t index);
int scePadReadState(int32_t handle, void *data);
int scePadClose(int32_t handle);
int scePadSetVibration(int32_t handle, const void *vibration);
int scePadSetLightBar(int32_t handle, const void *color);
int scePadSetMotionSensorState(int32_t handle, bool enable);
int sceAudioOutInit(void);
int sceAudioOutOpen(int32_t user_id, int32_t type, int32_t index, uint32_t len, uint32_t freq, uint32_t param);
int sceAudioOutOutput(int32_t port, const void *ptr);
int sceAudioOutClose(int32_t port);
int sceKernelUsleep(uint32_t usec);

// ---------------------------------------------------------------- general
static char g_err[128] = "";
static void set_err(const char *e) { strncpy(g_err, e, sizeof g_err - 1); }
const char *SDL_GetError(void) { return g_err; }
bool SDL_Init(SDL_InitFlags flags) { (void)flags; return true; }
bool SDL_InitSubSystem(SDL_InitFlags flags) { (void)flags; return true; }
void SDL_QuitSubSystem(SDL_InitFlags flags) { (void)flags; }
bool SDL_SetHint(const char *name, const char *value) { (void)name; (void)value; return true; }
void SDL_SetEventEnabled(Uint32 type, bool enabled) { (void)type; (void)enabled; }
void SDL_free(void *mem) { free(mem); }
int SDL_strcasecmp(const char *a, const char *b) { return strcasecmp(a ? a : "", b ? b : ""); }
int SDL_GetVersion(void) { return SDL_VERSION; }
bool SDL_GetBooleanProperty(SDL_PropertiesID props, const char *name, bool def) { (void)props; (void)name; return def; }

// ---------------------------------------------------------------- events (only what the window thread pushes itself)
enum { EVQ = 64 };
static SDL_Event g_evq[EVQ];
static int g_evh, g_evt;
static pthread_mutex_t g_evm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_evc = PTHREAD_COND_INITIALIZER;
static Uint32 g_user_next = SDL_EVENT_USER;

Uint32 SDL_RegisterEvents(int n) { Uint32 b = g_user_next; g_user_next += (Uint32)n; return b; }

bool SDL_PushEvent(SDL_Event *e) {
    pthread_mutex_lock(&g_evm);
    int next = (g_evt + 1) % EVQ;
    bool ok = next != g_evh;
    if (ok) { g_evq[g_evt] = *e; g_evt = next; pthread_cond_signal(&g_evc); }
    pthread_mutex_unlock(&g_evm);
    return ok;
}

bool SDL_WaitEventTimeout(SDL_Event *e, Sint32 ms) {
    pthread_mutex_lock(&g_evm);
    if (g_evh == g_evt && ms != 0) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        if (ms < 0) ms = 1000;
        t.tv_sec += ms / 1000;
        t.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
        pthread_cond_timedwait(&g_evc, &g_evm, &t);
    }
    bool got = g_evh != g_evt;
    if (got) { if (e) *e = g_evq[g_evh]; g_evh = (g_evh + 1) % EVQ; }
    pthread_mutex_unlock(&g_evm);
    return got;
}

// ---------------------------------------------------------------- video: the TV through VideoOut
extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
void ps5_volk_init(void);

struct SDL_Window { int w, h; float hz; };
static struct SDL_Window g_window = {1920, 1080, 60.0f};
static SDL_DisplayMode g_mode;

bool SDL_Vulkan_LoadLibrary(const char *path) { (void)path; ps5_volk_init(); return true; }
const char *SDL_GetCurrentVideoDriver(void) { return "ps5-videoout"; }
SDL_Window *SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags) {
    (void)title; (void)w; (void)h; (void)flags;
    return &g_window;
}
SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *w) {
    (void)w;
    return SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_MOUSE_FOCUS;
}
SDL_WindowID SDL_GetWindowID(SDL_Window *w) { (void)w; return 1; }
SDL_DisplayID SDL_GetPrimaryDisplay(void) { return 1; }
SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *w) { (void)w; return 1; }
const SDL_DisplayMode *SDL_GetCurrentDisplayMode(SDL_DisplayID id) {
    (void)id;
    g_mode = (SDL_DisplayMode){.displayID = 1, .format = SDL_PIXELFORMAT_XRGB8888, .w = g_window.w, .h = g_window.h,
                               .pixel_density = 1.0f, .refresh_rate = g_window.hz};
    return &g_mode;
}
float SDL_GetWindowDisplayScale(SDL_Window *w) { (void)w; return 1.0f; }
float SDL_GetWindowPixelDensity(SDL_Window *w) { (void)w; return 1.0f; }
bool SDL_GetWindowSizeInPixels(SDL_Window *w, int *pw, int *ph) {
    (void)w;
    if (pw) *pw = g_window.w;
    if (ph) *ph = g_window.h;
    return true;
}
bool SDL_SetWindowFullscreen(SDL_Window *w, bool on) { (void)w; (void)on; return true; }
bool SDL_SetWindowSize(SDL_Window *w, int x, int y) { (void)w; (void)x; (void)y; return true; }
bool SDL_SyncWindow(SDL_Window *w) { (void)w; return true; }
bool SDL_SetWindowRelativeMouseMode(SDL_Window *w, bool on) { (void)w; (void)on; return true; }
SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode sc, SDL_Keymod mod, bool key_event) {
    (void)sc; (void)mod; (void)key_event;
    return SDLK_UNKNOWN;
}

char const *const *SDL_Vulkan_GetInstanceExtensions(Uint32 *count) {
    static const char *const ext[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    if (count) *count = 2;
    return ext;
}

bool SDL_Vulkan_GetPresentationSupport(VkInstance inst, VkPhysicalDevice pd, Uint32 family) {
    (void)inst; (void)pd; (void)family;
    return true;   // RADV's VideoOut presents from the graphics queue
}

static uint64_t mode_score(VkDisplayModeParametersKHR m) {
    uint64_t w = m.visibleRegion.width, h = m.visibleRegion.height, hz = m.refreshRate;
    uint64_t dw = w < 1920 ? 1920 - w : w - 1920, dh = h < 1080 ? 1080 - h : h - 1080;
    uint64_t dr = hz < 60000 ? 60000 - hz : hz - 60000;
    return (dw + dh) * 1000000 + dr;
}

bool SDL_Vulkan_CreateSurface(SDL_Window *window, VkInstance inst, const struct VkAllocationCallbacks *alloc,
                              VkSurfaceKHR *surface) {
    (void)window;
    VkPhysicalDevice pd;
    uint32_t n = 1;
    if (vkEnumeratePhysicalDevices(inst, &n, &pd) < 0 || !n) { set_err("no GPU"); return false; }
    uint32_t nd = 0, npl = 0;
    vkGetPhysicalDeviceDisplayPropertiesKHR(pd, &nd, NULL);
    vkGetPhysicalDeviceDisplayPlanePropertiesKHR(pd, &npl, NULL);
    if (!nd || !npl) { set_err("no VideoOut display"); return false; }
    VkDisplayPropertiesKHR *dp = calloc(nd, sizeof *dp);
    vkGetPhysicalDeviceDisplayPropertiesKHR(pd, &nd, dp);
    uint32_t nm = 0;
    vkGetDisplayModePropertiesKHR(pd, dp[0].display, &nm, NULL);
    VkDisplayModePropertiesKHR *md = calloc(nm ? nm : 1, sizeof *md);
    vkGetDisplayModePropertiesKHR(pd, dp[0].display, &nm, md);
    uint32_t best = 0;
    for (uint32_t i = 1; i < nm; i++)
        if (mode_score(md[i].parameters) < mode_score(md[best].parameters)) best = i;
    VkDisplayPlaneCapabilitiesKHR caps = {0};
    vkGetDisplayPlaneCapabilitiesKHR(pd, md[best].displayMode, 0, &caps);
    VkDisplayPlaneAlphaFlagsKHR a = caps.supportedAlpha ? caps.supportedAlpha : VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
    VkDisplaySurfaceCreateInfoKHR ci = {
        .sType = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR, .displayMode = md[best].displayMode,
        .planeIndex = 0, .transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, .globalAlpha = 1.0f,
        .alphaMode = (VkDisplayPlaneAlphaFlagBitsKHR)(a & (0u - a)), .imageExtent = md[best].parameters.visibleRegion};
    VkResult r = vkCreateDisplayPlaneSurfaceKHR(inst, &ci, alloc, surface);
    if (r == VK_SUCCESS) {
        g_window.w = (int)ci.imageExtent.width;
        g_window.h = (int)ci.imageExtent.height;
        g_window.hz = md[best].parameters.refreshRate / 1000.0f;
        rt_log("ps5: VideoOut display %dx%d at %.3f Hz", g_window.w, g_window.h, g_window.hz);
    } else {
        set_err("vkCreateDisplayPlaneSurfaceKHR failed");
    }
    free(md);
    free(dp);
    return r == VK_SUCCESS;
}

// ---------------------------------------------------------------- gamepads
enum { MAX_PADS = 4, PAD_DATA = 120 };
struct SDL_Gamepad {
    int used, handle;
    int32_t user;
    SDL_JoystickID id;
    uint8_t data[128];
    uint32_t buttons;
    bool sensors;
};
static struct SDL_Gamepad g_pads[MAX_PADS];
static int g_pad_inited;
static pthread_mutex_t g_padm = PTHREAD_MUTEX_INITIALIZER;

static void pads_scan(void) {
    pthread_mutex_lock(&g_padm);
    if (!g_pad_inited) {
        sceUserServiceInitialize(NULL);
        scePadInit();
        g_pad_inited = 1;
    }
    UserList list;
    memset(&list, 0xff, sizeof list);
    if (sceUserServiceGetLoginUserIdList(&list) < 0) {
        int32_t u = -1;
        sceUserServiceGetInitialUser(&u);
        list.user_id[0] = u;
    }
    for (int i = 0; i < MAX_PADS; i++) {
        int32_t u = list.user_id[i];
        struct SDL_Gamepad *p = &g_pads[i];
        if (u == -1 || u == 0) continue;
        if (p->used && p->user == u) continue;
        int h = scePadOpen(u, 0, 0, NULL);
        if (h < 0) h = scePadGetHandle(u, 0, 0);
        if (h < 0) continue;
        *p = (struct SDL_Gamepad){.used = 1, .handle = h, .user = u, .id = (SDL_JoystickID)(i + 1)};
        rt_log("ps5: pad %d opened for user %d (handle %d)", i + 1, u, h);
    }
    pthread_mutex_unlock(&g_padm);
}

static struct SDL_Gamepad *pad_by_id(SDL_JoystickID id) {
    return id >= 1 && id <= MAX_PADS && g_pads[id - 1].used ? &g_pads[id - 1] : NULL;
}

SDL_JoystickID *SDL_GetGamepads(int *count) {
    pads_scan();
    SDL_JoystickID *ids = calloc(MAX_PADS + 1, sizeof *ids);
    int n = 0;
    for (int i = 0; i < MAX_PADS; i++) if (g_pads[i].used) ids[n++] = g_pads[i].id;
    if (count) *count = n;
    return ids;
}
SDL_JoystickID *SDL_GetJoysticks(int *count) {
    if (count) *count = 0;
    return calloc(1, sizeof(SDL_JoystickID));
}
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) { return pad_by_id(id); }
void SDL_CloseGamepad(SDL_Gamepad *g) { (void)g; }
SDL_Joystick *SDL_OpenJoystick(SDL_JoystickID id) { (void)id; return NULL; }
SDL_JoystickID SDL_AttachVirtualJoystick(const SDL_VirtualJoystickDesc *d) { (void)d; return 0; }
bool SDL_SetJoystickVirtualAxis(SDL_Joystick *j, int axis, Sint16 v) { (void)j; (void)axis; (void)v; return false; }

void SDL_UpdateGamepads(void) {
    static int tick;
    if ((tick++ & 255) == 0) pads_scan();   // a pad switched on or a user signed in later
    for (int i = 0; i < MAX_PADS; i++) {
        struct SDL_Gamepad *p = &g_pads[i];
        if (!p->used) continue;
        if (scePadReadState(p->handle, p->data) == 0) memcpy(&p->buttons, p->data, 4);
    }
}

bool SDL_GamepadConnected(SDL_Gamepad *g) { return g && g->used && g->data[0x4c] != 0; }
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad *g) { return g ? g->id : 0; }
const char *SDL_GetGamepadName(SDL_Gamepad *g) { (void)g; return "DualSense Wireless Controller"; }
const char *SDL_GetGamepadPathForID(SDL_JoystickID id) { (void)id; return NULL; }
Uint16 SDL_GetGamepadVendor(SDL_Gamepad *g) { (void)g; return 0x054c; }
Uint16 SDL_GetGamepadProduct(SDL_Gamepad *g) { (void)g; return 0x0ce6; }
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *g) { (void)g; return SDL_GAMEPAD_TYPE_PS5; }
SDL_GamepadType SDL_GetRealGamepadType(SDL_Gamepad *g) { (void)g; return SDL_GAMEPAD_TYPE_PS5; }
SDL_PropertiesID SDL_GetGamepadProperties(SDL_Gamepad *g) { (void)g; return 0; }
SDL_PowerState SDL_GetGamepadPowerInfo(SDL_Gamepad *g, int *pct) {
    (void)g;
    if (pct) *pct = -1;
    return SDL_POWERSTATE_UNKNOWN;
}

// libScePad's button bits (PS4/PS5 layout)
enum {
    B_L3 = 0x2, B_R3 = 0x4, B_OPTIONS = 0x8, B_UP = 0x10, B_RIGHT = 0x20, B_DOWN = 0x40, B_LEFT = 0x80,
    B_L2 = 0x100, B_R2 = 0x200, B_L1 = 0x400, B_R1 = 0x800, B_TRIANGLE = 0x1000, B_CIRCLE = 0x2000,
    B_CROSS = 0x4000, B_SQUARE = 0x8000, B_TOUCHPAD = 0x100000, B_INTERCEPTED = 0x80000000u,
};

bool SDL_GetGamepadButton(SDL_Gamepad *g, SDL_GamepadButton b) {
    if (!g || (g->buttons & B_INTERCEPTED)) return false;
    uint32_t m = 0;
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH: m = B_CROSS; break;
    case SDL_GAMEPAD_BUTTON_EAST: m = B_CIRCLE; break;
    case SDL_GAMEPAD_BUTTON_WEST: m = B_SQUARE; break;
    case SDL_GAMEPAD_BUTTON_NORTH: m = B_TRIANGLE; break;
    case SDL_GAMEPAD_BUTTON_BACK: m = B_TOUCHPAD; break;
    case SDL_GAMEPAD_BUTTON_START: m = B_OPTIONS; break;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: m = B_L3; break;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: m = B_R3; break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: m = B_L1; break;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: m = B_R1; break;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: m = B_UP; break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: m = B_DOWN; break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: m = B_LEFT; break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: m = B_RIGHT; break;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: m = B_TOUCHPAD; break;
    default: return false;
    }
    return (g->buttons & m) != 0;
}

static Sint16 stick(uint8_t v) {
    int x = (int)v - 128;
    return (Sint16)(x < 0 ? x * 256 : x * 32767 / 127);
}

Sint16 SDL_GetGamepadAxis(SDL_Gamepad *g, SDL_GamepadAxis a) {
    if (!g || (g->buttons & B_INTERCEPTED)) return 0;
    const uint8_t *d = g->data + 4;   // lx ly rx ry l2 r2
    switch (a) {
    case SDL_GAMEPAD_AXIS_LEFTX: return stick(d[0]);
    case SDL_GAMEPAD_AXIS_LEFTY: return stick(d[1]);
    case SDL_GAMEPAD_AXIS_RIGHTX: return stick(d[2]);
    case SDL_GAMEPAD_AXIS_RIGHTY: return stick(d[3]);
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: return (Sint16)(d[4] * 32767 / 255);
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: return (Sint16)(d[5] * 32767 / 255);
    default: return 0;
    }
}

SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *g, SDL_GamepadButton b) {
    (void)g;
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return SDL_GAMEPAD_BUTTON_LABEL_CROSS;
    case SDL_GAMEPAD_BUTTON_EAST: return SDL_GAMEPAD_BUTTON_LABEL_CIRCLE;
    case SDL_GAMEPAD_BUTTON_WEST: return SDL_GAMEPAD_BUTTON_LABEL_SQUARE;
    case SDL_GAMEPAD_BUTTON_NORTH: return SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE;
    default: return SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
    }
}

bool SDL_GamepadHasSensor(SDL_Gamepad *g, SDL_SensorType t) {
    return g && (t == SDL_SENSOR_ACCEL || t == SDL_SENSOR_GYRO);
}
bool SDL_SetGamepadSensorEnabled(SDL_Gamepad *g, SDL_SensorType t, bool on) {
    (void)t;
    if (!g) return false;
    if (on && !g->sensors) scePadSetMotionSensorState(g->handle, true);
    g->sensors = on;
    return true;
}
float SDL_GetGamepadSensorDataRate(SDL_Gamepad *g, SDL_SensorType t) { (void)g; (void)t; return 250.0f; }
bool SDL_GetGamepadSensorData(SDL_Gamepad *g, SDL_SensorType t, float *out, int n) {
    if (!g || n < 3) return false;
    float v[3];
    if (t == SDL_SENSOR_ACCEL) {
        memcpy(v, g->data + 0x1c, sizeof v);
        for (int i = 0; i < 3; i++) out[i] = v[i] * SDL_STANDARD_GRAVITY;
    } else if (t == SDL_SENSOR_GYRO) {
        memcpy(v, g->data + 0x28, sizeof v);
        for (int i = 0; i < 3; i++) out[i] = v[i];
    } else {
        return false;
    }
    return true;
}

bool SDL_RumbleGamepad(SDL_Gamepad *g, Uint16 low, Uint16 high, Uint32 ms) {
    (void)ms;
    if (!g) return false;
    uint8_t v[2] = {(uint8_t)(low >> 8), (uint8_t)(high >> 8)};
    return scePadSetVibration(g->handle, v) >= 0;
}
bool SDL_RumbleGamepadTriggers(SDL_Gamepad *g, Uint16 l, Uint16 r, Uint32 ms) {
    (void)g; (void)l; (void)r; (void)ms;
    return false;
}
bool SDL_SendGamepadEffect(SDL_Gamepad *g, const void *data, int size) { (void)g; (void)data; (void)size; return false; }
bool SDL_SetGamepadLED(SDL_Gamepad *g, Uint8 r, Uint8 gr, Uint8 b) {
    if (!g) return false;
    uint8_t c[4] = {r, gr, b, 0};
    return scePadSetLightBar(g->handle, c) >= 0;
}

SDL_hid_device_info *SDL_hid_enumerate(unsigned short v, unsigned short p) { (void)v; (void)p; return NULL; }
void SDL_hid_free_enumeration(SDL_hid_device_info *d) { (void)d; }
SDL_hid_device *SDL_hid_open_path(const char *path) { (void)path; return NULL; }
int SDL_hid_close(SDL_hid_device *d) { (void)d; return 0; }
int SDL_hid_read(SDL_hid_device *d, unsigned char *data, size_t n) { (void)d; (void)data; (void)n; return -1; }
int SDL_hid_set_nonblocking(SDL_hid_device *d, int nb) { (void)d; (void)nb; return 0; }

// ---------------------------------------------------------------- audio: streams mixed into one AudioOut port
enum { RATE = 48000, GRAIN = 256, OUT_CH = 2, MAX_STREAMS = 8 };
#define ALREADY_INIT 0x8026000e

struct SDL_AudioStream {
    int used, paused, channels, rate, fmt;   // fmt: SDL_AUDIO_S16 or SDL_AUDIO_F32
    float gain;
    SDL_AudioStreamCallback cb;
    void *user;
    float *ring;            // interleaved floats at the stream's own rate and channels
    uint32_t cap, rd, wr;   // in samples (not frames)
    double pos;             // resampler phase, in source frames
};
static struct SDL_AudioStream g_streams[MAX_STREAMS];
static pthread_mutex_t g_am = PTHREAD_MUTEX_INITIALIZER;
static int g_port = -1;
static pthread_t g_athread;

static uint32_t ring_count(struct SDL_AudioStream *s) { return s->wr - s->rd; }

static void ring_put(struct SDL_AudioStream *s, const float *v, uint32_t n) {
    if (ring_count(s) + n > s->cap) {   // overflow: drop the oldest
        uint32_t drop = ring_count(s) + n - s->cap;
        drop += (uint32_t)s->channels - drop % (uint32_t)s->channels;
        s->rd += drop > ring_count(s) ? ring_count(s) : drop;
    }
    for (uint32_t i = 0; i < n; i++) s->ring[(s->wr + i) % s->cap] = v[i];
    s->wr += n;
}

static float ring_at(struct SDL_AudioStream *s, uint32_t frame, int ch) {
    return s->ring[(s->rd + frame * (uint32_t)s->channels + (uint32_t)ch) % s->cap];
}

// Mixes one grain of every stream (resampled to 48 kHz, downmixed to stereo) into out.
static void mix_grain(float *out) {
    memset(out, 0, sizeof(float) * GRAIN * OUT_CH);
    for (int k = 0; k < MAX_STREAMS; k++) {
        struct SDL_AudioStream *s = &g_streams[k];
        if (!s->used || s->paused) continue;
        double step = (double)s->rate / RATE;
        uint32_t need_frames = (uint32_t)ceil(GRAIN * step) + 2;
        if (s->cb) {   // a pull stream: ask for what this grain takes
            uint32_t have = ring_count(s) / (uint32_t)s->channels;
            if (have < need_frames) {
                int bytes = (int)(need_frames - have) * s->channels * (s->fmt == SDL_AUDIO_F32 ? 4 : 2);
                pthread_mutex_unlock(&g_am);
                s->cb(s->user, s, bytes, bytes);
                pthread_mutex_lock(&g_am);
            }
        }
        uint32_t frames = ring_count(s) / (uint32_t)s->channels;
        for (int i = 0; i < GRAIN; i++) {
            uint32_t f0 = (uint32_t)s->pos;
            if (f0 + 1 >= frames) break;
            double t = s->pos - f0;
            float l, r;
            float a0 = ring_at(s, f0, 0), a1 = ring_at(s, f0 + 1, 0);
            l = (float)(a0 + (a1 - a0) * t);
            if (s->channels >= 2) {
                float b0 = ring_at(s, f0, 1), b1 = ring_at(s, f0 + 1, 1);
                r = (float)(b0 + (b1 - b0) * t);
            } else {
                r = l;
            }
            if (s->channels >= 6) {   // 5.1: fold the centre and the rears in
                float c = ring_at(s, f0, 2), bl = ring_at(s, f0, 4), br = ring_at(s, f0, 5);
                l += 0.707f * c + 0.707f * bl;
                r += 0.707f * c + 0.707f * br;
            }
            out[i * 2] += l * s->gain;
            out[i * 2 + 1] += r * s->gain;
            s->pos += step;
        }
        uint32_t used = (uint32_t)s->pos;
        if (used > frames) used = frames;
        s->rd += used * (uint32_t)s->channels;
        s->pos -= used;
    }
}

static void *audio_main(void *arg) {
    (void)arg;
    static int16_t pcm[GRAIN * OUT_CH] __attribute__((aligned(64)));
    float mix[GRAIN * OUT_CH];
    for (;;) {
        pthread_mutex_lock(&g_am);
        mix_grain(mix);
        pthread_mutex_unlock(&g_am);
        for (int i = 0; i < GRAIN * OUT_CH; i++) {
            float v = mix[i];
            v = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
            pcm[i] = (int16_t)(v * 32767.0f);
        }
        if (g_port < 0 || sceAudioOutOutput(g_port, pcm) < 0) sceKernelUsleep(5000);
    }
    return NULL;
}

static int audio_start(void) {
    if (g_port >= 0) return 1;
    int rc = sceAudioOutInit();
    if (rc < 0 && rc != (int)ALREADY_INIT) { rt_log("ps5: sceAudioOutInit 0x%08x", (unsigned)rc); return 0; }
    g_port = sceAudioOutOpen(0xff, 0, 0, GRAIN, RATE, 1 /* s16 stereo */);
    if (g_port < 0) { rt_log("ps5: sceAudioOutOpen 0x%08x", (unsigned)g_port); return 0; }
    pthread_create(&g_athread, NULL, audio_main, NULL);
    rt_log("ps5: AudioOut port %d, 48 kHz stereo", g_port);
    return 1;
}

SDL_AudioDeviceID *SDL_GetAudioPlaybackDevices(int *count) {
    SDL_AudioDeviceID *d = calloc(2, sizeof *d);
    d[0] = 2;
    if (count) *count = 1;
    return d;
}
const char *SDL_GetAudioDeviceName(SDL_AudioDeviceID id) { (void)id; return "PS5 AudioOut"; }
bool SDL_GetAudioDeviceFormat(SDL_AudioDeviceID id, SDL_AudioSpec *spec, int *frames) {
    (void)id;
    if (spec) *spec = (SDL_AudioSpec){SDL_AUDIO_F32, OUT_CH, RATE};
    if (frames) *frames = GRAIN;
    return true;
}

SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID dev, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback cb, void *user) {
    (void)dev;
    if (!spec || spec->channels < 1 || spec->channels > 8 || spec->freq < 8000) { set_err("bad spec"); return NULL; }
    if (!audio_start()) { set_err("no AudioOut"); return NULL; }
    pthread_mutex_lock(&g_am);
    struct SDL_AudioStream *s = NULL;
    for (int i = 0; i < MAX_STREAMS && !s; i++) if (!g_streams[i].used) s = &g_streams[i];
    if (s) {
        uint32_t cap = (uint32_t)spec->freq * (uint32_t)spec->channels / 2;   // half a second
        *s = (struct SDL_AudioStream){.used = 1, .paused = 1, .channels = spec->channels, .rate = spec->freq,
                                      .fmt = spec->format, .gain = 1.0f, .cb = cb, .user = user,
                                      .ring = calloc(cap, sizeof(float)), .cap = cap};
    }
    pthread_mutex_unlock(&g_am);
    if (!s) set_err("too many audio streams");
    return s;
}

SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *s) { (void)s; return 2; }
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) { if (s) s->paused = 0; return s != NULL; }
bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s) { if (s) s->paused = 1; return s != NULL; }
bool SDL_SetAudioStreamGain(SDL_AudioStream *s, float g) { if (s) s->gain = g; return s != NULL; }

bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len) {
    if (!s || len < 0) return false;
    float tmp[1024];
    int sz = s->fmt == SDL_AUDIO_F32 ? 4 : 2;
    int n = len / sz;
    pthread_mutex_lock(&g_am);
    for (int off = 0; off < n;) {
        int k = n - off < 1024 ? n - off : 1024;
        if (sz == 4) memcpy(tmp, (const float *)buf + off, (size_t)k * 4);
        else for (int i = 0; i < k; i++) tmp[i] = ((const int16_t *)buf)[off + i] / 32768.0f;
        ring_put(s, tmp, (uint32_t)k);
        off += k;
    }
    pthread_mutex_unlock(&g_am);
    return true;
}

int SDL_GetAudioStreamQueued(SDL_AudioStream *s) {
    if (!s) return -1;
    return (int)ring_count(s) * (s->fmt == SDL_AUDIO_F32 ? 4 : 2);
}

bool SDL_ClearAudioStream(SDL_AudioStream *s) {
    if (!s) return false;
    pthread_mutex_lock(&g_am);
    s->rd = s->wr = 0;
    s->pos = 0;
    pthread_mutex_unlock(&g_am);
    return true;
}

void SDL_DestroyAudioStream(SDL_AudioStream *s) {
    if (!s) return;
    pthread_mutex_lock(&g_am);
    free(s->ring);
    memset(s, 0, sizeof *s);
    pthread_mutex_unlock(&g_am);
}
