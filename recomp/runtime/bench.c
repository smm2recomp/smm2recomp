// Benchmark record (RECOMP_BENCH=<file>; smm2recompBenchmark, tools/bench.py, docs/benchmark.md): every frame
// presented once the scripted course has started (the pad script's clock past 0: runtime/padscript.h), with the time
// it was presented, the script's clock (the player updates so far, so a frame belongs to a part of the course whatever
// the frame rate), and the shader compiles, framebuffer copies and the game's 30 fps mode so far. Kept in memory and
// written when the run ends: bench_exit from the run's own ends (the course over: games/smm2/mods/boot.c; the script
// done: runtime/hle/padscript.c), or at exit (the window closed). Without RECOMP_BENCH nothing here runs.
//
// The file: "key: value" lines (the build, how the run ended, the settings that change what is drawn, the render size
// over the run (smallest, largest, average: it changes with resolution = dynamic), the display's refresh rate, the
// course's start on the wall clock: the report's load time), then
// "frame,ns,update,compiles,fbcopies,slow" and one line per frame: ns since the present before the first frame,
// compiles and fbcopies counted from the course's first frame, slow 1 while the runtime asks the game for its 30 fps
// mode (runtime/nvn/vulkan/exec.c vk_pace_frame).
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "nvn/output_scale.h"
#include "padscript.h"
#include "rt.h"
#include "settings.h"

#ifndef RECOMP_VERSION
#define RECOMP_VERSION "dev"
#endif

// What the renderer has counted since the start, never reset (runtime/nvn/vulkan/exec.c; weak default: a renderer
// that doesn't count them)
__attribute__((weak)) void renderer_bench_counts(uint64_t *compiles, uint64_t *fbcopies, bool *slow) {
    *compiles = *fbcopies = 0, *slow = false;
}
// Whether the window has FIFO (V-Sync) because the present mode asked for is not offered (runtime/nvn/vulkan/device.c)
__attribute__((weak)) bool renderer_present_fallback(void) { return false; }
// The refresh rate of the window's display, from SDL (runtime/nvn/vulkan/device.c; 0: unknown)
__attribute__((weak)) float renderer_display_hz(void) { return 0; }

typedef struct {
    uint64_t ns;
    int64_t update;
    uint32_t compiles, fbcopies;
    bool slow;
} Frame;

static int on = -1;
static Frame *frames;
static size_t nframes, cap;
static uint64_t t0, last, compiles0, fbcopies0;
static int64_t start_wall_ns;  // the course's first frame, on the wall clock (the report's load time)
// The render size over the recorded frames (it changes with resolution = dynamic): the smallest and largest (by
// pixels) and the sums for the average
static double rmin[2], rmax[2], rsum[2];
static bool written;
// frames grows at each present (the present thread) and is written once, at the end (a game thread, or exit): the
// lock keeps them apart, and once stopped (the record being written, or no memory for more) no frame is added
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool stopped;

static bool bench_on(void) {
    if (on < 0) on = getenv("RECOMP_BENCH") && *getenv("RECOMP_BENCH");
    return on;
}

static const char *res_name(int mode) {
    static char s[16];
    if (mode == RES_DYNAMIC) return "dynamic";
    if (mode == RES_Q75) return "75%";
    if (mode == RES_Q50) return "50%";
    if (mode == RES_Q25) return "25%";
    if (mode >= 1 && mode <= 8) return snprintf(s, sizeof s, "%dx", mode), s;
    return "match";
}

static void write_record(const char *why) {
    pthread_mutex_lock(&lock);
    const bool first = !written;
    written = stopped = true;
    pthread_mutex_unlock(&lock);
    if (!first) return;
    const char *path = getenv("RECOMP_BENCH");
    FILE *f = fopen(path, "wb");
    if (!f) { LOG("[bench] cannot write %s\n", path); return; }
    double w, h, dw, dh;
    output_scale_last(&w, &h, &dw, &dh);
    const char *present = getenv("LARECOMP_VK_PRESENT"), *pace = getenv("LARECOMP_PACE");
    fprintf(f, "# " GAME_TITLE " benchmark record (runtime/bench.c)\n");
    fprintf(f, "version: %s\n", RECOMP_VERSION);
    fprintf(f, "end: %s\n", why);
    fprintf(f, "window: %.0fx%.0f%s\n", dw, dh, g_settings.fullscreen ? " (fullscreen)" : "");
    fprintf(f, "internal resolution: %.0fx%.0f at the end (setting: %s)\n", w, h, res_name(g_settings.res_mode));
    if (nframes)
        fprintf(f, "render size: min %.0fx%.0f, max %.0fx%.0f, average %.0fx%.0f (the frames recorded)\n", rmin[0],
                rmin[1], rmax[0], rmax[1], rsum[0] / nframes, rsum[1] / nframes);
    fprintf(f, "upscaler: %s\n", g_settings.upscaler == UPSCALE_FSR1 ? "fsr1" : g_settings.upscaler == UPSCALE_METALFX ?
            "metalfx" : "bilinear");
    fprintf(f, "antialias: %s\n", g_settings.antialias == AA_SMAA ? "smaa" : "off");
    fprintf(f, "frame generation: %s\n", g_settings.frame_gen == FRAMEGEN_120 ? "120" :
            g_settings.frame_gen == FRAMEGEN_REPLAY ? "replay" : "off");
    const char *asked = present && *present ? present  // (the Frame pacing setting: device.c present_mode)
                      : g_settings.present == PRESENT_VSYNC ? "fifo (V-Sync)" : "mailbox (low latency)";
    if (renderer_present_fallback()) fprintf(f, "present mode: fifo (V-Sync) (asked for %s: not offered)\n", asked);
    else fprintf(f, "present mode: %s\n", asked);
    fprintf(f, "frame pacing: %s\n", getenv("RECOMP_NO_DISPLAY_PACE") ? "off (RECOMP_NO_DISPLAY_PACE)" : "60 Hz");
    fprintf(f, "30 fps mode switch: %s\n", pace && !atoi(pace) ? "off (LARECOMP_PACE=0)" : "on");
    const float hz = renderer_display_hz();
    if (hz > 0) fprintf(f, "display refresh: %.0f Hz\n", hz);
    fprintf(f, "course start: %lld (ns since 1970, the wall clock)\n", (long long)start_wall_ns);
    fprintf(f, "frame,ns,update,compiles,fbcopies,slow\n");
    for (size_t i = 0; i < nframes; i++) {
        const Frame *r = &frames[i];
        fprintf(f, "%zu,%llu,%lld,%u,%u,%d\n", i, (unsigned long long)r->ns, (long long)r->update, r->compiles,
                r->fbcopies, r->slow);
    }
    fclose(f);
    LOG("[bench] %zu frames written to %s (%s)\n", nframes, path, why);
}

static void at_exit(void) { write_record("the program quit (the window closed?)"); }

static void add_frame(void) {
    const uint64_t now = plat_now_ns();
    const int64_t update = padscript_pos();
    uint64_t c, fb;
    bool slow;
    renderer_bench_counts(&c, &fb, &slow);
    if (!nframes && update <= 0) {  // (the title, the course loading: not timed; the counts start at the course)
        last = now, compiles0 = c, fbcopies0 = fb;
        return;
    }
    if (!nframes) {
        t0 = last ? last : now;
        struct timespec ts;
        timespec_get(&ts, TIME_UTC);
        start_wall_ns = (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
        atexit(at_exit);
        LOG("[bench] recording each frame from the course's first update\n");
    }
    if (nframes == cap) {
        Frame *more = realloc(frames, (cap ? cap * 2 : 8192) * sizeof *frames);
        if (!more) {
            stopped = true;
            LOG("[bench] no memory for more frames: the record stops at %zu\n", nframes);
            return;
        }
        frames = more, cap = cap ? cap * 2 : 8192;
    }
    double w, h, dw, dh;
    output_scale_last(&w, &h, &dw, &dh);
    if (!nframes || w * h < rmin[0] * rmin[1]) rmin[0] = w, rmin[1] = h;
    if (!nframes || w * h > rmax[0] * rmax[1]) rmax[0] = w, rmax[1] = h;
    rsum[0] += w, rsum[1] += h;
    frames[nframes++] = (Frame){now - t0, update, (uint32_t)(c - compiles0), (uint32_t)(fb - fbcopies0), slow};
    last = now;
}

// The window's title in a run: which run of how many (RECOMP_BENCH_RUN=<n>/<runs>, tools/bench.py), so whoever
// is watching knows how far it is
const char *bench_title(const char *title) {
    static char s[128];
    const char *run = getenv("RECOMP_BENCH_RUN");
    if (!bench_on() || !run || !*run) return title;
    snprintf(s, sizeof s, "%s - benchmark run %s", title, run);
    return s;
}

// Each presented frame (runtime/nvn/vulkan/device.c backend_present)
void bench_frame(void) {
    if (!bench_on()) return;
    pthread_mutex_lock(&lock);
    if (!stopped) add_frame();
    pthread_mutex_unlock(&lock);
}

// The run ends (why: the course over, the script done): with a record being made, it is written and the program
// leaves through exit(), so the pipeline cache is kept for the next run (device.c quick_exit_handler); else this
// returns and the caller ends the run its own way.
void bench_exit(const char *why) {
    if (!bench_on()) return;
    write_record(why);
    fflush(NULL);
    exit(0);
}
