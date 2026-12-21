// Native view (Display tab "Native view (experimental)", smm2.ini native_view=1, off by default; #151, #123): on a
// screen that isn't 16:9 (the iPhone Duo's inner display, an iPad, a 16:10 Mac, ultrawides) the course is shown in
// the screen's own shape, not as a 16:9 picture with bars. No game code changes (research/native-aspect.md):
//
//   - The course camera reads its view size from a runtime field, the camera holder H = *(main+0x2c55080):
//     +0x70 / +0x74 = 384 x 216 (world px). The camera, its limits, the play field's projection, actor visibility
//     and tile drawing all follow it. Each frame, on the game's thread before its update (runtime/hle/input.c
//     game_view_tick), it is set to a size that holds the Switch's 384 x 216 and has the screen's shape:
//     w = max(384, 216 * A), h = max(216, 384 / A) for a screen of aspect A. H is made again for each scene, so the
//     write is repeated (a value the game set itself, not 384 x 216 or ours, is left alone).
//   - The renderers' reshape path (runtime/nvn/output_scale.c; Link's Awakening's widescreen) allocates the game's
//     1920 x 1080 targets in that shape (widescreen_shape: w / h over 16:9) and shows the image in a box of that
//     shape in the window: the whole window, or with bars on one axis (below).
//   - Small areas: per axis the view is at most the area's size (H's camera: area index at +0xa8 of *(H+0xc0); the
//     area rects at *(main+0x2a692c8)+0x28+8*i: +4 left, +8 bottom, +0xc right, +0x10 top), so a 24-tile vertical
//     area on an ultrawide screen shows bars left and right instead of what lies past its edges. Low-camera areas
//     (horizontal, boundary type != 0 in the area's header: *(main+0x2a67b70)+0x28 -> course, + i*0x2dee0 + 0x210,
//     +2 boundary type, +3 orientation) count as tall as their rect, like any other: the Switch's camera stops at
//     216 + 16 there (camera.md 5.2) and nothing is built above 13.5 tiles, but the rows above it are the area's own
//     sky and background, so a taller view shows them instead of bars (an iPad's SMW title, 100 Mario courses). That
//     band, above the line the Switch's view stops at, fades to black toward the image's top (widescreen_band_fade):
//     a 2D background repeats its top there.
//   - Layouts (the HUD, the title's logo, pause menus, course cards, fades) are drawn into the scene image by the
//     game's 2D UI shaders: those draws go into the image's centred 16:9 box (widescreen_box_draw), so they keep
//     their proportions.
//
// Where it applies: all course play (PlayInfo *(*(main+0x2c57d58)+0x30) +0x10 mode 2: My Courses, Story mode, Super
// Worlds, Course World and downloaded courses, clear checks, Endless and 100 Mario, events; one player or local co-op
// on one screen) and the title screen's course (mode 1 / 6). Kept 16:9 only where a different view would break
// something, because what is active in a course follows the view (enemies outside the 16:9 view wake and move):
// online multiplayer (the course's play mode, *(main+0x2a6bcd0)+0xe0, is 2, or Network Play's sub-modes 0xc..0xe,
// 0x13: each device simulates the course, a wider view would put them out of step), play recordings
// (RECOMP_PLAY_RECORD) and replays / pad scripts (RECOMP_PAD_SCRIPT: an input recording replays only in the view it
// was made in), and the benchmark (RECOMP_BENCH: its numbers are compared across machines). The Course Maker and the
// menus stay 16:9 for now.
//
// 100 Mario's ending (its rescue scene, host-drawn: mods/smm1/flow.c) fills the screen too: native_view_screen_shape.
//
// Screen fit: while the native view is showing, Fit / Zoom / Fill don't apply (nothing to fit: the image already
// has the screen's shape; in a small area the bars stay, no zoom). While the setting is on, the on-screen controls
// always go over the picture (runtime/ui/touchpad.mm), on the 16:9 screens too: in the bars there, over the picture
// on the title and in courses, they jumped from screen to screen.
//
// Tests: RECOMP_NATIVE_VIEW=0/1 overrides the setting; RECOMP_NATIVE_VIEW_TEST=1 lets a pad script (a test's walk,
// not a replay) keep it; RECOMP_NATIVE_VIEW_LOG=1 logs each change.
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../runtime/settings.h"
#include "mods/mod.h"

#define CAMERAS MAIN_ADDR(0x2c55080)     // H: +0x70 / +0x74 view size, +0xc0 the first camera (+0xa8 its area)
#define GPM MAIN_ADDR(0x2c57d58)         // *: +0x30 PlayInfo (+0x10 mode, +0x14 sub-mode)
#define PLAY_STATE MAIN_ADDR(0x2a6bcd0)  // *: +0xe0 the course's play mode (0 one player, 1 local, 2 online)
#define AREA_RECTS MAIN_ADDR(0x2a692c8)  // *: +0x28 + 8 * area -> rect (+4 left, +8 bottom, +0xc right, +0x10 top)
#define COURSE MAIN_ADDR(0x2a67b70)      // *: +0x28 -> the course file; + area * 0x2dee0 + 0x210: the area's header
#define BASE_W 384.0f
#define BASE_H 216.0f
#define LOW_CAMERA_H 232.0f  // (a low-camera area's line: the Switch's camera stops at 216 + 16 above its bottom)

extern uint64_t renderer_present_count(void);
void output_scale_last(double *w, double *h, double *dw, double *dh);  // runtime/nvn/output_scale.c
bool bridge_endless_course(void);                                       // mods/bridge.c
bool coop_in_course(void);                                              // mods/coop.c

static bool readable(uint64_t p, uint64_t n) { return p >= GUEST_LO && p + n <= GUEST_HI && p + n > p; }
static uint64_t ptr_at(uint64_t a) { return readable(a, 8) ? g64(a) : 0; }
static float f32_at(uint64_t a) { float f; uint32_t w = g32(a); memcpy(&f, &w, 4); return f; }
static void f32_put(uint64_t a, float f) { uint32_t w; memcpy(&w, &f, 4); *(volatile uint32_t *)(uintptr_t)a = w; }

// What the present thread reads (set on the game's thread)
static _Atomic bool g_on;
static _Atomic float g_w = BASE_W, g_h = BASE_H;
static _Atomic bool g_maker;  // (the scene is the Course Maker)
static _Atomic bool g_play;   // (course play or test play: its HUD goes to the image's corners)
static _Atomic bool g_title;  // (the title screen: its course's HUD goes to the image's top corners)
static _Atomic float g_band;  // (a low-camera area's band above the Switch's view: its lower edge, share of the image from its top; 0 none)
static _Atomic float g_fill_t, g_fill_b = 1;  // (the Switch's 216-row window in the image: shares from its top)
static _Atomic bool g_fill_ok;                // (a flat 2D background in course play, not a low-camera area)
static _Atomic float g_fill_v[4];              // (the view in world units then: left, bottom, width, height)
static bool s_flat;                           // (area_size: the course's style draws a flat 2D background)
// Background fill Zoomed, where the 2D background is drawn (game_view_tick sets it, the background camera's hooks in
// native_view_after read it; both on the game's thread): on, the area's bottom, the orthographic half sizes (world
// units: whole target pixels per art pixel) and how far the background's camera moves per unit the view moves
static struct { bool on; float ab, half_w, half_h, kx, ky; } s_zoom;
static _Atomic bool g_zoom_cam;  // (s_zoom.on, for the renderers: no Zoomed redraw then)
static bool s_play, s_title;  // (scene_allows: the scene is course play or test play / the title)

static int env_int(const char *k, int def) { const char *e = getenv(k); return e && *e ? atoi(e) : def; }

// Background fill (Screen & Sound > Background fill, ini bg_fill; RECOMP_BG_FILL=repeat|zoom|mirror overrides it
// for tests): read each frame, so a change applies at once
static int fill_mode(void) {
    static int forced = -2;
    if (forced == -2) {
        const char *e = getenv("RECOMP_BG_FILL");
        forced = -1;
        for (int i = 0; e && *e && i < N_BGFILL; i++) if (!strcmp(e, g_bgfill_keys[i])) forced = i;
    }
    int m = forced >= 0 ? forced : g_settings.bg_fill;
    return m >= 0 && m < N_BGFILL ? m : BGFILL_REPEAT;
}
// Top of low areas (Screen & Sound, ini low_area; RECOMP_LOW_AREA=fade|show for tests): true, a low-camera area's band
// is shown, filled as Background fill says, instead of faded - where the renderer can fill it (Metal; the others keep
// the fade)
extern bool renderer_bg_fill_supported(void);  // (runtime/nvn/renderer.m; a weak false in runtime/game_hooks.c)
static bool low_area_shown(void) {
    static int forced = -2;
    if (forced == -2) {
        const char *e = getenv("RECOMP_LOW_AREA");
        forced = -1;
        for (int i = 0; e && *e && i < N_LOWAREA; i++) if (!strcmp(e, g_lowarea_keys[i])) forced = i;
    }
    return (forced >= 0 ? forced : g_settings.low_area) == LOWAREA_SHOW && renderer_bg_fill_supported();
}

bool game_native_view_supported(void) { return true; }

static bool setting_on(void) {
    static int forced = -2;
    if (forced == -2) forced = env_int("RECOMP_NATIVE_VIEW", -1);
    return forced >= 0 ? forced != 0 : g_settings.native_view;
}

// Runs that must stay 16:9: play recordings, replays, the benchmark
static bool run_locked(void) {
    static int locked = -1;
    if (locked < 0) {
        bool pad = getenv("RECOMP_PAD_SCRIPT") && *getenv("RECOMP_PAD_SCRIPT") && !env_int("RECOMP_NATIVE_VIEW_TEST", 0);
        locked = pad || (getenv("RECOMP_PLAY_RECORD") && *getenv("RECOMP_PLAY_RECORD")) ||
                 (getenv("RECOMP_BENCH") && *getenv("RECOMP_BENCH"));
        if (locked) LOG("[view] native view: 16:9 in this run (a recording, replay or benchmark)\n");
    }
    return locked;
}

// The host-drawn screen that fills a Wide view too, the 100 Mario ending (mods/smm1/flow.c: its rescue scene shows
// more of its stage, the credits stay SMM1's frame on black): the window's shape (w / h), 0 while the setting is off
// or the run is kept 16:9. SMM1's other screens (select, map, card) stay 16:9.
double native_view_screen_shape(void) {
    if (!setting_on() || run_locked()) return 0;
    double rw, rh, dw = 0, dh = 0;
    output_scale_last(&rw, &rh, &dw, &dh);
    return dw > 0 && dh > 0 ? dw / dh : 0;
}

// The scene allows the native view: 0 no (and why, for the log), 1 yes. Every course play is allowed, whatever the
// course's source (My Courses, Story, Super Worlds, Course World and downloaded courses, clear checks, Endless and 100
// Mario, events: the owner, 2026-12-16: "non competitive as its community servers") and local co-op on one screen;
// not online multiplayer (each device simulates the course, and what is active follows the view: a wider view on one
// device would make the devices go out of step) nor, for now, the Course Maker (stage 4).
static bool sub_is_maker(uint32_t sub) { (void)sub; return true; }
static int scene_allows(const char **why) {
    uint64_t gpm = ptr_at(GPM), pi = gpm ? ptr_at(gpm + 0x30) : 0;
    if (!pi || !readable(pi + 0x10, 8)) { *why = "no scene"; return 0; }
    uint32_t mode = g32(pi + 0x10), sub = g32(pi + 0x14);
    s_play = (mode == 1 && sub == 5) || mode == 2;
    s_title = mode == 1 && sub == 6;
    if (mode == 1 && sub == 6) { *why = "title"; return 1; }
    if (mode == 1 && sub == 5) { *why = "test play"; return 1; }  // (the Course Maker's Play)
    if (mode == 0 && sub_is_maker(sub)) { *why = "Course Maker"; return 2; }
    if (mode != 2) {
        static char buf[48];
        snprintf(buf, sizeof buf, "not course play (mode %u sub %#x)", mode, sub);
        *why = buf;
        return 0;
    }
    uint64_t ps = ptr_at(PLAY_STATE);
    uint32_t play_mode = ps && readable(ps + 0xe0, 4) ? g32(ps + 0xe0) : 0;
    if (play_mode == 2 || (sub >= 0xc && sub <= 0xe) || sub == 0x13) { *why = "online multiplayer"; return 0; }
    *why = play_mode == 1 || coop_in_course() ? "local multiplayer"
         : bridge_endless_course() || sub == 0xf ? "Endless / 100 Mario"
         : sub == 7 ? "My Courses" : sub == 8 ? "downloaded course" : sub == 9 ? "Course World"
         : sub == 0xa || sub == 0xb ? "clear check" : sub == 0x10 || sub == 0x11 ? "Story mode"
         : sub == 0x14 ? "event course" : sub >= 0x15 && sub <= 0x19 ? "Super World" : "course play";
    return 1;
}

// The current area's size (world px), its bottom and whether it's a low-camera one, and its header in the course
// (*head, 0 if not found); false: not known
static bool area_size(uint64_t H, float *w, float *h, float *bottom, bool *low, uint64_t *head) {
    uint64_t cam = ptr_at(H + 0xc0);
    if (!cam || !readable(cam + 0xa8, 4)) return false;
    uint32_t i = g32(cam + 0xa8);
    if (i > 1) i = 0;  // (as the camera's own limits do)
    uint64_t rects = ptr_at(AREA_RECTS), r = rects ? ptr_at(rects + 0x28 + 8 * i) : 0;
    if (!r || !readable(r + 4, 16)) return false;
    float l = f32_at(r + 4), b = f32_at(r + 8), rt = f32_at(r + 0xc), t = f32_at(r + 0x10);
    if (!(rt - l > 0 && t - b > 0)) return false;
    *w = rt - l, *h = t - b, *bottom = b, *low = false, *head = 0;
    s_flat = false;
    // (horizontal, boundary type != 0: from the course's copies at +0x40 / +0x48 whose header has this area's right and
    // top, else from +0x28's. +0x28's type isn't the course's in play: the game sets it to 0 some 12 frames into a
    // low-camera course [obs: a low-camera course booted into play, 2026-12-17], and after a low-camera title course
    // a course that isn't one had 1 there (its band faded the top of an SMW course to black at 4:3) [obs: copies
    // logged, 2026-12-17]; the other copies keep the course's)
    uint64_t course = ptr_at(COURSE);
    static const int copies[] = {0x40, 0x48, 0x28};
    for (int k = 0; k < 3 && course; k++) {
        uint64_t file = ptr_at(course + copies[k]), hd = file ? file + i * 0x2dee0ull + 0x210 : 0;
        if (!hd || !readable(hd, 0x2dee0)) continue;
        if (k < 2 && ((float)g32(hd + 8) != rt || (float)g32(hd + 0xc) != t)) continue;
        *low = g8(hd + 3) == 0 && g8(hd + 2) != 0, *head = hd;
        // (the course header's game style, at +0xf1 of the header that starts 0x10 into the copy: "M1", "M3", "MW"
        // draw a flat 2D background; "WU" and "3W" a 3D one, which a taller view widens into more scene, no repeat)
        uint64_t st = file + 0x10 + 0xf1;
        s_flat = g8(st) == 'M' && (g8(st + 1) == '1' || g8(st + 1) == '3' || g8(st + 1) == 'W');
        if (env_int("RECOMP_NATIVE_VIEW_LOG", 0)) {
            static uint16_t last;
            uint16_t sv = (uint16_t)(g8(st) | g8(st + 1) << 8);
            if (sv != last) last = sv, LOG("[view] course style %c%c%s\n", g8(st), g8(st + 1), s_flat ? " (flat background)" : "");
        }
        break;
    }
    return true;
}

// The title's course shown no wider than it is built: the SMB1 underground title (romfs title_course_data_02) has
// blocks on its first screen only - 24 columns round the logo, then 48 empty ones on a black background - and at
// 21:9 the right quarter of the image was black. On the title the view's width is cut back to the last column with
// ground or a part in it, counted from the view's left (never below the Switch's 384). Only the width: a screen
// taller than 16:9 (4:3, the Duo) keeps its full view, no bars; one wider shows bars at the sides. The other titles
// are built on past their views [obs: the ten title courses' columns 24-31, 2026-12-17].
static float title_built_w(uint64_t H, uint64_t head, float w) {
    uint64_t V = ptr_at(H + 0x88);
    if (w <= BASE_W || !head || !V || !readable(V + 0xc, 4)) return w;
    float left = f32_at(V + 0xc);
    int c0 = (int)floorf(left / 16) + (int)(BASE_W / 16), c1 = (int)ceilf((left + w) / 16) - 1, last = c0 - 1;
    uint32_t ng = g32(head + 0x3c), no = g32(head + 0x1c);
    if (c1 < c0 || ng > 4000 || no > 2600) return w;
    for (uint32_t j = 0; j < ng && last < c1; j++) {  // (ground: 4 bytes each at +0x247a4, x in columns)
        int x = g8(head + 0x247a4 + 4 * j);
        if (x >= c0 && x <= c1 && x > last) last = x;
    }
    for (uint32_t j = 0; j < no && last < c1; j++) {  // (parts: 0x20 bytes each at +0x48, x its centre in tenths of a px, +0xa width)
        uint64_t o = head + 0x48 + 0x20ull * j;
        float x = (float)(int32_t)g32(o) / 10, hw = g8(o + 0xa) * 8.0f;
        int r = (int)ceilf((x + hw) / 16) - 1;
        if (x - hw < (c1 + 1) * 16.0f && r >= c0 && r > last) last = r < c1 ? r : c1;
    }
    return last >= c1 ? w : fmaxf(BASE_W, (last + 1) * 16.0f - left);
}

void game_view_tick(void) {
    static uint64_t last_H;
    static float put_w, put_h;  // what was written into last_H
    static char last_state[96];
    uint64_t H = ptr_at(CAMERAS);
    const char *why = "off";
    bool on = false;
    float w = BASE_W, h = BASE_H, aw = 0, ah = 0, ab = 0, band = 0;
    bool low = false;
    int allow = 0;
    double rw, rh, dw = 0, dh = 0;
    output_scale_last(&rw, &rh, &dw, &dh);
    double A = dw > 0 && dh > 0 ? dw / dh : 16.0 / 9.0;
    if (!setting_on()) why = "setting off";
    else if (run_locked()) why = "recording / replay / benchmark";
    else if (!H || !readable(H + 0x70, 8)) why = "no camera";
    else if ((allow = scene_allows(&why))) {
        w = fmaxf(BASE_W, (float)(BASE_H * A)), h = fmaxf(BASE_H, (float)(BASE_W / A));
        uint64_t head;
        if (area_size(H, &aw, &ah, &ab, &low, &head)) {
            w = fminf(w, fmaxf(BASE_W, aw)), h = fminf(h, fmaxf(BASE_H, ah));
            if (s_title) w = title_built_w(H, head, w);
        }
        on = true;  // (16:9 after all - a 16:9 screen, a 24-tile area on a wide one - is still the native view: no Zoom)
        if (fabsf(w / h - BASE_W / BASE_H) < 0.005f * (BASE_W / BASE_H)) w = BASE_W, h = BASE_H;
    }
    if (H != last_H) last_H = H, put_w = put_h = 0;
    if (H && readable(H + 0x70, 8)) {
        float cw = f32_at(H + 0x70), ch = f32_at(H + 0x74);
        bool ours = (cw == BASE_W && ch == BASE_H) || (cw == put_w && ch == put_h);
        if (ours && (cw != w || ch != h)) { f32_put(H + 0x70, w), f32_put(H + 0x74, h); put_w = w, put_h = h; }
        else if (!ours) on = false, why = "the game's own view size";  // (left alone)
        // The course camera's own view-size object (*(camera + 0x1f8): +0x18 / +0x1c and +0x20 / +0x24) takes H's
        // size when the camera is reset (course start, each area change) and the camera follows it from then on: a
        // reset that came before this frame's write (a pipe into a sub-area) kept the old size, and the view object
        // then zoomed by its ratio to H's (a 504-wide view in a 384-wide vertical area). Kept equal to H's size.
        uint64_t cam = ptr_at(H + 0xc0), vs = cam ? ptr_at(cam + 0x1f8) : 0;
        if (ours && vs && readable(vs + 0x18, 16))
            for (int k = 0x18; k <= 0x20; k += 8) {
                float vw = f32_at(vs + k), vh = f32_at(vs + k + 4);
                bool known = (vw == BASE_W && vh == BASE_H) || (vw == cw && vh == ch) || (vw == put_w && vh == put_h);
                if (known && (vw != w || vh != h)) f32_put(vs + k, w), f32_put(vs + k + 4, h);
            }
    }
    atomic_store(&g_w, w), atomic_store(&g_h, h), atomic_store(&g_on, on), atomic_store(&g_maker, on && allow == 2);
    atomic_store(&g_play, on && allow == 1 && s_play);
    atomic_store(&g_title, on && allow == 1 && s_title);
    if (on && low && h > LOW_CAMERA_H) {  // (the band above a low-camera area's line, from the view: bottom +0x10, top +0x18)
        uint64_t V = ptr_at(H + 0x88);
        if (V && readable(V + 0xc, 16)) {
            float vb = f32_at(V + 0x10), vt = f32_at(V + 0x18);
            if (vt - vb > LOW_CAMERA_H) band = fminf(1, fmaxf(0, (vt - (ab + LOW_CAMERA_H)) / (vt - vb)));
        }
    }
    // (Top of low areas: Show background - no fade; a flat background's band is filled from the line, below)
    bool low_shown = low && band > 0 && low_area_shown();
    atomic_store(&g_band, low_shown ? 0 : band);
    {   // (Background fill) The rows past the art: a flat 2D background is drawn for the Switch's 216-row view and
        // wraps, so a taller view shows its other end again [obs: SMW underground / castle / ghost house / forest at
        // 4:3, 2026-12-18]. The Switch's window in our view: at the area's bottom or top when ours is clamped there
        // (so is the Switch's), else centred. In a low-camera area whose band is shown: the band above its line.
        float ft = 0, fb = 1;
        uint64_t V0 = on && s_flat && H ? ptr_at(H + 0x88) : 0;
        if (V0 && readable(V0 + 0xc, 16)) {
            float l = f32_at(V0 + 0xc), b = f32_at(V0 + 0x10), r = f32_at(V0 + 0x14), t = f32_at(V0 + 0x18);
            atomic_store(&g_fill_v[0], l), atomic_store(&g_fill_v[1], b);
            atomic_store(&g_fill_v[2], r - l), atomic_store(&g_fill_v[3], t - b);
        }
        uint64_t V = !low ? V0 : 0;
        if (V && readable(V + 0xc, 16) && ah > 0) {
            float vb = f32_at(V + 0x10), vt = f32_at(V + 0x18), at = ab + ah;
            if (vt - vb > BASE_H + 1 && ah >= BASE_H) {
                float sb = vb <= ab + 0.5f ? ab : vt >= at - 0.5f ? at - BASE_H : (vb + vt - BASE_H) * 0.5f;
                sb = fminf(fmaxf(sb, ab), at - BASE_H);
                ft = fminf(1, fmaxf(0, (vt - (sb + BASE_H)) / (vt - vb))), fb = 1 - fminf(1, fmaxf(0, (sb - vb) / (vt - vb)));
            }
        }
        if (low_shown) ft = band, fb = 1;
        atomic_store(&g_fill_t, ft), atomic_store(&g_fill_b, fb);
        bool fill_ok = on && s_flat && (s_play || s_title) && (low ? low_shown : band == 0) && (ft > 0.001f || fb < 0.999f);
        atomic_store(&g_fill_ok, fill_ok);
        // Zoomed: the background is drawn enlarged where it is drawn - its orthographic projection shrunk to whole
        // target pixels per art pixel, the fewest that fill the image's height with the Switch's 216 rows (across:
        // the nearest to the same scale) - and its camera moves that much slower than the view, so on the screen it
        // scrolls as with Wide view off (the course is the same size on the screen; the art is bigger). Its camera
        // is pinned to the Switch's at the area's bottom (left: the course's start), so the art's rows past its own
        // 216 never show: at the bottom the Switch's window, above it less than the Switch's camera climbs. Only
        // where the renderer draws Background fill (Metal): Vulkan keeps Repeat.
        s_zoom.on = false;
        if (fill_ok && fill_mode() == BGFILL_ZOOM && renderer_bg_fill_supported() && !env_int("RECOMP_BG_ZOOM_REDRAW", 0) &&
            h > BASE_H + 1 && rw > 0 && rh > 0) {
            float ny = ceilf((float)rh / BASE_H - 0.001f), ppx = (float)rw / w, ppy = (float)rh / h;
            float nx = fmaxf(1, roundf(ny * ppx / ppy));
            s_zoom.on = true, s_zoom.ab = ab;
            s_zoom.half_w = (float)rw / (2 * nx), s_zoom.half_h = (float)rh / (2 * ny);
            s_zoom.kx = ppx / nx, s_zoom.ky = ppy / ny;
        }
        atomic_store(&g_zoom_cam, s_zoom.on);
        if (env_int("RECOMP_NATIVE_VIEW_LOG", 0) > 1 && renderer_present_count() % 50 == 0)
            LOG("[view] fill window %.3f-%.3f%s%s%s%s%s\n", (double)ft, (double)fb, s_flat ? " flat" : "", low ? " low" : "",
                low_shown ? " shown" : "", s_play ? " play" : "", s_title ? " title" : "");
    }
    if (env_int("RECOMP_NATIVE_VIEW_LOG", 0) > 1 && H && renderer_present_count() % 50 == 0) {  // (tests: the view)
        uint64_t V = ptr_at(H + 0x88);
        if (V && readable(V + 0x0c, 16))
            LOG("[view] frame %llu: H %gx%g view %g,%g-%g,%g\n", (unsigned long long)renderer_present_count(),
                (double)f32_at(H + 0x70), (double)f32_at(H + 0x74), (double)f32_at(V + 0xc), (double)f32_at(V + 0x10),
                (double)f32_at(V + 0x14), (double)f32_at(V + 0x18));
        if (readable(H + 0x7d, 1) && g8(H + 0x7d)) {  // (several views: multiplayer)
            char line[1024]; int o = snprintf(line, sizeof line, "[view]   multi: idx %u %u %u %u;", g32(H + 0xb0),
                                              g32(H + 0xb4), g32(H + 0xb8), g32(H + 0xbc));
            for (int k = 0; k < 5; k++) {
                uint64_t Vk = ptr_at(H + 0x88 + 8 * k);
                if (Vk && readable(Vk + 0xc, 16))
                    o += snprintf(line + o, sizeof line - o, " V%d %g,%g-%g,%g", k, (double)f32_at(Vk + 0xc),
                                  (double)f32_at(Vk + 0x10), (double)f32_at(Vk + 0x14), (double)f32_at(Vk + 0x18));
            }
            for (int k = 0; k < 4; k++) {
                uint64_t ck = ptr_at(H + 0xc0 + 8 * k), vk = ck ? ptr_at(ck + 0x1f8) : 0;
                if (vk && readable(vk + 0x18, 16))
                    o += snprintf(line + o, sizeof line - o, " cam%d %#llx vs %gx%g %gx%g", k, (unsigned long long)ck,
                                  (double)f32_at(vk + 0x18), (double)f32_at(vk + 0x1c), (double)f32_at(vk + 0x20),
                                  (double)f32_at(vk + 0x24));
            }
            LOG("%s\n", line);
        }
        if (env_int("RECOMP_NATIVE_VIEW_LOG", 0) > 2) {
            uint64_t objs[4] = {V, ptr_at(H + 0xc0), ptr_at(ptr_at(H + 0xc0) + 0x1f8), H};
            for (int k = 0; k < 4; k++) {
                if (!objs[k] || !readable(objs[k], 0x400)) continue;
                char line[4096]; int o = snprintf(line, sizeof line, "[view] dump %d:", k);
                for (int q = 0; q < (k == 1 ? 0x300 : 0x100); q += 4) {
                    float fv = f32_at(objs[k] + q);
                    if (fv != 0 && fabsf(fv) > 1e-3f && fabsf(fv) < 1e5f) o += snprintf(line + o, sizeof line - o, " %x:%g", q, (double)fv);
                }
                LOG("%s\n", line);
            }
        }
    }
    char state[96];
    snprintf(state, sizeof state, "%s %s %.0fx%.0f", on ? "on" : "16:9", why, (double)w, (double)h);
    if (strcmp(state, last_state)) {
        snprintf(last_state, sizeof last_state, "%s", state);
        if (on || env_int("RECOMP_NATIVE_VIEW_LOG", 0) || setting_on())
            LOG("[view] frame %llu: %s (screen %.3f, area %.0fx%.0f%s)\n", (unsigned long long)renderer_present_count(),
                state, A, (double)aw, (double)ah, low ? " low camera" : "");
    }
}

// ---- the 3D cameras (game code hooks: games/smm2/mods/native_view.py), on the game thread
// 3D World's play field and the 3D backgrounds (NSMBU, 3D World) are perspective cameras updated by main+0x132ee70.
// Their aspect is a constant 16:9 and their zoom is the view rect's width over 384, so with a taller view they drew a
// 16:9 picture stretched to the view's shape. In the view's shape: aspect = w / h; the field's zoom (its distance)
// times h / 216, so its visible plane is w x h; the background's vertical field of view widened to tan(fov / 2) * h /
// 216, so it keeps the 16:9 picture's scale and a taller view shows more of it.
static bool view_size(float *w, float *h) {
    if (!atomic_load(&g_on)) return false;
    uint64_t H = ptr_at(CAMERAS);
    if (!H || !readable(H + 0x70, 8)) return false;
    *w = f32_at(H + 0x70), *h = f32_at(H + 0x74);
    return *w >= BASE_W * 0.5f && *h >= BASE_H * 0.5f && *w < 8192 && *h < 8192;
}
static void put_s(Cpu *c, int r, float f) { uint32_t w; memcpy(&w, &f, 4); c->v[r] = w; }
static float get_s(Cpu *c, int r) { float f; uint32_t w = (uint32_t)c->v[r]; memcpy(&f, &w, 4); return f; }

void native_view_after(Cpu *c, uint64_t addr) {
    float w, h;
    if (!view_size(&w, &h) || (w == BASE_W && h == BASE_H)) return;
    uint32_t off = (uint32_t)(addr - MAIN_ADDR(0));
    static int other = -2, log3d = -1;
    if (other == -2) other = env_int("RECOMP_NATIVE_VIEW_3D", 0), log3d = env_int("RECOMP_NATIVE_VIEW_LOG", 0);
    if (log3d) {
        static uint32_t seen[16];
        static int nseen;
        bool found = false;
        for (int i = 0; i < nseen && !found; i++) found = seen[i] == off;
        if (!found && nseen < 16) {
            seen[nseen++] = off;
            LOG("[view] 3D hook main+%#x first hit (x19 %#llx, frame %llu)\n", off, (unsigned long long)c->x[19],
                (unsigned long long)renderer_present_count());
        }
    }
    if (off >= 0x1626000 && off < 0x162d000) {  // the other perspective cameras: only when asked (tests)
        if (!other) return;
        float a = w / h;
        uint32_t bits;
        memcpy(&bits, &a, 4);
        c->x[8] = bits;
        return;
    }
    switch (off) {
    case 0x132fb54: {  // the 2D background's camera, just stored (x22: the background manager; Background fill Zoomed)
        // x = the view's centre (SMW: 192 + (centre - 192) / 2), y = its centre + the vertical area's offset + shake.
        // Moved to where the Switch's would be at the course's start / the area's bottom, plus the view's distance
        // from there times k: the enlarged art then moves on the screen as the Switch's does (s_zoom, game_view_tick)
        uint64_t L = c->x[22], V = ptr_at(ptr_at(CAMERAS) + 0x88);
        if (!s_zoom.on || !readable(L + 0x190, 0x14) || !readable(L + 0x2c8, 4) || !V || !readable(V + 0xc, 16)) break;
        float vl = f32_at(V + 0xc), vb = f32_at(V + 0x10), vr = f32_at(V + 0x14), vt = f32_at(V + 0x18);
        float s = g32(L + 0x2c8) == 2 ? 0.5f : 1.0f, cx = (vl + vr) * 0.5f, cy = (vb + vt) * 0.5f;
        float x = f32_at(L + 0x190), y = f32_at(L + 0x194);
        float nx = x - s * (cx - BASE_W * 0.5f) * (1 - s_zoom.kx);
        float ny = y - cy + s_zoom.ab + BASE_H * 0.5f + (vb - s_zoom.ab) * s_zoom.ky;
        f32_put(L + 0x190, nx), f32_put(L + 0x19c, nx), f32_put(L + 0x194, ny), f32_put(L + 0x1a0, ny);
        if (env_int("RECOMP_BG_ZOOM_LOG", 0))
            LOG("[zoom] f %llu cam %g,%g -> %g,%g view %g,%g-%g,%g\n", (unsigned long long)renderer_present_count(),
                (double)x, (double)y, (double)nx, (double)ny, (double)vl, (double)vb, (double)vr, (double)vt);
        break;
    }
    case 0x132fc28:  // its orthographic projection (s0 top, s1 bottom, s2 left, s3 right: the view's half sizes)
        if (!s_zoom.on) break;
        put_s(c, 0, s_zoom.half_h), put_s(c, 1, -s_zoom.half_h), put_s(c, 2, -s_zoom.half_w), put_s(c, 3, s_zoom.half_w);
        break;
    case 0x192f1a0:    // sub sp: the screen fade's Out (x0: the fade controller; the circle's hole at +0x294)
    case 0x192f5a0: {  // sub sp: its In (the hole at +0x2a0; called every frame of the In)
        // The game places the hole in layout px over the whole image: x = (Mario - the view's centre) * 1280 / w
        // [obs: 21:9 pipe exit at an area's left edge, view 0-504, Mario 48 -> -518.1 = -204 * 1280 / 504]. On a
        // wider screen the fade layout is drawn boxed into the image's 16:9 part (fx, as the renderers box the UI),
        // which pulled the hole toward the middle: near an area's edge Mario came out of a pipe outside it. The x is
        // divided by fx so the boxed hole lands on him. (y is left alone: at 4:3 the game's y already lands on him,
        // and dividing it by fy put the hole below the pipe [obs: 4:3 pipe exit, I1_pipe_m1_43_1].) Kept in the
        // controller (the circle's other step, main+0x192f470, reads it too); a value this hook wrote is not
        // divided again.
        static uint64_t put_at[2];
        static float put_v[2][2];
        int k = off == 0x192f5a0;
        uint64_t P = c->x[0] + (k ? 0x2a0 : 0x294);
        if (!readable(P, 8)) break;
        float x = f32_at(P), y = f32_at(P + 4), shape = (w / h) / (BASE_W / BASE_H);
        if (shape <= 1 || x == 0 || (put_at[k] == P && x == put_v[k][0] && y == put_v[k][1])) break;  // (or moved)
        x *= shape;  // (/ fx)
        f32_put(P, x);
        put_at[k] = P, put_v[k][0] = x, put_v[k][1] = y;
        if (env_int("RECOMP_NATIVE_VIEW_LOG", 0))
            LOG("[view] fade circle %s at %g,%g (view %gx%g)\n", k ? "in" : "out", (double)x, (double)y, (double)w, (double)h);
        break;
    }
    case 0x132ef3c: {  // str s4, [x19, #0x468]: the zoom, the view rect's width / 384 (times +0x478)
        // The game's own zoom is the view rect over H's size (s4 * 384 / w); the play field's distance is that times
        // h / 216, and the next instruction stores s4 (now the game's own zoom) to +0x29c for the background.
        float own = get_s(c, 4) * (BASE_W / w);
        f32_put(c->x[19] + 0x468, own * (h / BASE_H));
        put_s(c, 4, own);
        break;
    }
    case 0x132fec0: {  // fmul s0, s0, s11: the background's vertical field of view (radians), widened by h / 216
        float fov = get_s(c, 0), t = tanf(fov * 0.5f) * (h / BASE_H);
        if (fov > 0.0f && fov < 3.0f) put_s(c, 0, 2.0f * atanf(t));
        break;
    }
    case 0x132fddc:  // ldr s12, [x8, #0x10]: the view's bottom, for the background's camera height. With a taller
    case 0x133008c:  // view the background sat too low (a black strip at the top of an NSMBU or 3D World area).
        // The factor was measured (NSMBU and 3D World editor at 4:3, top and over a pit): +0.5 widened the strip,
        // 0 left 25 px, -0.5 left 7 px, -0.7 none, with no gap at the bottom.
        if (h > BASE_H) put_s(c, 12, get_s(c, 12) - (h - BASE_H) * 0.7f);
        break;
    case 0x132f414:  // movk w8: the play field's aspect
    case 0x132fee8: {  // movk w8: the background's aspect
        float a = w / h;
        uint32_t bits;
        memcpy(&bits, &a, 4);
        c->x[8] = bits;
        break;
    }
    }
}

// ---- the renderers' side (runtime/game_hooks.c), on the present / render threads
bool widescreen_allowed(void) { return atomic_load(&g_on); }
double widescreen_shape(double window_shape) {
    (void)window_shape;
    float w = atomic_load(&g_w), h = atomic_load(&g_h);
    return h > 0 ? (w / h) / (16.0 / 9.0) : 1.0;
}

// Background fill, the renderers' side: once a frame, at the first draw into a reshaped target (the 2D styles'
// background pass: course tiles, Mario and layouts come in later passes [obs: per-pass draws, SMB1 / SMB3 / SMW,
// 2026-12-17]); true: redraw that pass's image at its end, u = {window top, window bottom (shares of the image's
// height from its top), BGFILL_* mode, 0, then the view in world units: left, bottom, width, height (Zoomed snaps
// to the art's pixels with it). A renderer without the redraw (Vulkan for now) never asks: Repeat.
bool widescreen_bg_fill(float u[8]) {
    static uint64_t done = ~0ull;
    int m = fill_mode();
    if (m == BGFILL_REPEAT || !atomic_load(&g_on) || !atomic_load(&g_fill_ok)) return false;
    if (m == BGFILL_ZOOM && atomic_load(&g_zoom_cam)) return false;  // (drawn enlarged by the game: s_zoom)
    uint64_t f = renderer_present_count();
    if (f == done) return false;
    done = f;
    float t = atomic_load(&g_fill_t), b = atomic_load(&g_fill_b);
    if (b - t < 0.2f) return false;
    u[0] = t, u[1] = b, u[2] = (float)m, u[3] = 0;
    for (int k = 0; k < 4; k++) u[4 + k] = atomic_load(&g_fill_v[k]);
    return u[6] > 0 && u[7] > 0;
}

// 3D World's background is drawn into its own target, then into the play field by one 16:9 quad (+-228.25 x +-129,
// vs 25c4..; its fragment program is the theme's: desert d62a.., castle 62a7..) placed behind the field and scaled
// by the game, the same across and up, to the field camera's width there - its model matrix, uniform buffer 1 of the
// vertex stage. In a taller view its height fell short of the view's: the top rows (36 of 288 at 4:3; the bottom's
// under the ground) were the target's clear, black [obs: desert, castle, 2026-12-18; one such draw a frame]. Its
// height column is scaled by the view's extra height (16:9 over the view's shape). NSMBU's castle draws its
// background's copy (DTA[3]) back over the scene with the same quad (vs 6003..): there the lower 7/8 showed it moved
// and scaled, with a seam at the top 1/8's line [obs: NSMBU castle, underwater, 2026-12-18].
bool widescreen_patch_ubo(uint64_t vs_hash, uint64_t fs_hash, int stage, int idx, float *u, uint64_t size) {
    (void)fs_hash;
    if ((vs_hash != 0x25c497585c9b8f56ull && vs_hash != 0x60032645f7288802ull) || stage != 0 || idx != 1 || size < 48)
        return false;
    if (!atomic_load(&g_on) || env_int("RECOMP_NATIVE_VIEW_NO_BG_QUAD", 0)) return false;
    float w = atomic_load(&g_w), h = atomic_load(&g_h);
    float k = h > 0 && w > 0 ? (16.0f / 9.0f) / (w / h) : 1.0f;
    if (k <= 1.001f) return false;
    if (u && fabsf(u[5]) < 0.9f * fabsf(u[0])) return false;  // (not scaled the same across and up: not that quad)
    if (u) u[1] *= k, u[5] *= k, u[9] *= k;  // (rows of a 3x4: the y column)
    return true;
}

// A low-camera area's band - the rows above the Switch's view (its line: the area's bottom + LOW_CAMERA_H), where a
// 2D background repeats its top - fades to black, from clear at the line to black halfway to the image's top edge. It goes
// over the finished scene, under the layouts: drawn into the image just before the frame's first layout draw (the HUD,
// the title's logo). (It went over the frame's first pass, the background's, so the course and Mario stayed unfaded,
// but NSMBU draws its middle background layers later - a second pass, and in the underwater title coral drawn with
// the course - which then showed the band's repeat [obs: per-pass draws on the NSMBU underwater title, 2026-12-17].
// No course tiles are built in the band; Mario and enemies passing through it darken, as 3D World's always did.) The
// renderers ask at each draw into a reshaped target (true: fade it now, before this draw); band[0] / band[1]: where it
// is black / clear (share of the target's height from its top).
bool widescreen_box_draw(uint64_t vs_hash, uint64_t fs_hash);
bool widescreen_band_fade(uint64_t vs_hash, uint64_t fs_hash, float band[2]) {
    static uint64_t done = ~0ull;
    float b = atomic_load(&g_band);
    if (!(b > 0) || !atomic_load(&g_on)) return false;
    uint64_t f = renderer_present_count();
    if (f == done || !widescreen_box_draw(vs_hash, fs_hash)) return false;
    done = f;
    band[0] = 0.5f * b, band[1] = b;  // (black over its top half: the background's repeat seam sits about mid-band)
    return true;
}

// The game's 2D UI (nn::ui2d layouts: the HUD, the title's logo, course cards, pause menus) by its vertex programs'
// hashes (runtime/nvn/renderer.m: the code's first 0x200 bytes past its header); RECOMP_NATIVE_VIEW_BOX=<hash>,...
// adds more (tests). RECOMP_NATIVE_VIEW_DRAWS=1 logs each new vertex / fragment program pair drawn into a reshaped
// target.
static const uint64_t k_ui_vs[] = {
    0x67ef2df8d06d8ed7ull,  // textured panes and text (the HUD's coin count, score, time)
    0x7fa5a6247c63472dull,  // (the title's logo and Press L + R)
    0x339c0a26cf48a81cull,  // untextured panes (the title's "Ver." box)
    0xf1fcbd6b38454340ull,  // masked panes (the pause menu's buttons and their shadows)
    0xd761bddf3c7cd949ull,  // text (the title's Story Mode / Course World / Coursebot labels; fs as the logo's glyphs)
    0xd064ca8d82f2204full,  // panes and text with an ortho projection (the course clear's "COURSE CLEAR!" and its
                            // yellow strips along the screen's top and bottom: left on the whole image, the text was
                            // stretched to its shape and the strips sat at its edges, apart from the boxed band)
};
// (The renderers never box a draw that samples a reshaped texture: a pane that draws the scene itself, as the
// course-in and multiplayer play do with 0x7fa5a6247c63472d, keeps the whole image.)
bool widescreen_box_draw(uint64_t vs_hash, uint64_t fs_hash) {
    if (!atomic_load(&g_on)) return false;
    static uint64_t extra[16];
    static int nextra = -1, log_draws = -1;
    if (nextra < 0) {
        nextra = 0;
        for (const char *p = getenv("RECOMP_NATIVE_VIEW_BOX"); p && *p && nextra < 16;) {
            extra[nextra++] = strtoull(p, (char **)&p, 16);
            while (*p == ',') p++;
        }
        log_draws = env_int("RECOMP_NATIVE_VIEW_DRAWS", 0);
    }
    static uint64_t nobox[16];
    static int nnobox = -1;
    if (nnobox < 0) {
        nnobox = 0;
        for (const char *p = getenv("RECOMP_NATIVE_VIEW_NOBOX"); p && *p && nnobox < 16;) {  // (tests: fs hashes)
            nobox[nnobox++] = strtoull(p, (char **)&p, 16);
            while (*p == ',') p++;
        }
    }
    bool box = false;
    for (size_t i = 0; i < sizeof k_ui_vs / sizeof k_ui_vs[0] && !box; i++) box = vs_hash == k_ui_vs[i];
    {   // (tests: RECOMP_NATIVE_VIEW_BOXFS=<fs hash>,...: box these fragment programs' draws too, to find a draw)
        static uint64_t boxfs[32];
        static int nboxfs = -1;
        if (nboxfs < 0) {
            nboxfs = 0;
            for (const char *p = getenv("RECOMP_NATIVE_VIEW_BOXFS"); p && *p && nboxfs < 32;) {
                boxfs[nboxfs++] = strtoull(p, (char **)&p, 16);
                while (*p == ',') p++;
            }
        }
        for (int i = 0; i < nboxfs && !box; i++) box = fs_hash == boxfs[i];
    }
    for (int i = 0; i < nnobox && box; i++) box = fs_hash != nobox[i];
    for (int i = 0; i < nextra && !box; i++) box = vs_hash == extra[i];
    if (log_draws) {
        static uint64_t seen[512][2];
        static int nseen;
        bool found = false;
        for (int i = 0; i < nseen && !found; i++) found = seen[i][0] == vs_hash && seen[i][1] == fs_hash;
        if (!found && nseen < 512) {
            seen[nseen][0] = vs_hash, seen[nseen++][1] = fs_hash;
            LOG("[view] draw vs %016llx fs %016llx%s (frame %llu)\n", (unsigned long long)vs_hash,
                (unsigned long long)fs_hash, box ? " boxed" : "", (unsigned long long)renderer_present_count());
        }
    }
    return box;
}

// A layout draw's place in the box. SMM2's 2D UI programs read the layout's projection (a 4 x 4, rows, at the start
// of vertex uniform buffer 0), the pane's model-view (3 x 4 rows at +0x40) and the pane's size and top-left corner
// (+0x210: w, h, x, y) [obs: a dump of the boxed draws, 2026-12-16]. Their layout screen is 1280 x 720 around the origin.
//   - A pane exactly the screen's size (the pause menu's and the death's dimming, full-screen tints) fills the whole
//     image: not boxed (1).
//   - Every other pane is boxed by its projection (2): rows 0 and 1 scaled by the box's share of the image, drawn with
//     the whole image's viewport, so the HUD and menus keep their size and place in the centre box, and what reaches
//     past the screen (circle and star wipes, the course clear's banners) goes on into the rest of the image instead
//     of being cut at the box's edge.
//   - A program whose buffer doesn't look like that: boxed by the viewport (1), as before.
static void ui_rect_note(const float r[4], float ax, float oy, float still, bool decided);
static int ui_neighbour_anchor(const float r[4], float gap, float wider);
static int ui_neighbour_anchor_found(const float r[4], float gap, float wider, bool *found);
static bool ui_item(const float r[4], float c[4], int mode, float *mean);
#define UI_THIS_FRAME 1  // (ui_item's modes)
#define UI_MOVING 2
static bool ui_big(const float *r);
static bool ui_last_anchor(const float r[4], float *ax, float *oy);
static bool ui_same(const float r[4], float *ax, float *still, bool *decided);
#define UI_STILL 4  // (frames a pane is the same before it counts as still: some animations draw a frame twice)
static _Atomic uint64_t g_menu_frame;  // (the last frame a menu's frosted panel was drawn)
static _Atomic uint64_t g_fill_frame = ~0ull;  // (the frame a screen-sized pane - a dimming - was last drawn in)
static float g_box_fx = 1;  // (the box's share of the image's width, last seen: for touches on moved panes)
#define MENU_MID 64.0f  // (layout px: a menu pane centred within this of the middle stays in the middle)
static bool menu_up(void) { return renderer_present_count() - atomic_load(&g_menu_frame) <= 3; }
static bool anchor_on(void) {  // (tests: RECOMP_NATIVE_VIEW_ANCHOR=0 leaves the HUD in the box)
    static int on = -1;
    if (on < 0) on = env_int("RECOMP_NATIVE_VIEW_ANCHOR", 1) != 0;
    return on;
}
static bool layout_rect(const float *u, uint64_t size, float r[4]) {
    if (!u || size < 0x220) return false;
    float W = u[132], Hh = u[133], ox = u[134], oy = u[135];
    if (!(W >= 0 && Hh >= 0 && W < 1e6f && Hh < 1e6f)) return false;
    float cx[4] = {ox, ox + W, ox, ox + W}, cy[4] = {oy, oy, oy - Hh, oy - Hh};
    r[0] = r[1] = 1e9f, r[2] = r[3] = -1e9f;
    for (int i = 0; i < 4; i++) {
        float X = u[16] * cx[i] + u[17] * cy[i] + u[19], Y = u[20] * cx[i] + u[21] * cy[i] + u[23];
        r[0] = fminf(r[0], X), r[2] = fmaxf(r[2], X), r[1] = fminf(r[1], Y), r[3] = fmaxf(r[3], Y);
    }
    return r[0] < r[2] && r[1] < r[3];
}
static bool layout_projection(const float *u, uint64_t size) {
    // a perspective (row 3 = 0, 0, -1, 0) or ortho (row 3 = 0, 0, 0, 1) projection with no shear in x / y
    return u && size >= 64 && u[0] > 0 && u[5] > 0 && u[1] == 0 && u[4] == 0 && u[12] == 0 && u[13] == 0 &&
           ((u[14] == -1 && u[15] == 0) || (u[14] == 0 && u[15] == 1));
}
// nn::ui2d's own projection: the 1280 x 720 screen in perspective (u[0] 1.54546, u[5] 2.74748: 16:9, row 3 0 0 -1 0).
// Any program drawing with it is a layout's (the Course Maker's palette icons, buttons and its other panes use
// programs beyond k_ui_vs).
static bool ui2d_projection(const float *u, uint64_t size) {
    return layout_projection(u, size) && u[14] == -1 && fabsf(u[0] - 1.54546f) < 0.002f && fabsf(u[5] / u[0] - 16.0f / 9.0f) < 0.002f;
}
// Course play's HUD at the image's corners: in course play and test play, with no menu up (no frosted panel in the
// last frames), a pane near an edge of the screen (within 200 of it, not reaching past the centre line) moves with
// that edge: rows 0 / 1 of the projection scaled into the box, plus the box's offset (1 - f) times row 3 (w). The pause
// menu and other menus stay in the box (their panes don't all sit near the edge their panel does: they'd come apart).
// Notes the pane for touches (with how it moved). True: moved (drawn with the whole image's viewport).
// While the on-screen controls are drawn over the picture (runtime/ui/touchpad.mm), their top row would cover the HUD
// moved to the image's top edge (and, with the box as tall as the image, the HUD moved into the image's top corners):
// a pane at the box's top goes to the row's bottom edge instead, down from its place in the box if need be.
// Returns how far a pane at the box's top moves up (clip space: 2 is the image's height; below 0: down).
float touchpad_top_inset(void);
void input_game_visible(float out[4]);  // runtime/hle/touch.c: the image's part of the window (fractions)
static float top_shift(float fy) {
    float sy = 1 - fy, t = touchpad_top_inset();
    if (t <= 0) return sy;
    float g[4];
    input_game_visible(g);
    float ih = g[3] - g[1], below = t - g[1];  // (the row's bottom below the image's top, fraction of the window)
    if (!(ih > 0) || below <= 0) return sy;
    return sy - 2 * below / ih;
}
static bool touch_top_row(void) { return touchpad_top_inset() > 0; }
// The title screen runs a course behind its menus, with that course's HUD (coins, score, time) in the top corners:
// there only panes in a top corner move (to the image's top edge, and its sides when it is wider than the box), and
// the next one in a row with one (SMB3's P meter's P); the logo, the buttons, the copyright and "Ver." stay in the box.
// (The corner's side is noted for the row rule even when the box is as wide as the image.)
static bool title_hud_anchor(const float r[4], float *ub0, float fx, float fy, bool note) {
    const float EDGE = 200;
    if (!atomic_load(&g_title) || !anchor_on() || menu_up() || atomic_load(&g_fill_frame) == renderer_present_count())
        return false;
    float c[4];
    if (!ui_item(r, c, 0, NULL)) return false;  // (on the screen, as a whole)
    if (!(c[3] > 360 - EDGE && c[1] > 0)) return false;  // (the top only)
    int side = c[0] < -640 + EDGE && c[2] < 0 ? -1 : c[2] > 640 - EDGE && c[0] > 0 ? 1 : 0;
    if (!side && (c[2] < 0 || c[0] > 0)) side = ui_neighbour_anchor(c, 24, 0);
    if (!side) return false;  // (a top corner only)
    float sx = fx < 1 ? side * (1 - fx) : 0, sy = fy < 1 || touch_top_row() ? top_shift(fy) : 0;
    if (note) ui_rect_note(r, side, sy / fy * 360, UI_STILL, false);  // (how far up it went, layout px)
    if (sx == 0 && sy == 0) return false;
    for (int i = 0; i < 4; i++) ub0[i] = ub0[i] * fx + sx * ub0[12 + i], ub0[4 + i] = ub0[4 + i] * fy + sy * ub0[12 + i];
    return true;
}
// Moving panes: a pane that is new or moved in the last frames (not UI_STILL frames the same) is part of an item with
// the panes it touches and, as well, the moving panes within 32 of it (the 1-Up cards' gaps); and when its item's side
// changes it slides there from the side its item had in the last frame, ANCHOR_SLIDE of the box's margin a frame,
// instead of jumping the margin at once. The course clear's 1-Up cards come out of the HUD's 1-Up box (as part of it,
// moved to the image's edge with it) and fly to the middle, which stays in the box: they came apart, each card jumping
// the margin when it left the box, one by one. A pane whose side was not decided in the last frame (over a dimming, in
// a wipe) is placed at once.
#define ANCHOR_SLIDE 0.15f
static bool hud_anchor(const float r[4], float *ub0, float fx, float fy, bool note) {
    if (title_hud_anchor(r, ub0, fx, fy, note)) return true;
    float ax = 0;
    int ay = 0;
    float still = UI_STILL;
    bool decided = false, full_w = false, full_h = false;  // (a menu's pane as wide / tall as the screen: as wide / tall as the image)
    if (atomic_load(&g_play) && anchor_on() && r[1] < 360 && r[3] > -360 && r[0] < 640 && r[2] > -640) {
        const float EDGE = 200;
        if (!menu_up()) {
            // (over a dimming drawn earlier in this frame is a dialog - 100 Mario's hint, a confirmation - whose side
            // pieces would come apart from it: it and everything after it stay in the box)
            if (atomic_load(&g_fill_frame) == renderer_present_count()) goto done;
            // (decided for the whole item the pane is part of - ui_item - so its pieces never come apart: a wipe's
            // black surround and its circle, a 1-Up card's caps and middle while it flies in)
            // (a pane the same as one moved in the last frame - the HUD doesn't move - moves as before: a wipe's edge
            // passing over it would join it to the wipe's item)
            float c[4], oy, was = 0, s = 0, mean = NAN;
            bool was_decided = false, same = ui_same(r, &was, &s, &was_decided);
            still = same ? fminf(s + 1, 1000) : 0;
            if (ui_last_anchor(r, &ax, &oy) && (ax == 0 || fabsf(ax) == 1)) {  // (not one still sliding)
                ay = oy > 0 ? 1 : oy < 0 ? -1 : 0, decided = true;
                goto done;
            }
            ax = 0;
            // (a pane new in the frame: with the panes drawn before it in this frame too, so the HUD's first frame
            // already has its pieces together)
            if (!ui_item(r, c, (same ? 0 : UI_THIS_FRAME) | (still < UI_STILL ? UI_MOVING : 0), &mean)) goto done;
            ax = fx >= 1 ? 0 : c[0] < -640 + EDGE && c[2] < 0 ? -1 : c[2] > 640 - EDGE && c[0] > 0 ? 1 : 0;
            if (!ax && fx < 1 && (c[2] < 0 || c[0] > 0)) ax = ui_neighbour_anchor(c, 24, 0);  // (the next in a row: the P meter's P)
            ay = fy >= 1 && !touch_top_row() ? 0 : c[1] < -360 + EDGE && c[3] < 0 ? -1 : c[3] > 360 - EDGE && c[1] > 0 ? 1 : 0;
            float from = !isnan(mean) ? mean : same && was_decided ? was : NAN;
            if (fx < 1 && !isnan(from)) ax = from + fmaxf(-ANCHOR_SLIDE, fminf(ANCHOR_SLIDE, ax - from));
            decided = true;
        } else if (fx < 1 && r[2] - r[0] < 0.6f * 1280) {  // (a menu: each side of it goes to its side of the image)
            float cx = (r[0] + r[2]) * 0.5f;
            ax = cx < -MENU_MID ? -1 : cx > MENU_MID ? 1 : 0;
            // (a line's or a button's end cap goes with its line or button, also one left in the middle: the
            // results panel's Quit button's caps went to the sides without it at 21:9)
            bool found = false;
            int nb = r[2] - r[0] <= 32 ? ui_neighbour_anchor_found(r, 1, 4, &found) : 0;
            if (found) ax = nb;
        }
    done:
        if (menu_up()) full_w = fx < 1 && r[0] <= -638 && r[2] >= 638, full_h = fy < 1 && r[1] <= -358 && r[3] >= 358;
    }
    float sx = ax * (1 - fx), sy = ay > 0 ? top_shift(fy) : ay * (1 - fy), kx = full_w ? 1 : fx, ky = full_h ? 1 : fy;
    if (note) ui_rect_note(r, ax, sy / fy * 360, still, decided);  // (for touches: how far up it went, layout px)
    if (!ax && !ay && !full_w && !full_h) return false;
    for (int i = 0; i < 4; i++) ub0[i] = ub0[i] * kx + sx * ub0[12 + i], ub0[4 + i] = ub0[4 + i] * ky + sy * ub0[12 + i];
    return true;
}
// A pane as wide as the screen (a band, a background, the course clear's yellow strips) is drawn as wide as the image,
// and one that reaches the screen's top or bottom edge reaches the image's (its other edge stays where it is in the
// box): the screen behind the box's band was the 16:9 background stretched, showing as bars above and below the
// course clear's text. (Plain fills; a pane's texture is stretched with it.)
static bool full_width_pane(const float r[4], float *ub0, float fx, float fy) {
    if (!(r[0] <= -638 && r[2] >= 638) || r[3] - r[1] < 2) return false;
    bool top = fy < 1 && r[3] >= 358, bottom = fy < 1 && r[1] <= -358;
    if (!(fx < 1) && !top && !bottom) return false;
    float A = fy, B = 0;  // (layout y / 360 -> clip y: A y + B, times w)
    if (top && bottom) A = 1;
    else if (top) A = (fy * r[1] / 360 - 1) / (r[1] / 360 - 1), B = 1 - A;
    else if (bottom) A = (fy * r[3] / 360 + 1) / (r[3] / 360 + 1), B = A - 1;
    for (int i = 0; i < 4; i++) ub0[4 + i] = ub0[4 + i] * A + B * ub0[12 + i];
    return true;
}
static int box_ui(uint64_t vs_hash, uint64_t fs_hash, float *ub0, uint64_t ub0_size, float fx, float fy) {
    if (!widescreen_box_draw(vs_hash, fs_hash) && !(atomic_load(&g_on) && ui2d_projection(ub0, ub0_size))) return 0;
    static int mode = -1;  // (tests: RECOMP_NATIVE_VIEW_BOXMODE=1 boxes every UI draw by the viewport, as before)
    if (mode < 0) mode = env_int("RECOMP_NATIVE_VIEW_BOXMODE", 2);
    if (mode == 1) return 1;
    g_box_fx = fx;
    float r[4];
    if (!layout_projection(ub0, ub0_size)) {
        // A glyph or digit program with projection and model-view in one (vs 0x7fa5a6247c63472d: row 3 0 0 -1 d, the
        // pane's place in column 3): boxed by the viewport, or moved to the HUD's corner as a point at its origin.
        if (!ub0 || ub0_size < 64 || ub0[1] != 0 || ub0[4] != 0 || ub0[12] != 0 || ub0[13] != 0 || !(ub0[14] < 0) ||
            !(ub0[15] > 0))
            return 1;
        r[0] = r[2] = ub0[3] / ub0[15] * 640, r[1] = r[3] = ub0[7] / ub0[15] * 360;
        return hud_anchor(r, ub0, fx, fy, false) ? 2 : 1;
    }
    if (!layout_rect(ub0, ub0_size, r)) return 1;
    if (fabsf(r[0] + 640) < 2 && fabsf(r[2] - 640) < 2 && fabsf(r[1] + 360) < 2 && fabsf(r[3] - 360) < 2) {
        atomic_store(&g_fill_frame, renderer_present_count());
        return 0;  // the whole screen: the whole image
    }
    if (hud_anchor(r, ub0, fx, fy, true)) return 2;
    if (full_width_pane(r, ub0, fx, fy)) return 2;
    // Only panes of an item (ui_item: the pane and the panes touching it) that is on the screen and reaches well past
    // it (wipes, bands) go on past the box; the rest stay cut at the box's edge as on a 16:9 screen (a button parked
    // just below the screen, the pause menu's header that runs a little past its right edge). (By item: a wipe's
    // circle sits at the box's edge with its black surround round it, one piece of which may lie just off the screen;
    // cut at the box, they left a strip of the course showing.)
    float c[4];
    ui_item(r, c, 0, NULL);
    bool on_screen = c[0] < 640 && c[2] > -640 && c[1] < 360 && c[3] > -360;
    float past = fmaxf(fmaxf(-640 - c[0], c[2] - 640), fmaxf(-360 - c[1], c[3] - 360));
    if (!on_screen || past < 160) return 1;
    for (int i = 0; i < 4; i++) ub0[i] *= fx, ub0[4 + i] *= fy;
    return 2;
}

// The course clear's "COURSE CLEAR!" is drawn twice by program d064 / fs a953 over its white lettering (a 1024x180
// image, a pane boxed as any other): once boxed (its second texture an 8x8 blank), and once over the layer its navy
// letters were drawn into - a target the size of the screen, so reshaped - read through nn::ui2d's texture
// projection (its pane's layout position through u[56..63] / u[72..79], on when u[136] / u[137] are set). Reading a
// reshaped texture, the renderers keep such a draw on the whole image: its white was then taller than the boxed
// pane's and showed as slivers under the navy letters. It is moved into the box by its projection, and its texture
// projection into the box's part of the layer, where the letters are. (Only this program pair: other draws reading
// the scene, the course-in and multiplayer play, keep the whole image.)
int widescreen_box_scene_pane(uint64_t vs_hash, uint64_t fs_hash, float *ub0, uint64_t ub0_size, float fx, float fy) {
    if (!atomic_load(&g_on) || vs_hash != 0xd064ca8d82f2204full || fs_hash != 0xa953ae8cc9f27762ull || !ub0 ||
        ub0_size < 140 * 4 || env_int("RECOMP_NATIVE_VIEW_NO_SCENE_PANE", 0))
        return 0;
    for (int k = 0; k < 2; k++) {
        if (((const uint32_t *)ub0)[136 + k] == 0) continue;
        float *u = ub0 + 56 + k * 16, *v = u + 4;  // (texture coordinate = row . (x, y, 0, 1), layout px)
        for (int i = 0; i < 4; i++) u[i] *= fx, v[i] *= fy;
        u[3] += 0.5f * (1 - fx), v[3] += 0.5f * (1 - fy);
    }
    for (int i = 0; i < 4; i++) ub0[i] *= fx, ub0[4 + i] *= fy;
    return 2;
}

// (tests: RECOMP_NATIVE_VIEW_RECTS=<first>-<last> logs every draw the renderers ask about in those frames: its
// programs, what was decided (0 whole image, 1 boxed by the viewport, 2 by its projection) and its layout rect)
int widescreen_box_ui(uint64_t vs_hash, uint64_t fs_hash, float *ub0, uint64_t ub0_size, float fx, float fy) {
    static long first = -2, last = -1;
    if (first == -2) {
        const char *e = getenv("RECOMP_NATIVE_VIEW_RECTS");
        first = -1;
        if (e && *e) first = strtol(e, (char **)&e, 10), last = *e == '-' ? strtol(e + 1, NULL, 10) : first;
    }
    uint64_t f = renderer_present_count();
    if (first < 0 || (long)f < first || (long)f > last) return box_ui(vs_hash, fs_hash, ub0, ub0_size, fx, fy);
    float r[4] = {0, 0, 0, 0}, p[4] = {0, 0, 0, 0};
    bool rect = ub0 && layout_projection(ub0, ub0_size) && layout_rect(ub0, ub0_size, r);
    if (ub0 && ub0_size >= 64) p[0] = ub0[0], p[1] = ub0[5], p[2] = ub0[3], p[3] = ub0[15];
    int m = box_ui(vs_hash, fs_hash, ub0, ub0_size, fx, fy);
    LOG("[view] f%llu vs %016llx fs %016llx -> %d %s %.0f,%.0f..%.0f,%.0f proj %.4g %.4g %.4g %.4g size %llu\n",
        (unsigned long long)f, (unsigned long long)vs_hash, (unsigned long long)fs_hash, m, rect ? "rect" : "-",
        r[0], r[1], r[2], r[3], p[0], p[1], p[2], p[3], (unsigned long long)ub0_size);
    return m;
}

// A copy of part of the screen for a layout pane (the pause menu's frosted panel: program 0x33067840cc99b18a into a
// 753 x 1079 target) reads the scene where the pane is shown, i.e. through the 16:9 box. Its texture coordinates are
// 0.5 + S * R(angle) * (corner + offset), S at +0x60 (u[24], u[25]), the angle at u[26] [obs: its vertex program,
// 2026-12-17]; scaling S by the box's share of the image maps them into the box. A copy of the whole scene (S = 1,
// no offset: the blurred background behind menus, shown over the whole image) is left alone.
bool widescreen_box_sample(uint64_t vs_hash, uint64_t fs_hash, float *ub0, uint64_t ub0_size, float fx, float fy) {
    (void)fs_hash;
    if (!atomic_load(&g_on) || vs_hash != 0x33067840cc99b18aull || !ub0 || ub0_size < 0x70) return false;
    if (ub0[24] == 1 && ub0[25] == 1 && ub0[22] == 0 && ub0[23] == 0) return false;  // the whole scene
    atomic_store(&g_menu_frame, renderer_present_count());
    // (in course play the menu's sides go to the image's sides (hud_anchor): the panel then reads the scene there)
    float cx = ub0[24] * ub0[22] * 1280;
    int ax = atomic_load(&g_play) && anchor_on() && fx < 1 && ub0[26] == 0 ? (cx < -MENU_MID ? -1 : cx > MENU_MID ? 1 : 0) : 0;
    // (a menu panel as tall / wide as the screen is drawn as tall / wide as the image: it reads all of it)
    bool menu = atomic_load(&g_play) && anchor_on() && ub0[26] == 0;
    if (!(menu && ub0[24] == 1 && ub0[22] == 0)) ub0[24] *= fx;
    if (!(menu && ub0[25] == 1 && ub0[23] == 0)) ub0[25] *= fy;
    if (ax && ub0[24] != 0) ub0[22] += ax * (1 - fx) * 0.5f / ub0[24];
    return true;
}

// Touches (runtime/hle/touch.c). While the native view shows, the layouts are in the image's centred 16:9 box and
// the course fills the image. In course play every tap is for a layout (no taps on the course itself): through the
// box. In the Course Maker a touch over a layout pane drawn in the last frame (a palette, a button: the boxed draws'
// rects, less those covering much of the screen) goes through the box, anywhere else through the whole image, where
// the course is drawn (the game turns a touch into a course position through the view, which is the whole image).
#include <pthread.h>
#define MAX_UI_RECTS 512
static pthread_mutex_t g_ui_lock = PTHREAD_MUTEX_INITIALIZER;
static float g_ui_rects[2][MAX_UI_RECTS][9];  // [0] the frame being drawn, [1] the last whole frame (x0, y0, x1, y1, ax:
                                              // its share of the margin, how far up it went in layout px, big: a
                                              // background or a wipe's surround, kept for ui_item only; still: the
                                              // frames it has been the same, UI_STILL or more: not moving; decided: its
                                              // side came from its place, not from a dimming or a wipe over it)
static int g_ui_n[2];
static uint64_t g_ui_frame;
static void ui_rect_note(const float r[4], float ax, float oy, float still, bool decided) {
    bool big = ui_big(r);  // (backgrounds, frames round the course, wipes)
    pthread_mutex_lock(&g_ui_lock);
    uint64_t f = renderer_present_count();
    if (f != g_ui_frame) {
        memcpy(g_ui_rects[1], g_ui_rects[0], sizeof g_ui_rects[0]), g_ui_n[1] = g_ui_n[0], g_ui_n[0] = 0;
        g_ui_frame = f;
    }
    if (g_ui_n[0] < MAX_UI_RECTS) {
        float *o = g_ui_rects[0][g_ui_n[0]++];
        memcpy(o, r, sizeof(float) * 4), o[4] = ax, o[5] = oy, o[6] = big, o[7] = still, o[8] = decided;
    }
    pthread_mutex_unlock(&g_ui_lock);
}
// The horizontal anchor of a pane in the last frame (at least `wider` times as wide) that this one continues: within
// `gap` of its left or right end, overlapping it vertically. 0 if none.
// (found: set when there is such a pane, even one left in place - its anchor 0 - when not NULL; then that one counts)
static int ui_neighbour_anchor_found(const float r[4], float gap, float wider, bool *found) {
    int a = 0;
    bool f = false;
    pthread_mutex_lock(&g_ui_lock);
    int k = renderer_present_count() == g_ui_frame ? 1 : 0;
    for (int i = 0; i < g_ui_n[k] && !a && !f; i++) {
        const float *q = g_ui_rects[k][i];
        if ((q[4] != 0 || found) && !q[6] && q[2] - q[0] >= wider * (r[2] - r[0]) && q[1] < r[3] && q[3] > r[1] &&
            ((r[0] >= q[2] - 1 && r[0] - q[2] <= gap) || (q[0] >= r[2] - 1 && q[0] - r[2] <= gap)))
            a = q[4] < 0 ? -1 : q[4] > 0 ? 1 : 0, f = true;
    }
    pthread_mutex_unlock(&g_ui_lock);
    if (found) *found = f;
    return a;
}
static int ui_neighbour_anchor(const float r[4], float gap, float wider) { return ui_neighbour_anchor_found(r, gap, wider, NULL); }
// The item a pane (or a glyph's origin) belongs to: the box round it and every pane of the last whole frame that
// touches it, and the panes touching those, and so on (a 1-Up card's caps and middle, a wipe's circle and the black
// panes round it, a dialog's frame and its parts). False when the item reaches past the screen (more than a few px):
// a wipe or a band is no HUD item, and nothing of it is moved to an edge. A big pane (a wipe's black surround, a
// background) joins only panes along its edges, not those over it: the HUD drawn over a wipe isn't part of it.
static bool ui_touch(const float *a, bool abig, const float *b, bool bbig) {
    // (a wipe's pieces move some 20 px a frame, and the last frame's pieces are what a pane is matched against: big
    // panes join within 32)
    const float GAP = abig || bbig ? 32 : 4;
    if (!(a[0] <= b[2] + GAP && a[2] >= b[0] - GAP && a[1] <= b[3] + GAP && a[3] >= b[1] - GAP)) return false;
    if (!abig && !bbig) return true;
    // (how far one goes into the other along the shallower axis: about 0 for panes side by side, more for a pane - or
    // a glyph's origin - over the big one)
    float d = fminf(fminf(a[2] - b[0], b[2] - a[0]), fminf(a[3] - b[1], b[3] - a[1]));
    return d <= GAP;
}
static bool ui_last_anchor(const float r[4], float *ax, float *oy) {
    bool found = false;
    pthread_mutex_lock(&g_ui_lock);
    int k = renderer_present_count() == g_ui_frame ? 1 : 0;
    for (int i = 0; i < g_ui_n[k] && !found; i++) {
        const float *q = g_ui_rects[k][i];
        bool same = fabsf(q[0] - r[0]) < 0.5f && fabsf(q[1] - r[1]) < 0.5f && fabsf(q[2] - r[2]) < 0.5f &&
                    fabsf(q[3] - r[3]) < 0.5f;
        bool in = r[0] == r[2] && r[1] == r[3] && r[0] >= q[0] && r[0] <= q[2] && r[1] >= q[1] && r[1] <= q[3];  // (a glyph's origin in its text pane)
        if (!q[6] && (q[4] != 0 || q[5] != 0) && (same || in))
            found = true, *ax = q[4], *oy = q[5];
    }
    pthread_mutex_unlock(&g_ui_lock);
    return found;
}
// A pane the same as one in the last frame (ANCHOR_SLIDE): that one's side (*ax) and how many frames it had been the
// same (*still)
static bool ui_same(const float r[4], float *ax, float *still, bool *decided) {
    bool found = false;
    pthread_mutex_lock(&g_ui_lock);
    int k = renderer_present_count() == g_ui_frame ? 1 : 0;
    for (int i = 0; i < g_ui_n[k] && !found; i++) {
        const float *q = g_ui_rects[k][i];
        if (fabsf(q[0] - r[0]) < 0.5f && fabsf(q[1] - r[1]) < 0.5f && fabsf(q[2] - r[2]) < 0.5f && fabsf(q[3] - r[3]) < 0.5f)
            *ax = q[4], *still = q[7], *decided = q[8] != 0, found = true;
    }
    pthread_mutex_unlock(&g_ui_lock);
    return found;
}
static bool ui_near(const float *a, const float *b) {  // (moving panes: within 32, the 1-Up cards' gaps)
    return a[0] <= b[2] + 32 && a[2] >= b[0] - 32 && a[1] <= b[3] + 32 && a[3] >= b[1] - 32;
}
static bool ui_big(const float *r) { return (r[2] - r[0]) * (r[3] - r[1]) > 0.4f * 1280 * 720; }
// mode: the last frame's panes, and with UI_THIS_FRAME those drawn before it in this frame; with UI_MOVING moving panes
// (not UI_STILL frames the same, no backgrounds or wipes) within 32 of each other join too, and *mean gets the mean
// side the item's moving panes of the last frame had (NAN: none, or none decided)
static bool ui_link(const float *a, const float *b, bool moving) {
    if (ui_touch(a, a[6] != 0, b, b[6] != 0)) return true;
    return moving && a[7] < UI_STILL && b[7] < UI_STILL && !a[6] && !b[6] && ui_near(a, b);
}
static bool ui_item(const float r[4], float c[4], int mode, float *mean) {
    const float PAST = 8;
    memcpy(c, r, sizeof(float) * 4);
    static const float *set[2 * MAX_UI_RECTS];
    static unsigned char in[2 * MAX_UI_RECTS];
    static int queue[2 * MAX_UI_RECTS];
    pthread_mutex_lock(&g_ui_lock);
    int k = renderer_present_count() == g_ui_frame ? 1 : 0, n = 0, nq = 0, last;
    for (int i = 0; i < g_ui_n[k]; i++) set[n++] = g_ui_rects[k][i];
    last = n;
    if ((mode & UI_THIS_FRAME) && k == 1)
        for (int i = 0; i < g_ui_n[0]; i++) set[n++] = g_ui_rects[0][i];
    memset(in, 0, (size_t)n);
    bool point = r[0] == r[2] && r[1] == r[3], moving = mode & UI_MOVING;  // (point: a glyph's origin, part of a HUD
                                                                              // number, never of a wipe)
    float rr[9] = {r[0], r[1], r[2], r[3], 0, 0, ui_big(r), 0, 0};  // (r as a pane: moving when asked as one)
    for (int i = 0; i < n; i++) {  // (the panes touching r itself)
        const float *q = set[i];
        if (!(point && q[6]) && ui_link(q, rr, moving)) in[i] = 1, queue[nq++] = i;
    }
    float sum = 0;
    int nm = 0;
    for (int h = 0; h < nq; h++) {
        const float *p = set[queue[h]];
        if (queue[h] < last && p[7] < UI_STILL && p[8] && !p[6]) sum += p[4], nm++;
        c[0] = fminf(c[0], p[0]), c[1] = fminf(c[1], p[1]), c[2] = fmaxf(c[2], p[2]), c[3] = fmaxf(c[3], p[3]);
        for (int i = 0; i < n; i++) {
            const float *q = set[i];
            if (!in[i] && ui_link(q, p, moving)) in[i] = 1, queue[nq++] = i;
        }
    }
    pthread_mutex_unlock(&g_ui_lock);
    if (mean) *mean = nm ? sum / nm : NAN;
    return c[0] >= -640 - PAST && c[2] <= 640 + PAST && c[1] >= -360 - PAST && c[3] <= 360 + PAST;
}
// (game screen pixels, through the box) on a layout pane drawn in the last whole frame; a pane moved to an edge of
// the image is hit where it is shown, and *dx, *dy (when given) get how far it was moved (game pixels)
static bool ui_hit(float x, float y, float *dx, float *dy) {
    x -= 640, y = 360 - y;  // (layout space: origin in the centre, y up)
    float mx = g_box_fx > 0 ? (1 - g_box_fx) / g_box_fx * 640 : 0;
    bool hit = false;
    pthread_mutex_lock(&g_ui_lock);
    int k = renderer_present_count() == g_ui_frame ? 1 : 0;  // (the last whole frame)
    for (int i = 0; i < g_ui_n[k] && !hit; i++) {
        const float *q = g_ui_rects[k][i];
        if (q[6]) continue;
        float ox = q[4] * mx, oy = q[5];
        if ((hit = x - ox >= q[0] && x - ox <= q[2] && y - oy >= q[1] && y - oy <= q[3])) {
            if (dx) *dx = ox, *dy = -oy;
            if (env_int("RECOMP_NATIVE_VIEW_LOG", 0))
                LOG("[view] touch on pane %.0f,%.0f..%.0f,%.0f moved %.0f,%.0f\n", q[0], q[1], q[2], q[3], ox, oy);
        }
    }
    pthread_mutex_unlock(&g_ui_lock);
    return hit;
}
// The Course Maker turns a touch into a course position through the view (the whole image) [obs: a part placed at
// 21:9 lands under the finger through the whole image, 1.9 tiles off through the box], but tests it against its
// layout's panes first. So: over a pane (through the box) -> through the box; elsewhere inside the box -> through the
// whole image; in the strips beside or above / below the box, through the whole image unless that point is on a pane
// (it would press a button the finger isn't on): then the game doesn't get the touch.
int widescreen_touch_map(double bx, double by, double wx, double wy, double *dx, double *dy) {
    if (!atomic_load(&g_on)) return 0;
    if (!atomic_load(&g_maker)) {  // (course play: through the box, or onto a HUD pane moved to an edge where it shows)
        float mx = 0, my = 0;
        if (atomic_load(&g_play) && ui_hit((float)bx, (float)by, &mx, &my)) *dx = mx, *dy = my;
        return 1;
    }
    static int force = -2;  // (tests: RECOMP_NATIVE_VIEW_TOUCH=1 always through the box, 0 always the whole image)
    if (force == -2) force = env_int("RECOMP_NATIVE_VIEW_TOUCH", -1);
    if (force >= 0) return force != 0;
    bool in_box = bx >= 0 && bx < 1280 && by >= 0 && by < 720;
    int m = in_box ? (ui_hit((float)bx, (float)by, NULL, NULL) ? 1 : 0) : ui_hit((float)wx, (float)wy, NULL, NULL) ? 2 : 0;
    if (env_int("RECOMP_NATIVE_VIEW_LOG", 0))
        LOG("[view] touch box %.0f,%.0f whole %.0f,%.0f -> %s\n", bx, by, wx, wy, m == 1 ? "box" : m == 2 ? "dropped" : "whole");
    return m;
}
