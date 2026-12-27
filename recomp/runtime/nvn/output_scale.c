// Output resolution, shared by the Metal and Vulkan backends (each calls output_scale() once per presented frame).
// Render targets the game sizes for the Switch's 1920x1080 screen are allocated at (sx, sy) times their size; the
// image is then drawn into (vx, vy, vw, vh) of the window. Video tab "Internal resolution" (g_settings.res_mode):
//   Match display  render at the window's own pixel size (default)
//   1x .. 4x       N times the Switch's docked image: 1080 lines x N (wide windows keep their shape: 32:9 at 2x =
//                  7680 x 2160); capped to the GPU's 16384-pixel texture limit
//   .75x / .50x / .25x  of Match display (scaled up to the window - with MetalFX on macOS when chosen)
//   Dynamic        Match display, lowered in steps while the GPU can't hold 60 fps and raised again when it can
//                  (each change reallocates the render targets: a short hitch, so it changes rarely, with hysteresis)
// Display tab "Screen fit" (g_settings.screen_fit), when the window isn't 16:9 (and the camera isn't widened):
//   Fit   the whole 16:9 image, bars on two sides (default)
//   Fill  scaled up until it covers the window, the overflow cropped: no bars, nothing stretched, but the edges of
//         the image are lost - the HUD's corners and the Course Maker's side menus on a 4:3-ish screen (#151: the
//         iPhone Duo's inner display, 2670x1878, loses 10% of the width on each side)
//   Zoom  halfway between the two scales (half the bars, half the crop)
// Test overrides: LARECOMP_SCALE=<f> (render height = 1080 x f), LARECOMP_WIDE_TEST=<f> (forced shape).
#include <math.h>
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#include <stdlib.h>

#include "../hle.h"
#include "../settings.h"
#include "output_scale.h"

#define MAX_TEX 16384.0

// Dynamic resolution: a factor on the Match display scale, 0.5 .. 1 in 0.05 steps.
static double g_dyn = 1.0;
static double g_dyn_gpu_sum, g_dyn_dt_sum, g_last_t;
static int g_dyn_n, g_dyn_gpu_n, g_dyn_good;
static double g_dyn_cool_until, g_dyn_probe_wait = 5.0, g_dyn_probe_at;
static double g_dyn_last_raise = -100;

static void dyn_update(double now, double gpu_ms) {
    double dt = g_last_t > 0 ? (now - g_last_t) * 1000.0 : 16.7;
    g_last_t = now;
    if (dt > 250) return;  // (loading, menus, a stall: not the GPU's steady state)
    g_dyn_dt_sum += dt;
    g_dyn_n++;
    if (gpu_ms >= 0) { g_dyn_gpu_sum += gpu_ms; g_dyn_gpu_n++; }
    if (g_dyn_n < 30) return;  // decide every ~half second
    double avg_dt = g_dyn_dt_sum / g_dyn_n, avg_gpu = g_dyn_gpu_n ? g_dyn_gpu_sum / g_dyn_gpu_n : -1;
    g_dyn_dt_sum = g_dyn_gpu_sum = 0;
    g_dyn_n = g_dyn_gpu_n = 0;
    if (now < g_dyn_cool_until) return;
    double prev = g_dyn;
    bool slow = avg_dt > 17.4 || (avg_gpu >= 0 && avg_gpu > 14.5);
    if (slow) {
        g_dyn = fmax(0.5, g_dyn - (avg_dt > 22 ? 0.1 : 0.05));
        g_dyn_good = 0;
        if (now - g_dyn_last_raise < 3.0) g_dyn_probe_wait = fmin(g_dyn_probe_wait * 2, 60.0);  // raised too eagerly
    } else if (g_dyn < 1.0) {
        g_dyn_good++;
        // with GPU timing: raise when there is clear headroom; without (Vulkan): probe upwards now and then
        bool room = avg_gpu >= 0 ? avg_gpu < 10.5 && g_dyn_good >= 4 : now >= g_dyn_probe_at && g_dyn_good >= 2 * (int)g_dyn_probe_wait;
        if (room) { g_dyn = fmin(1.0, g_dyn + 0.05); g_dyn_good = 0; g_dyn_last_raise = now; g_dyn_probe_at = now + g_dyn_probe_wait; }
    }
    g_dyn = round(g_dyn * 20) / 20;
    if (g_dyn != prev) {
        g_dyn_cool_until = now + 1.5;
        LOG("[dynres] %.2f -> %.2f (frame %.1f ms, gpu %.1f ms)\n", prev, g_dyn, avg_dt, avg_gpu);
    }
}

double output_scale_dynamic_factor(void) { return g_dyn; }

static double g_shape = 1.0;  // the last frame's image shape (its aspect / 16:9; 1 = not reshaped)
double output_scale_shape(void) { return g_shape; }

static double g_last[4];  // the last frame's render size (1920x1080 scaled) and window size (runtime/bench.c)
void output_scale_last(double *w, double *h, double *dw, double *dh) {
    *w = g_last[0], *h = g_last[1], *dw = g_last[2], *dh = g_last[3];
}

void output_scale(double dw, double dh, bool reshape_allowed, double now, double gpu_ms, OutScale *o) {
    double fit = fmin(dw / 1920.0, dh / 1080.0);
    static double forced = -1, wide_test = -1;
    if (forced < 0) forced = getenv("LARECOMP_SCALE") ? atof(getenv("LARECOMP_SCALE")) : 0;
    if (wide_test < 0) wide_test = getenv("LARECOMP_WIDE_TEST") ? atof(getenv("LARECOMP_WIDE_TEST")) : 0;
    double shape = wide_test > 0 ? wide_test : (dw / dh) / (16.0 / 9.0);
    // the game's own shape for the image (SMM2's native view: the view's aspect, kept to the area's size), else the
    // window's (runtime/game_hooks.c)
    extern double widescreen_shape(double window_shape);
    if (reshape_allowed && wide_test <= 0) shape = widescreen_shape(shape);
    bool reshape = reshape_allowed && shape > 0 && fabs(shape - 1.0) > 0.005;
    if (!reshape) shape = 1.0;
    // the box the image goes into: the window, or the part of it in the image's shape (bars on one axis)
    double bw = dw, bh = dh;
    if (reshape) {
        double a = 16.0 / 9.0 * shape;
        if (dw / dh > a) bw = dh * a; else bh = dw / a;
    }
    // render height in units of the Switch's 1080 lines
    double h;
    int mode = g_settings.res_mode;
    if (forced > 0) h = forced;
    else if (mode >= 1 && mode <= 8) h = mode;
    else {
        h = reshape ? bh / 1080.0 : fit;  // Match display
        if (mode == RES_DYNAMIC) { dyn_update(now, gpu_ms); h *= g_dyn; }
        else if (mode == RES_Q75) h *= 0.75;
        else if (mode == RES_Q25) h *= 0.25;
        else if (mode == RES_Q50) h *= 0.5;
    }
#if defined(__APPLE__) && TARGET_OS_IPHONE
    // iPhone / iPad: Match display and its fractions render at most 2160 lines (4K). The device's own screens are
    // below it; a TV on iPadOS 27 can report twice its size (runtime/ui/tvout_ios.mm), and 4x ran out of memory.
    if (forced <= 0 && !(mode >= 1 && mode <= 8)) h = fmin(h, 2.0);
    {   // an iPhone's picture on a TV: at most 1080 lines, whatever the setting; MetalFX scales it up to the TV
        // (a 1440p monitor at 1.4x kept the phone's GPU at 14 of 16.7 ms a frame, and slowed down once it was warm)
        extern float tvout_render_cap(void);  // runtime/ui/tvout_ios.mm: 0 when there's no cap
        float cap = tvout_render_cap();
        if (cap > 0 && forced <= 0) h = fmin(h, cap);
    }
#endif
    h = fmax(h, 0.1);  // (.25x of a small window)
    // Screen fit: how far past Fit the image is scaled (1 = Fit; Fill = the scale that covers the window)
    double zoom = 1.0;
    // (not while the game reshapes: its view already has the window's shape, or its own with bars that stay)
    if (!reshape_allowed && wide_test <= 0 && g_settings.screen_fit != FIT_FIT && fit > 0) {
        double cover = fmax(dw / 1920.0, dh / 1080.0) / fit;
        zoom = g_settings.screen_fit == FIT_FILL ? cover : 1.0 + (cover - 1.0) / 2.0;
        if (zoom < 1.001) zoom = 1.0;  // (a 16:9 window: nothing to fill)
    }
    if (forced <= 0 && !(mode >= 1 && mode <= 8)) h *= zoom;  // Match display & co.: sharp at the zoomed size
    double sx = h * shape, sy = h;
    double cap = fmin(MAX_TEX / (1920.0 * sx), MAX_TEX / (1080.0 * sy));
    if (cap < 1.0) { sx *= cap; sy *= cap; }
    // Chosen scales (not a forced test scale) go down to a multiple of 0.2 on each axis: then the game's render
    // targets (1920x1080, 1600x900 and their halves and quarters) all scale to whole pixels. At scales like 1.075 or
    // 1.43 they don't, the rounded allocations drift apart by a fraction of a pixel, and 3D World's characters, drawn
    // in their own layer and laid over the course by depth, showed the course through them in spots (the iPad's
    // 1.43 x 1.91, owner 2026-10-21; seen on the Mac at 1.075, 1.43 and 1.45; clean at 1.2, 1.4, 1.6, 1.8, 2)
    // Match display on a 16:9 screen goes to the nearest multiple instead: rounding down rendered 1440p at 1.2
    // (2304x1296) and stretched it 1.11x, blurrier than 1x (#92); 1.4 (2688x1512) shrinks a little and stays sharp.
    // (A true 1.333 can't keep the 1600x900 targets whole.) Reshaped screens (the iPad, ultrawides) keep rounding
    // down: there it is a performance choice.
    if (forced <= 0) {
        bool nearest = mode == RES_MATCH && !reshape && zoom == 1.0;
        double rx = (nearest ? round(sx * 5.0) : floor(sx * 5.0 + 1e-6)) / 5.0;
        double ry = (nearest ? round(sy * 5.0) : floor(sy * 5.0 + 1e-6)) / 5.0;
        if (1920.0 * rx > MAX_TEX || 1080.0 * ry > MAX_TEX)  // (rounded up past the texture limit: down after all)
            rx = floor(sx * 5.0 + 1e-6) / 5.0, ry = floor(sy * 5.0 + 1e-6) / 5.0;
        sx = fmax(0.2, rx);
        sy = fmax(0.2, ry);
        // Reshaped, the two scales stay apart (the renderers tell the reshaped targets, whose 2D UI goes into a 16:9
        // box, by their scales differing): rounded to the same step, the image's narrower axis goes a step down
        if (reshape && sx == sy) {
            if (shape < 1.0) { if (sx > 0.2) sx -= 0.2; else sy += 0.2; }
            else { if (sy > 0.2) sy -= 0.2; else sx += 0.2; }
        }
    }
    o->sx = sx; o->sy = sy; o->shape = shape;
    g_shape = shape;
    g_last[0] = 1920.0 * sx, g_last[1] = 1080.0 * sy, g_last[2] = dw, g_last[3] = dh;
    // where the image goes in the window: its box when reshaped (the whole window unless the game's shape differs),
    // else a fitted 16:9 box
    if (reshape) { o->vw = bw; o->vh = bh; }
    else { o->vw = 1920.0 * fit * zoom; o->vh = 1080.0 * fit * zoom; }
    if (wide_test > 0) {
        double f2 = fmin(dw / (1920.0 * wide_test), dh / 1080.0);
        o->vw = 1920.0 * wide_test * f2; o->vh = 1080.0 * f2;
    }
    o->vx = (dw - o->vw) / 2; o->vy = (dh - o->vh) / 2;
}

void output_clip_to_window(double dw, double dh, bool flip, double *vx, double *vy, double *vw, double *vh, float crop[4]) {
    if (*vw <= 0 || *vh <= 0) return;
    double x0 = fmax(*vx, 0), y0 = fmax(*vy, 0), x1 = fmin(*vx + *vw, dw), y1 = fmin(*vy + *vh, dh);
    if (x0 <= *vx && y0 <= *vy && x1 >= *vx + *vw && y1 >= *vy + *vh) return;  // (inside the window: as it is)
    if (x1 <= x0 || y1 <= y0) return;
    double ux = (x0 - *vx) / *vw, uy = (flip ? *vy + *vh - y1 : y0 - *vy) / *vh, uw = (x1 - x0) / *vw, uh = (y1 - y0) / *vh;
    crop[0] += (float)(ux * crop[2]), crop[1] += (float)(uy * crop[3]);
    crop[2] = (float)(uw * crop[2]), crop[3] = (float)(uh * crop[3]);
    *vx = x0, *vy = y0, *vw = x1 - x0, *vh = y1 - y0;
}
