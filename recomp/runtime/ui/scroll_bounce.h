// Touch scrolling as on iOS for the menu's pages (runtime/ui/menu.mm): past the top or the bottom the page follows the
// finger with a rubber band's resistance and springs back on release; a flick goes on with momentum and slows down at
// UIScrollView's normal rate, bouncing at an edge it runs into. Header-only, no ImGui: menu.mm feeds it the finger and
// the frame time, and tools/test_scroll_bounce.c tests it. Every step is a closed-form function of the time it covers,
// so the motion is the same at 30, 60 or 120 frames a second.
//
// Positions are the page's scroll in pixels, 0..max; past an edge they go below 0 or above max, and the page is drawn
// shifted by that much (sb_shift) while ImGui keeps its own scroll at the edge (sb_scroll).
#pragma once
#include <math.h>
#include <stdbool.h>

enum { SB_IDLE, SB_DRAG, SB_FLING };
#define SB_RUBBER 0.55f        // UIScrollView's rubber band: shown = (1 - 1 / (d * c / view + 1)) * view
#define SB_DECEL 2.002f        // momentum: velocity * e^(-rate * t) (UIScrollView's normal 0.998 per ms)
#define SB_SPRING 12.0f        // the bounce back: a critically damped spring, rad/s (settles in about half a second)
#define SB_VMAX(s) (SB_SPRING * 2.71828f * (s)->view / 8)  // (outward speed at an edge: an eighth of the view past it at most)
#define SB_SAMPLES 8           // drag: the finger's last positions, for its speed on release
#define SB_SAMPLE_SPAN 0.1f    // (s: the speed is over at most the last 100 ms)

typedef struct {
    int mode;           // SB_IDLE / SB_DRAG / SB_FLING
    float x, v;         // the page's position (px, past the edges as above) and, flung, its speed (px/s)
    float raw;          // dragged: where the finger has taken it, before the rubber band (x = sb_band(raw))
    float max, view;    // the page's scroll range (ImGui's ScrollMax.y) and its visible height
    float unit;         // px per 1080 p pixel (the menu's scale): the stop thresholds
    float t;            // the time it has run (s)
    float st[SB_SAMPLES], sy[SB_SAMPLES];  // drag samples: time, raw
    int ns;
} ScrollBounce;

static inline float sb_clamp(const ScrollBounce *s, float x) { return x < 0 ? 0 : x > s->max ? s->max : x; }
// how far past an edge the page shows when pulled d px past it, and back
static inline float sb_rubber(float d, float view) { return (1.0f - 1.0f / (d * SB_RUBBER / view + 1.0f)) * view; }
static inline float sb_unrubber(float r, float view) {
    if (r >= view * 0.999f) r = view * 0.999f;
    return view / SB_RUBBER * (1.0f / (1.0f - r / view) - 1.0f);
}
static inline float sb_band(const ScrollBounce *s, float raw) {
    if (raw < 0) return -sb_rubber(-raw, s->view);
    if (raw > s->max) return s->max + sb_rubber(raw - s->max, s->view);
    return raw;
}
// what ImGui's scroll is (0..max), and how far the page is drawn moved down from it (> 0 past the top)
static inline float sb_scroll(const ScrollBounce *s) { return sb_clamp(s, s->x); }
static inline float sb_shift(const ScrollBounce *s) { return sb_clamp(s, s->x) - s->x; }
// still moving enough that a finger landing on it catches it (no tap)
static inline bool sb_moving(const ScrollBounce *s) {
    return s->mode == SB_FLING && (fabsf(sb_shift(s)) > 0.5f * s->unit || fabsf(s->v) > 60.0f * s->unit);
}

static inline void sb_sample(ScrollBounce *s) {
    if (s->ns == SB_SAMPLES) {
        for (int i = 1; i < SB_SAMPLES; i++) s->st[i - 1] = s->st[i], s->sy[i - 1] = s->sy[i];
        s->ns--;
    }
    s->st[s->ns] = s->t, s->sy[s->ns] = s->raw, s->ns++;
}

// A finger takes the page: from where it is (scroll), or catching it mid-flight (where it shows now)
static inline void sb_grab(ScrollBounce *s, float scroll, float max, float view, float unit) {
    float x = s->mode == SB_FLING ? s->x : scroll;
    s->max = max > 0 ? max : 0, s->view = view > 1 ? view : 1, s->unit = unit > 0 ? unit : 1;
    s->mode = SB_DRAG, s->x = x, s->v = 0, s->ns = 0;
    s->raw = x < 0 ? -sb_unrubber(-x, s->view) : x > s->max ? s->max + sb_unrubber(x - s->max, s->view) : x;
    sb_sample(s);
}
// The finger moved dy px (down: > 0, which moves the page toward its top) over dt seconds
static inline void sb_drag(ScrollBounce *s, float dy, float dt) {
    s->t += dt;
    s->raw -= dy;
    s->x = sb_band(s, s->raw);
    sb_sample(s);
}
// The finger let go: the page flies on at the finger's speed over its last 100 ms, or springs back from past an edge
static inline void sb_release(ScrollBounce *s) {
    float v = 0;
    int i = 0;
    while (i < s->ns - 1 && s->t - s->st[i] > SB_SAMPLE_SPAN) i++;
    if (i < s->ns - 1 && s->st[s->ns - 1] > s->st[i]) v = (s->sy[s->ns - 1] - s->sy[i]) / (s->st[s->ns - 1] - s->st[i]);
    // (past an edge the page moves slower than the finger: the speed it shows)
    if (sb_shift(s) != 0) v *= 1.0f - fminf(fabsf(sb_shift(s)) / s->view * 2.0f, 0.9f);
    s->v = v;
    s->mode = (fabsf(v) > 30.0f * s->unit || sb_shift(s) != 0) ? SB_FLING : SB_IDLE;
}

// Flung: dt seconds on. Inside the range it slows down; past an edge (or once it runs into one) a spring takes it back.
// Returns false once it has stopped (mode SB_IDLE, at rest inside the range).
static inline bool sb_step(ScrollBounce *s, float dt) {
    if (s->mode != SB_FLING) return false;
    s->t += dt;
    while (dt > 0) {
        float edge = s->x < 0 ? 0 : s->max;
        if (s->x >= 0 && s->x <= s->max) {  // momentum: x(t) = x + v (1 - e^-kt) / k, until an edge
            float k = SB_DECEL, e = expf(-k * dt);
            float nx = s->x + s->v * (1 - e) / k;
            if (nx >= 0 && nx <= s->max) {
                s->x = nx, s->v *= e;
                if (fabsf(s->v) < 8.0f * s->unit) s->mode = SB_IDLE, s->v = 0;
                return s->mode == SB_FLING;
            }
            edge = nx < 0 ? 0 : s->max;  // it gets there part way through: the rest of dt on the spring
            float f = 1 - k * (edge - s->x) / s->v;  // (e^-k tau)
            float tau = f > 0 ? -logf(f) / k : dt;
            if (tau > dt) tau = dt;
            s->v *= expf(-k * tau), dt -= tau;
            s->x = edge + (s->v > 0 ? 0.001f : -0.001f);  // (just past it: the spring from here)
            continue;
        }
        // critically damped spring toward the edge: d(t) = (d + (v + w d) t) e^-wt
        float w = SB_SPRING, d = s->x - edge, e = expf(-w * dt);
        // (heading out: no further than an eighth of the view past where it is - the spring's farthest is v / (w e))
        if (d * s->v > 0 && fabsf(s->v) > SB_VMAX(s)) s->v = s->v > 0 ? SB_VMAX(s) : -SB_VMAX(s);
        float nd = (d + (s->v + w * d) * dt) * e;
        s->v = (s->v - w * (s->v + w * d) * dt) * e;
        s->x = edge + nd;
        if (fabsf(nd) < 0.5f * s->unit && fabsf(s->v) < 20.0f * s->unit) { s->x = edge, s->v = 0, s->mode = SB_IDLE; }
        // (a flick back while past the edge takes it inside: momentum from here, next frame)
        return s->mode == SB_FLING;
    }
    return s->mode == SB_FLING;
}
