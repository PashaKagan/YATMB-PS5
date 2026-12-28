// The builder's screens (yb_ui.h). The presenter is the smoke title's proven sequence (ps5/smoke/smoke.c, after Pit
// Stop's ps5_window.c): RADV, the first display's mode closest to 1080p60, a display-plane surface, a FIFO swapchain;
// Dear ImGui's Vulkan backend draws into it with one render pass. The screens and their flow follow Pit Stop's
// runtime/ui/menu/ps5_build_ui.cpp (MIT, exploitizm/mkw-pit-stop):
//   pick     the storage roots that exist, then folders and .nup files; the .nup found at start is preselected.
//            The highlighted .nup's version is checked in the background (yb_check_dump: program id and the kit's
//            ExeFS hashes) and every checked file shows its verdict: ready (1.0.2), Yoshi but another version,
//            another game, unreadable. Only a ready file can be built.
//   check    the chosen .nup when its verdict is not known yet
//   confirm  version, file, free space, the note that the .nup is played in place (keep it where it is)
//   build    yb_build on a thread: the steps with ticks, the bar, time so far and left, the last log lines;
//            Circle asks before stopping (the build stops at the next chunk or step)
//   result   done: leave and start the title again; failed: the reason, Cross to pick again
#include "yb_ui.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"

extern "C" {
#include "yb_build.h"
extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance, const char *);
int sceUserServiceInitialize(void *);
int sceUserServiceGetInitialUser(int32_t *);
int scePadInit(void);
int scePadOpen(int32_t user, int32_t type, int32_t index, void *param);
int scePadReadState(int32_t handle, void *data);
int _fstatfs(int fd, void *buf);
}

namespace {

// ---- pad (ScePadData: buttons u32, then left stick x, y as bytes, 128 at rest)
enum : uint32_t {
    B_OPTIONS = 0x8, B_UP = 0x10, B_RIGHT = 0x20, B_DOWN = 0x40, B_LEFT = 0x80, B_L1 = 0x400, B_R1 = 0x800,
    B_TRIANGLE = 0x1000, B_CIRCLE = 0x2000, B_CROSS = 0x4000, B_SQUARE = 0x8000,
};

double now_s() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

bool is_dir(const std::string &p) {
    struct stat st;
    return !stat(p.c_str(), &st) && S_ISDIR(st.st_mode);
}

bool ends_nup(const std::string &n) { return n.size() > 4 && !strcasecmp(n.c_str() + n.size() - 4, ".nup"); }

// ---- free space: a title's statvfs is the platform layer's stand-in (16 GB of 64 whatever the drive), so the
// kernel's _fstatfs is read: u32 version, u32 type, u64 flags, then u64 bsize, iosize, blocks, bfree, s64 bavail
// (Pit Stop's free_bytes). -1 when it cannot be read; 0 is taken as unknown too (a sandbox mount answered 0).
int64_t free_bytes(const char *dir) {
    int fd = open(dir, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return -1;
    alignas(8) unsigned char st[4096] = {};
    int r = _fstatfs(fd, st);
    close(fd);
    if (r) return -1;
    uint64_t bsize, bavail;
    memcpy(&bsize, st + 16, 8);
    memcpy(&bavail, st + 48, 8);
    int64_t v = (int64_t)bavail < 0 ? 0 : (int64_t)(bavail * bsize);
    yb_log("[ui] free space of %s: %.1f GB", dir, v / 1073741824.0);
    return v == 0 ? -1 : v;
}

const char *const ROOTS[] = {"/data", "/mnt/usb0", "/mnt/usb1", "/mnt/usb2", "/mnt/usb3", "/mnt/usb4", "/mnt/usb5",
                             "/mnt/usb6", "/mnt/usb7", "/mnt/ext0", "/mnt/ext1"};
// eboot.bin ~560 MB written beside the old one, the ExeFS ~70 MB, the lifter's headers, the work folder
const uint64_t SPACE_NEEDED = 1536ull << 20;

// The steps in order with their time on a console (the first full build, 2026-12-28: 1768 s, 8 threads): what is left is the
// rest of this step plus the typical time of each later one.
struct StepTime {
    const char *step;
    double seconds;
};
const StepTime STEPS[] = {
    {YB_STEP_EXEFS, 20}, {YB_STEP_COMPILE, 1750}, {YB_STEP_GLUE, 5}, {YB_STEP_LINK, 15}, {YB_STEP_INSTALL, 10},
};
const int NSTEPS = (int)(sizeof STEPS / sizeof *STEPS);

int step_index(const std::string &s) {
    for (int i = 0; i < NSTEPS; i++)
        if (s == STEPS[i].step) return i;
    return -1;
}

double eta_seconds(int k, long done, long total, double in_step) {
    if (k < 0) return -1;
    double left;
    if (total > 0 && done >= 10 && in_step > 5) left = (double)(total - done) * in_step / (double)done;
    else left = STEPS[k].seconds - in_step > 10 ? STEPS[k].seconds - in_step : 10;
    for (int i = k + 1; i < NSTEPS; i++) left += STEPS[i].seconds;
    return left;
}

// ---- the screens' state
enum State { PICK, CHECK, CONFIRM, RUN, ASK_CANCEL, DONE, FAILED, BAD_DUMP };

struct Entry {
    std::string name;
    bool dir = false, nup = false;
};

struct Verdict {
    int kind;           // YB_DUMP_*
    std::string why;
};

struct Ui {
    const YbUiParams *p = nullptr;
    State state = PICK;
    std::string path;   // "" = the storage roots
    std::vector<Entry> entries;
    int sel = 0, moved = 0, hold = 0;
    std::string nup;    // the chosen file
    std::map<std::string, Verdict> verdicts;   // by full path, under lock
    std::string scanning;                      // the file the worker is checking ("" when none)
    bool game_kept = false;   // builder/game.bin: the game this builder replaced (L1+R1 at the game's start)
    int64_t free = -1;
    // shared with the worker thread (check or build)
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    volatile int cancel = 0;
    volatile int running = 0;
    int rc = 0;
    char version[32] = "", err[2048] = "", step[96] = "";
    long done = 0, total = 0;
    std::vector<std::string> log;
    double t0 = 0, t_end = 0;
    int cur_step = -1;
    double step_t0 = 0;
};

Ui g;

void list(const std::string &path) {
    g.path = path;
    g.entries.clear();
    g.sel = 0, g.moved = 1;
    if (path.empty()) {
        for (const char *r : ROOTS)
            if (is_dir(r)) g.entries.push_back({r, true, false});
        return;
    }
    if (DIR *d = opendir(path.c_str())) {
        while (struct dirent *de = readdir(d)) {
            if (de->d_name[0] == '.') continue;
            Entry e;
            e.name = de->d_name;
            e.dir = is_dir(path + "/" + e.name);
            e.nup = !e.dir && ends_nup(e.name);
            if (e.dir || e.nup) g.entries.push_back(e);
        }
        closedir(d);
    } else {
        yb_log("[ui] cannot open %s: %s", path.c_str(), strerror(errno));
    }
    std::sort(g.entries.begin(), g.entries.end(), [](const Entry &a, const Entry &b) {
        if (a.nup != b.nup) return a.nup;   // dumps first: they are what the player came for
        if (a.dir != b.dir) return a.dir;
        return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
    });
}

std::string parent(const std::string &p) {
    for (const char *r : ROOTS)
        if (p == r) return "";
    size_t s = p.rfind('/');
    return s == std::string::npos || s == 0 ? "" : p.substr(0, s);
}

void push_log(const char *line) {
    if (!line || !*line) return;
    pthread_mutex_lock(&g.lock);
    g.log.push_back(line);
    if (g.log.size() > 8) g.log.erase(g.log.begin());
    pthread_mutex_unlock(&g.lock);
}

void on_progress(const char *stage, long done, long total, const char *line, void *) {
    if (line) yb_log("%s", line);
    push_log(line);
    pthread_mutex_lock(&g.lock);
    if (step_index(stage) >= 0) snprintf(g.step, sizeof g.step, "%s", stage), g.done = done, g.total = total;
    pthread_mutex_unlock(&g.lock);
}

// The worker's check of g.scanning (the highlighted file, or the chosen one): its verdict goes to the cache.
void *check_thread(void *) {
    std::string file;
    pthread_mutex_lock(&g.lock);
    file = g.scanning;
    pthread_mutex_unlock(&g.lock);
    char version[32] = "?", why[1024] = "";
    int kind = yb_check_dump(g.p->kit, file.c_str(), g.p->work, version, sizeof version, why, sizeof why);
    pthread_mutex_lock(&g.lock);
    snprintf(g.version, sizeof g.version, "%s", version);
    g.verdicts[file] = {kind, why};
    g.scanning.clear();
    pthread_mutex_unlock(&g.lock);
    yb_log("[ui] check of %s: %d %s", file.c_str(), kind, why);
    g.running = 0;
    return nullptr;
}

void *build_thread(void *) {
    char err[2048] = "";
    YbParams bp = {g.p->kit, g.nup.c_str(), g.p->work, g.p->title, g.p->jobs, NULL, &g.cancel};
    int rc = yb_build(&bp, on_progress, NULL, err, sizeof err);
    pthread_mutex_lock(&g.lock);
    g.rc = rc;
    snprintf(g.err, sizeof g.err, "%s", err);
    g.t_end = now_s();
    pthread_mutex_unlock(&g.lock);
    if (rc) yb_notify("Yoshi: the build %s", strcmp(err, "cancelled") ? "failed" : "was stopped");
    else yb_notify("Yoshi is built. Start it again from the home screen to play.");
    g.running = 0;
    return nullptr;
}

bool spawn(void *(*fn)(void *)) {
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 64u << 20);   // the lifter and clang recurse deeply on the build's own thread
    pthread_t t;
    g.running = 1;
    int r = pthread_create(&t, &at, fn, nullptr);
    pthread_attr_destroy(&at);
    if (r) {
        g.running = 0;
        snprintf(g.err, sizeof g.err, "could not start a thread (%d)", r);
        return false;
    }
    pthread_detach(t);
    return true;
}

bool verdict_of(const std::string &file, Verdict *v) {
    pthread_mutex_lock(&g.lock);
    auto it = g.verdicts.find(file);
    bool known = it != g.verdicts.end();
    if (known && v) *v = it->second;
    pthread_mutex_unlock(&g.lock);
    return known;
}

// Starts checking file when the worker is free and its verdict is not known
void scan(const std::string &file) {
    if (g.running || verdict_of(file, nullptr)) return;
    pthread_mutex_lock(&g.lock);
    g.scanning = file;
    pthread_mutex_unlock(&g.lock);
    spawn(check_thread);
}

// The chosen file: its verdict decides, or the check screen waits for one
void choose(const std::string &file) {
    g.nup = file;
    g.t0 = now_s();
    g.state = CHECK;
}

std::string full_path(const Entry &e) { return g.path.empty() ? e.name : g.path + "/" + e.name; }

// What a file name says of its update ("[v131072]" in a dumper's name: the update's version number), "" if nothing
std::string name_version(const std::string &n) {
    size_t a = n.find("[v");
    if (a == std::string::npos) return "";
    long v = strtol(n.c_str() + a + 2, nullptr, 10);
    if (v <= 0) return "base game only";
    char b[48];
    snprintf(b, sizeof b, "update #%ld", v >> 16);
    return b;
}

void start_build() {
    g.cancel = 0, g.rc = 0, g.err[0] = 0, g.step[0] = 0, g.done = g.total = 0;
    g.log.clear();
    g.cur_step = -1;
    g.t0 = now_s();
    yb_notify("Yoshi: building the game on this PS5. Keep the title open.");
    g.state = spawn(build_thread) ? RUN : FAILED;
}

// L1+R1 brought the builder back over a built game: put the game back as it was, keep the builder for later
bool back_to_game() {
    std::string t = g.p->title, eb = t + "/eboot.bin", bb = t + "/builder/builder.bin", gb = t + "/builder/game.bin";
    if (rename(eb.c_str(), bb.c_str())) return yb_log("[ui] cannot keep the builder: %s", strerror(errno)), false;
    if (rename(gb.c_str(), eb.c_str())) {
        rename(bb.c_str(), eb.c_str());
        return yb_log("[ui] cannot put the game back: %s", strerror(errno)), false;
    }
    yb_notify("Yoshi: the game is back as it was. Start it again to play.");
    return true;
}

// ---- drawing
const ImVec4 GREEN(0.45f, 0.86f, 0.36f, 1), TEXT(0.94f, 0.96f, 0.98f, 1), SOFT(0.70f, 0.76f, 0.84f, 1),
    GOLD(0.98f, 0.80f, 0.25f, 1), BAD(0.98f, 0.42f, 0.38f, 1);

void hint(const char *t) {
    ImGui::Spacing();
    ImGui::TextColored(SOFT, "%s", t);
}

std::string mmss(double t) {
    char b[32];
    snprintf(b, sizeof b, "%d:%02d", (int)t / 60, (int)t % 60);
    return b;
}

void draw(float W, float H) {
    ImDrawList *bg = ImGui::GetBackgroundDrawList();
    bg->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(W, H), IM_COL32(20, 62, 34, 255), IM_COL32(18, 40, 60, 255),
                                IM_COL32(10, 18, 30, 255), IM_COL32(14, 36, 22, 255));
    const float m = W * 0.08f;
    ImGui::SetNextWindowPos(ImVec2(m, H * 0.07f));
    ImGui::SetNextWindowSize(ImVec2(W - 2 * m, H * 0.86f));
    ImGui::Begin("##yb", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
    ImGui::SetWindowFontScale(1.5f);
    ImGui::TextColored(GREEN, "Yoshi and the Mysterious Book");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::TextColored(SOFT, "Build the game on this PS5 from your dump - no PC needed");
    ImGui::Separator();
    ImGui::Spacing();

    switch (g.state) {
    case PICK: {
        ImGui::TextColored(TEXT, "Choose your game dump (.nup with update 1.0.2)");
        ImGui::TextColored(SOFT, "%s", g.path.empty() ? "Storage" : g.path.c_str());
        const float h = ImGui::GetContentRegionAvail().y - ImGui::GetTextLineHeightWithSpacing() * 3.2f;
        if (ImGui::BeginChild("##list", ImVec2(-1, h), ImGuiChildFlags_Borders)) {
            if (g.entries.empty()) ImGui::TextDisabled(g.path.empty() ? "No storage found." : "Nothing to show here.");
            for (size_t i = 0; i < g.entries.size(); i++) {
                const Entry &e = g.entries[i];
                std::string label = e.dir ? e.name + "/" : e.name;
                ImVec4 col = TEXT;
                if (e.nup) {
                    Verdict v;
                    if (!verdict_of(full_path(e), &v)) label += (int)i == g.sel ? "   - checking..." : "", col = GOLD;
                    else if (v.kind == YB_DUMP_OK) label += "   - version 1.0.2, ready", col = GREEN;
                    else if (v.kind == YB_DUMP_OLD) label += "   - Yoshi, wrong version (needs update 1.0.2)", col = BAD;
                    else if (v.kind == YB_DUMP_OTHER) label += "   - another game", col = SOFT;
                    else label += "   - can't be read", col = BAD;
                }
                char id[16];
                snprintf(id, sizeof id, "##e%zu", i);
                ImGui::PushStyleColor(ImGuiCol_Text, col);
                ImGui::Selectable((label + id).c_str(), (int)i == g.sel);
                ImGui::PopStyleColor();
                if ((int)i == g.sel && g.moved) ImGui::SetScrollHereY(0.5f);
            }
        }
        ImGui::EndChild();
        g.moved = 0;
        // the highlighted dump: checked in the background, its details under the list
        if (g.sel < (int)g.entries.size() && g.entries[g.sel].nup) {
            const std::string f = full_path(g.entries[g.sel]), nv = name_version(g.entries[g.sel].name);
            scan(f);
            Verdict v;
            if (verdict_of(f, &v) && v.kind != YB_DUMP_OK) ImGui::TextColored(BAD, "%s", v.why.c_str());
            else if (!nv.empty()) ImGui::TextColored(SOFT, "File name says: %s", nv.c_str());
            else ImGui::TextColored(SOFT, " ");
        } else {
            ImGui::TextColored(SOFT, "The dump is one .nup: the base game with update 1.0.2 merged.");
        }
        if (g.game_kept) hint("Cross: open / choose    Circle: back    L1 / R1: page    Triangle: back to the game, no rebuild");
        else hint("Cross: open / choose    Circle: back    L1 / R1: page");
        break;
    }
    case CHECK: {
        ImGui::TextColored(TEXT, "Checking your dump...");
        ImGui::TextColored(SOFT, "%s", g.nup.c_str());
        ImGui::Spacing();
        float t = (float)(now_s() - g.t0);
        ImGui::ProgressBar(0.5f + 0.5f * sinf(t * 2.5f) * 0.3f, ImVec2(-1, 0), "reading its ExeFS and version");
        Verdict v;
        if (verdict_of(g.nup, &v)) {
            if (v.kind != YB_DUMP_OK) snprintf(g.err, sizeof g.err, "%s", v.why.c_str()), g.state = BAD_DUMP;
            else {
                g.free = free_bytes(parent(g.p->title).empty() ? "/data" : parent(g.p->title).c_str());
                g.state = CONFIRM;
            }
        } else {
            scan(g.nup);   // after any check of another file ends
        }
        break;
    }
    case BAD_DUMP:
        ImGui::TextColored(BAD, "This file can't be used");
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(g.err);
        ImGui::PopTextWrapPos();
        hint("Cross / Circle: choose another file");
        break;
    case CONFIRM: {
        ImGui::TextColored(TEXT, "Build Yoshi and the Mysterious Book %s on this PS5?", g.version);
        ImGui::Spacing();
        ImGui::TextColored(SOFT, "Dump: %s", g.nup.c_str());
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted("The game is played from this .nup as it is: only its ExeFS is copied. Leave the file "
                               "where it is after the build.");
        if (g.nup.rfind("/mnt/usb", 0) == 0) ImGui::TextColored(GOLD, "Keep this USB drive connected whenever you play.");
        ImGui::TextUnformatted("The build takes roughly half an hour. Keep the console on and this title open.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (g.free >= 0 && (uint64_t)g.free < SPACE_NEEDED) {
            ImGui::TextColored(BAD, "Not enough free space: %.0f MB free, about %.0f MB needed.", g.free / 1048576.0,
                               SPACE_NEEDED / 1048576.0);
            hint("Circle: back");
        } else {
            if (g.free < 0) ImGui::TextColored(SOFT, "Free space unknown: about %.1f GB is needed.", SPACE_NEEDED / 1073741824.0);
            else ImGui::TextColored(SOFT, "Free space: %.1f GB", g.free / 1073741824.0);
            hint("Cross: build    Circle: back");
        }
        break;
    }
    case RUN:
    case ASK_CANCEL: {
        pthread_mutex_lock(&g.lock);
        std::string step = g.step;
        long done = g.done, total = g.total;
        std::vector<std::string> log = g.log;
        pthread_mutex_unlock(&g.lock);
        int k = step_index(step);
        if (k != g.cur_step) g.cur_step = k, g.step_t0 = now_s();
        double t = now_s() - g.t0, left = eta_seconds(k, done, total, now_s() - g.step_t0);
        ImGui::TextColored(GOLD, "Building version %s", g.version);
        if (left < 0) ImGui::TextColored(SOFT, "%s elapsed", mmss(t).c_str());
        else ImGui::TextColored(SOFT, "%s elapsed, about %d min left", mmss(t).c_str(), (int)(left / 60 + 0.99));
        ImGui::Spacing();
        for (int i = 0; i < NSTEPS; i++) {
            if (i < k) ImGui::TextColored(GREEN, "  [done]  %s", STEPS[i].step);
            else if (i == k) ImGui::TextColored(TEXT, "  [ .. ]  %s", STEPS[i].step);
            else ImGui::TextColored(SOFT, "  [    ]  %s", STEPS[i].step);
        }
        ImGui::Spacing();
        char overlay[64] = "";
        float frac;
        if (total > 0) frac = (float)done / (float)total, snprintf(overlay, sizeof overlay, "%ld / %ld", done, total);
        else frac = 0.08f + 0.06f * sinf((float)t * 2.0f);   // a step without a count: a slow pulse
        // the whole build's share done, by the typical times, under the step's own bar
        double sum = 0, before = 0;
        for (int i = 0; i < NSTEPS; i++) sum += STEPS[i].seconds, before += i < k ? STEPS[i].seconds : 0;
        double all = k < 0 ? 0 : (before + STEPS[k].seconds * (total > 0 ? (double)done / total : 0.3)) / sum;
        ImGui::ProgressBar(frac > 1 ? 1 : frac, ImVec2(-1, 0), overlay);
        char ov2[48];
        snprintf(ov2, sizeof ov2, "%d%% of the build", (int)(all * 100));
        ImGui::ProgressBar((float)all, ImVec2(-1, ImGui::GetTextLineHeight() * 0.7f), ov2);
        ImGui::Spacing();
        for (const std::string &l : log) ImGui::TextDisabled("%s", l.c_str());
        if (g.state == ASK_CANCEL) ImGui::TextColored(BAD, "Stop the build?  Cross: stop    Circle: keep building");
        else hint(g.cancel ? "Stopping at the next step..." : "Circle: stop");
        if (!g.running) g.state = g.rc ? FAILED : DONE;
        break;
    }
    case DONE:
        ImGui::SetWindowFontScale(1.3f);
        ImGui::TextColored(GREEN, "Build complete!");
        ImGui::SetWindowFontScale(1.0f);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0);
        ImGui::Text("Built in %s. Close this title and start Yoshi and the Mysterious Book again from the home "
                    "screen to play.", mmss(g.t_end - g.t0).c_str());
        ImGui::TextColored(SOFT, "To rebuild later, hold L1 + R1 while the game starts.");
        ImGui::PopTextWrapPos();
        hint("Cross: exit");
        break;
    case FAILED:
        ImGui::SetWindowFontScale(1.2f);
        ImGui::TextColored(BAD, strcmp(g.err, "cancelled") ? "The build failed" : "The build was stopped");
        ImGui::SetWindowFontScale(1.0f);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0);
        if (strcmp(g.err, "cancelled")) ImGui::TextUnformatted(g.err);
        ImGui::TextColored(SOFT, "Details: /data/yatmb-ps5/logs/builder.log");
        ImGui::PopTextWrapPos();
        hint("Cross: choose a dump again    Circle: exit");
        break;
    }
    ImGui::End();
}

// Input: 1 when the player leaves.
int input(uint32_t pressed, uint32_t held, int ly) {
    switch (g.state) {
    case PICK: {
        int dir = 0, step = 0;
        if ((held & B_UP) || ly < -60) dir = -1;
        else if ((held & B_DOWN) || ly > 60) dir = 1;
        if (dir) {
            if (g.hold == 0 || (g.hold > 24 && g.hold % 5 == 0)) step = dir;
            g.hold++;
        } else g.hold = 0;
        if ((pressed & B_TRIANGLE) && g.game_kept && back_to_game()) return 1;
        if (pressed & B_L1) step = -10;
        if (pressed & B_R1) step = 10;
        if (step && !g.entries.empty()) {
            g.sel = std::max(0, std::min((int)g.entries.size() - 1, g.sel + step));
            g.moved = 1;
        }
        if ((pressed & B_CROSS) && g.sel < (int)g.entries.size()) {
            const Entry &e = g.entries[g.sel];
            std::string full = g.path.empty() ? e.name : g.path + "/" + e.name;
            if (e.dir) list(full);
            else if (e.nup) choose(full);
        } else if (pressed & B_CIRCLE) {
            if (!g.path.empty()) {
                std::string from = g.path;
                list(parent(g.path));
                for (size_t i = 0; i < g.entries.size(); i++)
                    if (from == (g.path.empty() ? g.entries[i].name : g.path + "/" + g.entries[i].name)) g.sel = (int)i;
            }
        }
        return 0;
    }
    case CHECK:
        return 0;
    case BAD_DUMP:
        if (pressed & (B_CROSS | B_CIRCLE)) g.state = PICK;
        return 0;
    case CONFIRM:
        // a background check of another file may still be running: the build waits for the worker
        if ((pressed & B_CROSS) && !g.running && (g.free < 0 || (uint64_t)g.free >= SPACE_NEEDED)) start_build();
        else if (pressed & B_CIRCLE) g.state = PICK;
        return 0;
    case RUN:
        if ((pressed & B_CIRCLE) && !g.cancel) g.state = ASK_CANCEL;
        return 0;
    case ASK_CANCEL:
        if (pressed & B_CROSS) g.cancel = 1, g.state = RUN;
        else if (pressed & B_CIRCLE) g.state = RUN;
        return 0;
    case DONE:
        return (pressed & B_CROSS) ? 1 : 0;
    case FAILED:
        if (pressed & B_CROSS) g.state = PICK;
        else if (pressed & B_CIRCLE) return 1;
        return 0;
    }
    return 0;
}

// ---- the presenter
struct Gfx {
    VkInstance inst = VK_NULL_HANDLE;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue q = VK_NULL_HANDLE;
    uint32_t fam = 0;
    VkSurfaceKHR surf = VK_NULL_HANDLE;
    VkSwapchainKHR sw = VK_NULL_HANDLE;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    VkExtent2D ext{};
    std::vector<VkImage> img;
    std::vector<VkImageView> view;
    std::vector<VkFramebuffer> fb;
    VkRenderPass rp = VK_NULL_HANDLE;
    VkCommandPool cp = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkSemaphore acq = VK_NULL_HANDLE, done = VK_NULL_HANDLE;
    VkFence fe = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
};
Gfx G;

#define CK(x)                                                                                                         \
    do {                                                                                                              \
        VkResult r_ = (x);                                                                                            \
        if (r_ != VK_SUCCESS) {                                                                                       \
            yb_log("[ui] %s failed: %d", #x, (int)r_);                                                                \
            return false;                                                                                             \
        }                                                                                                             \
    } while (0)

bool gfx_init() {
    volkInitializeCustom(vk_icdGetInstanceProcAddr);
    if (!vkCreateInstance) {
        yb_log("[ui] no RADV entry point");
        return false;
    }
    const char *iext[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "yatmb-builder";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = iext;
    CK(vkCreateInstance(&ici, NULL, &G.inst));
    volkLoadInstance(G.inst);
    uint32_t n = 1;
    VkResult er = vkEnumeratePhysicalDevices(G.inst, &n, &G.pd);
    if (er < 0 || !n) return yb_log("[ui] no GPU (%d)", (int)er), false;

    uint32_t nd = 0, npl = 0;
    vkGetPhysicalDeviceDisplayPropertiesKHR(G.pd, &nd, NULL);
    vkGetPhysicalDeviceDisplayPlanePropertiesKHR(G.pd, &npl, NULL);
    if (!nd || !npl) return yb_log("[ui] no display"), false;
    std::vector<VkDisplayPropertiesKHR> dp(nd);
    vkGetPhysicalDeviceDisplayPropertiesKHR(G.pd, &nd, dp.data());
    uint32_t nm = 0;
    vkGetDisplayModePropertiesKHR(G.pd, dp[0].display, &nm, NULL);
    if (!nm) return yb_log("[ui] no display mode"), false;
    std::vector<VkDisplayModePropertiesKHR> md(nm);
    vkGetDisplayModePropertiesKHR(G.pd, dp[0].display, &nm, md.data());
    int best = 0;
    long bs = 1L << 60;
    for (uint32_t i = 0; i < nm; i++) {
        VkDisplayModeParametersKHR m = md[i].parameters;
        long s = labs((long)m.visibleRegion.width - 1920) + labs((long)m.visibleRegion.height - 1080) +
                 labs((long)m.refreshRate - 60000) / 1000;
        if (s < bs) bs = s, best = (int)i;
    }
    VkDisplayPlaneCapabilitiesKHR caps;
    vkGetDisplayPlaneCapabilitiesKHR(G.pd, md[best].displayMode, 0, &caps);
    VkDisplaySurfaceCreateInfoKHR dsci = {VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR};
    dsci.displayMode = md[best].displayMode;
    dsci.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    dsci.globalAlpha = 1.0f;
    dsci.alphaMode = (VkDisplayPlaneAlphaFlagBitsKHR)(caps.supportedAlpha & (0u - caps.supportedAlpha));
    dsci.imageExtent = md[best].parameters.visibleRegion;
    CK(vkCreateDisplayPlaneSurfaceKHR(G.inst, &dsci, NULL, &G.surf));
    G.ext = md[best].parameters.visibleRegion;

    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(G.pd, &nq, NULL);
    std::vector<VkQueueFamilyProperties> qf(nq);
    vkGetPhysicalDeviceQueueFamilyProperties(G.pd, &nq, qf.data());
    for (uint32_t i = 0; i < nq; i++) {
        VkBool32 ok = 0;
        vkGetPhysicalDeviceSurfaceSupportKHR(G.pd, i, G.surf, &ok);
        if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && ok) {
            G.fam = i;
            break;
        }
    }
    float pr = 1;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = G.fam, qci.queueCount = 1, qci.pQueuePriorities = &pr;
    const char *dext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1, dci.pQueueCreateInfos = &qci, dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = dext;
    CK(vkCreateDevice(G.pd, &dci, NULL, &G.dev));
    volkLoadDevice(G.dev);
    vkGetDeviceQueue(G.dev, G.fam, 0, &G.q);

    uint32_t nf = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(G.pd, G.surf, &nf, NULL);
    if (!nf) return yb_log("[ui] no surface format"), false;
    std::vector<VkSurfaceFormatKHR> sf(nf);
    vkGetPhysicalDeviceSurfaceFormatsKHR(G.pd, G.surf, &nf, sf.data());
    VkSurfaceFormatKHR pick = sf[0];
    for (auto &f : sf)   // a UNORM format: ImGui's colours are sRGB already
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) pick = f;
    G.fmt = pick.format;
    VkSurfaceCapabilitiesKHR sc;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(G.pd, G.surf, &sc);
    VkSwapchainCreateInfoKHR sci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = G.surf;
    sci.minImageCount = sc.minImageCount < 2 ? 2 : sc.minImageCount;
    sci.imageFormat = pick.format, sci.imageColorSpace = pick.colorSpace, sci.imageExtent = G.ext;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    sci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = 1;
    CK(vkCreateSwapchainKHR(G.dev, &sci, NULL, &G.sw));
    uint32_t ni = 0;
    vkGetSwapchainImagesKHR(G.dev, G.sw, &ni, NULL);
    G.img.resize(ni);
    vkGetSwapchainImagesKHR(G.dev, G.sw, &ni, G.img.data());

    VkAttachmentDescription att = {};
    att.format = G.fmt, att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, sub.colorAttachmentCount = 1, sub.pColorAttachments = &ref;
    VkSubpassDependency dep = {};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL, dep.dstSubpass = 0;
    dep.srcStageMask = dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rpi = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 1, rpi.pAttachments = &att, rpi.subpassCount = 1, rpi.pSubpasses = &sub;
    rpi.dependencyCount = 1, rpi.pDependencies = &dep;
    CK(vkCreateRenderPass(G.dev, &rpi, NULL, &G.rp));
    for (VkImage im : G.img) {
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = im, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = G.fmt;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView v;
        CK(vkCreateImageView(G.dev, &vi, NULL, &v));
        G.view.push_back(v);
        VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = G.rp, fi.attachmentCount = 1, fi.pAttachments = &v;
        fi.width = G.ext.width, fi.height = G.ext.height, fi.layers = 1;
        VkFramebuffer f;
        CK(vkCreateFramebuffer(G.dev, &fi, NULL, &f));
        G.fb.push_back(f);
    }
    VkCommandPoolCreateInfo cpi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, cpi.queueFamilyIndex = G.fam;
    CK(vkCreateCommandPool(G.dev, &cpi, NULL, &G.cp));
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = G.cp, cai.commandBufferCount = 1;
    CK(vkAllocateCommandBuffers(G.dev, &cai, &G.cb));
    VkSemaphoreCreateInfo sei = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    CK(vkCreateSemaphore(G.dev, &sei, NULL, &G.acq));
    CK(vkCreateSemaphore(G.dev, &sei, NULL, &G.done));
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CK(vkCreateFence(G.dev, &fci, NULL, &G.fe));
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8};
    VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, dpi.maxSets = 8, dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    CK(vkCreateDescriptorPool(G.dev, &dpi, NULL, &G.pool));
    yb_log("[ui] display %ux%u format %d, %u images", G.ext.width, G.ext.height, (int)G.fmt, ni);
    return true;
}

bool frame() {
    uint32_t idx;
    VkResult r = vkAcquireNextImageKHR(G.dev, G.sw, 1000000000ull, G.acq, VK_NULL_HANDLE, &idx);
    if (r < 0) return yb_log("[ui] acquire failed: %d", (int)r), false;
    ImGui::Render();
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(G.cb, &bi);
    VkClearValue cv = {};
    cv.color = {{0.04f, 0.07f, 0.11f, 1}};
    VkRenderPassBeginInfo rbi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rbi.renderPass = G.rp, rbi.framebuffer = G.fb[idx], rbi.renderArea.extent = G.ext;
    rbi.clearValueCount = 1, rbi.pClearValues = &cv;
    vkCmdBeginRenderPass(G.cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), G.cb);
    vkCmdEndRenderPass(G.cb);
    vkEndCommandBuffer(G.cb);
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1, si.pWaitSemaphores = &G.acq, si.pWaitDstStageMask = &ws;
    si.commandBufferCount = 1, si.pCommandBuffers = &G.cb, si.signalSemaphoreCount = 1, si.pSignalSemaphores = &G.done;
    if (vkQueueSubmit(G.q, 1, &si, G.fe) != VK_SUCCESS) return yb_log("[ui] submit failed"), false;
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1, pi.pWaitSemaphores = &G.done, pi.swapchainCount = 1, pi.pSwapchains = &G.sw;
    pi.pImageIndices = &idx;
    vkQueuePresentKHR(G.q, &pi);
    vkWaitForFences(G.dev, 1, &G.fe, 1, UINT64_MAX);
    vkResetFences(G.dev, 1, &G.fe);
    return true;
}

void style(float scale) {
    ImGuiStyle &s = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    s.WindowPadding = ImVec2(18, 14);
    s.FramePadding = ImVec2(12, 8);
    s.ItemSpacing = ImVec2(12, 10);
    s.FrameRounding = s.ChildRounding = s.GrabRounding = 8;
    s.ChildBorderSize = 2;
    s.ScrollbarSize = 18;
    ImVec4 *c = s.Colors;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0.28f);
    c[ImGuiCol_Border] = ImVec4(0.45f, 0.86f, 0.36f, 0.45f);
    c[ImGuiCol_Header] = ImVec4(0.30f, 0.62f, 0.26f, 0.85f);
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_Header];
    c[ImGuiCol_FrameBg] = ImVec4(0, 0, 0, 0.35f);
    c[ImGuiCol_PlotHistogram] = ImVec4(0.45f, 0.86f, 0.36f, 1);
    c[ImGuiCol_Separator] = ImVec4(0.45f, 0.86f, 0.36f, 0.5f);
    s.ScaleAllSizes(scale);
}

}  // namespace

extern "C" int yb_ui_run(const YbUiParams *p) {
    g.p = p;
    if (!gfx_init()) return -1;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2((float)G.ext.width, (float)G.ext.height);
    const float scale = G.ext.height / 1080.0f;
    style(scale);
    ImFontConfig fc;
    fc.OversampleH = 2;
    if (!io.Fonts->AddFontFromFileTTF("/app0/builder/Roboto-Medium.ttf", 34.0f * scale, &fc)) {
        ImFontConfig d;
        d.SizePixels = 13.0f * 2.5f * scale;
        io.Fonts->AddFontDefault(&d);
        yb_log("[ui] Roboto not found: the default font");
    }
    ImGui_ImplVulkan_InitInfo vi = {};
    vi.ApiVersion = VK_API_VERSION_1_3;
    vi.Instance = G.inst, vi.PhysicalDevice = G.pd, vi.Device = G.dev, vi.QueueFamily = G.fam, vi.Queue = G.q;
    vi.DescriptorPool = G.pool, vi.RenderPass = G.rp;
    vi.MinImageCount = 2, vi.ImageCount = (uint32_t)G.img.size() < 2 ? 2 : (uint32_t)G.img.size();
    vi.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    if (!ImGui_ImplVulkan_Init(&vi)) return yb_log("[ui] ImGui Vulkan init failed"), -1;

    g.game_kept = access((std::string(p->title) + "/builder/game.bin").c_str(), R_OK) == 0;
    // open the picker on the dump found at start, with it selected
    if (p->found && *p->found) {
        std::string f = p->found, dir = f.substr(0, f.rfind('/')), name = f.substr(f.rfind('/') + 1);
        list(dir);
        for (size_t i = 0; i < g.entries.size(); i++)
            if (g.entries[i].name == name) g.sel = (int)i;
    } else {
        list("");
    }

    int32_t user = -1;
    sceUserServiceInitialize(NULL);
    sceUserServiceGetInitialUser(&user);
    scePadInit();
    int pad = scePadOpen(user, 0, 0, NULL);
    yb_log("[ui] pad: user %d handle %d", user, pad);
    uint32_t last = 0;
    int result = 1;
    double prev = now_s();
    for (;;) {
        uint8_t ps[128] = {0};
        uint32_t btn = 0;
        int ly = 0;
        if (pad >= 0 && scePadReadState(pad, ps) == 0) memcpy(&btn, ps, 4), ly = (int)ps[5] - 128;
        uint32_t pressed = btn & ~last;
        last = btn;
        if (input(pressed, btn, ly)) {
            result = g.state == DONE ? 0 : 1;
            break;
        }
        double t = now_s();
        io.DeltaTime = (float)std::max(1e-3, t - prev);
        prev = t;
        ImGui_ImplVulkan_NewFrame();
        ImGui::NewFrame();
        draw(io.DisplaySize.x, io.DisplaySize.y);
        if (!frame()) {   // the screen is gone: a running build carries on headless, and this waits for it
            while (g.running) sleep(1);
            result = g.state == RUN && !g.rc ? 0 : 1;
            break;
        }
    }
    vkDeviceWaitIdle(G.dev);
    return result;
}
