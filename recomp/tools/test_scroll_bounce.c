// The menu's iOS touch scrolling (runtime/ui/scroll_bounce.h): rubber band, spring back, momentum, frame rate
// independence. No game files: make test-scroll-bounce
#include <stdio.h>
#include <stdlib.h>

#include "../runtime/ui/scroll_bounce.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// a page 2000 px long in a 600 px view, at rest at y
static ScrollBounce at(float y) {
    ScrollBounce s = {0};
    s.x = y;
    sb_grab(&s, y, 2000, 600, 1);
    return s;
}
// the finger moves dy px a frame for n frames at fps, then lets go
static void drag(ScrollBounce *s, float dy, int n, float fps) {
    for (int i = 0; i < n; i++) sb_drag(s, dy, 1 / fps);
    sb_release(s);
}
static int run(ScrollBounce *s, float fps, float secs) {  // frames until it stops (-1: still moving)
    for (int i = 0; i < (int)(secs * fps); i++)
        if (!sb_step(s, 1 / fps)) return i + 1;
    return -1;
}

int main(void) {
    // the rubber band: less than the finger, never past the view, and its inverse
    for (float d = 1; d < 5000; d *= 1.7f) {
        float r = sb_rubber(d, 600);
        CHECK(r < d && r < 600, "rubber(%g) = %g", d, r);
        CHECK(fabsf(sb_unrubber(r, 600) - d) < d * 0.002f + 0.01f, "unrubber(rubber(%g)) = %g", d, sb_unrubber(r, 600));
    }
    {   // pulled 300 px down at the top: shows less than that, then springs back to 0 within 0.7 s and stops
        ScrollBounce s = at(0);
        for (int i = 0; i < 30; i++) sb_drag(&s, 10, 1 / 60.f);
        CHECK(sb_shift(&s) > 80 && sb_shift(&s) < 300, "pulled 300: shift %g", sb_shift(&s));
        CHECK(sb_scroll(&s) == 0, "scroll %g", sb_scroll(&s));
        for (int i = 0; i < 12; i++) sb_drag(&s, 0, 1 / 60.f);  // (held still, then let go)
        sb_release(&s);
        CHECK(s.mode == SB_FLING, "past the edge: springs back (mode %d)", s.mode);
        float prev = sb_shift(&s);
        int n = 0;
        while (sb_step(&s, 1 / 60.f) && n < 600) {
            CHECK(sb_shift(&s) <= prev + 0.01f && sb_shift(&s) >= 0, "spring: monotonic back (%g after %g)", sb_shift(&s), prev);
            prev = sb_shift(&s), n++;
        }
        CHECK(n < 45 && s.mode == SB_IDLE && s.x == 0, "spring back: %d frames, x %g", n, s.x);
    }
    {   // held still before letting go: no momentum
        ScrollBounce s = at(800);
        for (int i = 0; i < 10; i++) sb_drag(&s, -20, 1 / 60.f);
        drag(&s, 0, 12, 60);
        CHECK(s.mode == SB_IDLE && fabsf(s.x - 1000) < 0.01f, "held: idle at 1000 (mode %d, x %g)", s.mode, s.x);
    }
    {   // a flick: on at the finger's speed, slowing at UIScrollView's rate (distance v / k), then still
        ScrollBounce s = at(500);
        drag(&s, -10, 6, 60);  // (600 px/s up the page)
        CHECK(fabsf(s.v - 600) < 1, "flick speed %g", s.v);
        int n = run(&s, 60, 10);
        CHECK(n > 60 && n < 240, "flick stops after %d frames", n);
        CHECK(fabsf(s.x - (560 + 600 / SB_DECEL)) < 6, "flick distance: at %g, want about %g", s.x, 560 + 600 / SB_DECEL);
    }
    {   // the same at 60, 120 and 30 fps: the same place at every common moment
        ScrollBounce a = at(500), b = at(500), c = at(500);
        drag(&a, -20, 6, 60), drag(&b, -10, 12, 120), drag(&c, -40, 3, 30);
        for (int i = 0; i < 90; i++) {
            sb_step(&a, 1 / 60.f), sb_step(&b, 1 / 120.f), sb_step(&b, 1 / 120.f);
            if (i % 2) sb_step(&c, 1 / 30.f);
            CHECK(fabsf(a.x - b.x) < 0.5f, "60 vs 120 fps at frame %d: %g vs %g", i, a.x, b.x);
            if (i % 2) CHECK(fabsf(a.x - c.x) < 0.5f, "60 vs 30 fps at frame %d: %g vs %g", i, a.x, c.x);
        }
    }
    {   // a hard flick into the bottom: past it by at most an eighth of the view, back to the end, still
        ScrollBounce s = at(1500);
        drag(&s, -60, 6, 60);  // (3600 px/s)
        float most = 0;
        int n = 0;
        while (sb_step(&s, 1 / 60.f) && n < 600) { if (s.x - s.max > most) most = s.x - s.max; n++; }
        CHECK(most > 10 && most <= 600 / 8.f + 1, "bounce past the end by %g", most);
        CHECK(s.mode == SB_IDLE && s.x == 2000 && n < 90, "bounce: still at the end (x %g, %d frames)", s.x, n);
    }
    {   // the same into the top, at 120 fps against 60: the same bounce
        ScrollBounce a = at(300), b = at(300);
        drag(&a, 60, 6, 60), drag(&b, 30, 12, 120);
        for (int i = 0; i < 60; i++) {
            sb_step(&a, 1 / 60.f), sb_step(&b, 1 / 120.f), sb_step(&b, 1 / 120.f);
            CHECK(fabsf(a.x - b.x) < 0.5f, "top bounce 60 vs 120 fps at frame %d: %g vs %g", i, a.x, b.x);
        }
        CHECK(a.mode == SB_IDLE && a.x == 0, "top bounce ends at 0 (%g)", a.x);
    }
    {   // a finger on the moving page catches it where it shows, and a moving page counts as moving
        ScrollBounce s = at(500);
        drag(&s, -30, 6, 60);
        run(&s, 60, 0.1f);
        float x = s.x;
        CHECK(sb_moving(&s), "flung: moving");
        sb_grab(&s, sb_scroll(&s), 2000, 600, 1);
        CHECK(s.mode == SB_DRAG && s.x == x && s.v == 0, "caught at %g (x %g)", x, s.x);
        // ... and caught past an edge it keeps its place: the rubber band's inverse
        ScrollBounce t = at(0);
        drag(&t, 15, 20, 60);
        sb_step(&t, 1 / 60.f);
        x = t.x;
        sb_grab(&t, sb_scroll(&t), 2000, 600, 1);
        CHECK(fabsf(t.x - x) < 0.01f && fabsf(sb_band(&t, t.raw) - x) < 0.05f, "caught past the top at %g (%g)", x, t.x);
    }
    if (fails) { printf("test_scroll_bounce: %d failed\n", fails); return 1; }
    printf("test_scroll_bounce: all passed\n");
    return 0;
}
