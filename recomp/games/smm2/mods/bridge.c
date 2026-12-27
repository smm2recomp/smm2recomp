// The run side of the 100 Mario bridge (hundred.h): SMM1's screens on top, SMM2's own course play underneath.
//
// How a course starts without SMM2's Endless screens: they are still there, hidden under the flow's screens, and this
// file drives them. SMM2's Endless machinery is what makes a server course playable in SMM2's own play (the run
// manager, the course list and download jobs, the CRC and validity checks, the course-in card, the HUD with the
// lives and the three banked 1-Ups, the skip, the retry after a miss, the goal), and the mod already answers all of its
// requests from our server (endless.c). So:
//   - the Endless menu's page is caught each frame in its Disp state (its `this`), and the difficulty is chosen by
//     calling the game's own tab handler for it on the game thread;
//   - New Game / Continue / Play / skip / back are the menu's own buttons, pressed through the test-input hook (the
//     player's own input goes to the flow while it is active);
//   - SMM2's pause during a run course stays closed: the play is held in the pause state while the flow shows SMM1's
//     pause, and its choice (resume, Start Over, Save & Quit) leaves that state the way the pause menu's items do;
//   - what happens in the course comes back through the requests the game makes (course start, miss, clear, skip,
//     suspend) and goes to the flow as hundred_flow_course_started() / hundred_course_result().
//
// RECOMP_MOD_AUTOPLAY=1 (=jump; =pound: jumps with Down alone at their top) stands in for the player in unattended
// test runs: it plays the courses (right + run [+ jump], skip after RECOMP_MOD_AUTOPLAY_SKIP s) and presses the result
// screen's Next (RECOMP_MOD_RESULT_SHOT=<png>: a window shot of the screen at 20 s first); RECOMP_MOD_FLOW_TEST=
// <difficulty> makes the stand-in flow below start a run and play it to its end (the evidence runs).
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hundred.h"
#include "hundred_start.h"
#include "mod.h"
#include "../../../runtime/net/json.h"

extern uint64_t g_test_buttons, g_test_buttons_until;  // runtime/game_hooks.c (weak), read by runtime/hle/input.c
extern uint64_t renderer_present_count(void);
void endless_fill_status(struct hundred_status *out, int active_d);  // endless.c
void endless_forget_run(int d);
void endless_prepare_run(int d, bool resume);

enum { BTN_A = 1 << 0, BTN_B = 1 << 1, BTN_Y = 1 << 3, BTN_L = 1 << 6, BTN_R = 1 << 7, BTN_PLUS = 1 << 10, BTN_MINUS = 1 << 11, BTN_LEFT = 1 << 12,
       BTN_UP = 1 << 13, BTN_RIGHT = 1 << 14, BTN_DOWN = 1 << 15 };

// ---- driver: one request at a time, pressed on its own thread
enum { DRV_IDLE, DRV_NEW_GAME, DRV_CONTINUE, DRV_PLAY, DRV_SKIP, DRV_AFTER_CLEAR, DRV_RESULT_QUIT, DRV_BACK,
       DRV_SAVE_QUIT, DRV_COURSE, DRV_PAUSE_TEST, DRV_BROKEN };
static volatile int drv = DRV_IDLE;
static volatile uint64_t drv_since, course_since;
static volatile int run_d = -1;          // the flow's run (difficulty), -1 none
static volatile int pending_tab = -1;    // a difficulty to select on the game thread (the tab's handler)
static volatile int broken_d = -1;       // a corrupt course left the run of this difficulty: back to it
static volatile uint64_t broken_tap;     // the Challenge Modes button was tapped (after a corrupt course) then
static volatile int tab_target = -1;     // a difficulty to select with L / R
static volatile int tab_presses;
static volatile bool tab_moved;          // L / R were pressed (or the handler used): the focus is on the tab bar
static volatile bool page_stale;         // switched from SMM2's Endless: the page still shows SMM2's run (its
                                         // Continue / New Game buttons) until its tab changes (issue #67)
static volatile int tab_via = -1;        // a tab passed on the way to tab_target, so the page redraws (page_stale)
static volatile uint64_t menu_page, menu_seen;
static volatile uint64_t back_since, disappear_seen;  // B to Course World asked (hundred_flow_exit); the menu's
                                                      // Disappear last ran  // the Endless menu page and the frame it was last in Disp
static volatile uint64_t opening_since;  // the flow opened as the menu was asked for (seq_activate; presented frame,
                                         // 0 none) and the menu hasn't reached its Disp yet
static volatile bool play_queued;      // Play asked for while the result screen is up
static volatile bool suspending;       // Save & Quit under way: the menu's return reports it
static volatile bool suspend_posted;   // the game posted its suspend (the confirm window was answered)
static volatile bool leaving_won;      // a won run's last result screen: Quit back to the menu, nothing to report
static volatile bool awaiting_next;    // after a clear: the player is on SMM2's result screen (Next or Quit to come)
static volatile bool run_won;          // the last clear completed the run
static volatile uint64_t next_menu_since;  // the menu came back after a clear without the map walk (Quit?)
static volatile bool over_save;        // New Game over a saved run (the menu shows Continue too)
static volatile int start_tries;       // New Game / Continue: the tries made that SMM2's menu didn't take
static volatile bool start_acked;      // ... and SMM2 took it: its New Game, or the run's course search, came
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void set_drv(int d) { drv = d, drv_since = renderer_present_count(); }
static void start_retry(uint64_t now, const char *what);
static void run_side_reset(void);
static volatile bool hint_up;  // SMM2's skip hint window is up (explain_enter / _exec): autoplay answers it with A
static int test_difficulty(void);
static void mod_shot(const char *what, uint64_t after_frames);
static void result(int outcome);
static volatile bool started_pending;    // a course start / retry not yet seen playing
static volatile bool course_waiting;     // ... and it waits at its first play frame for the flow (play_exec)
static volatile uint64_t g_scene;       // the course's play scene (its state machine: current state at +0x280)
static volatile uint64_t started_since;
static void course_started(const char *why);
static void course_scene(const char *why);
static void switch_sample(uint64_t *prev_b, bool *prev_touch, uint64_t now);
static void mod_burst(const char *what, uint64_t frames);
extern uint64_t input_player_buttons(void);  // runtime/hle/input.c: keyboard, controllers, on-screen pad

// (flow test) RECOMP_MOD_FLOW_TEST_RESULT_KEYS=<letters>: on the result screen, before the Next presses, one key
// every 50 frames from frame RECOMP_MOD_FLOW_TEST_RESULT_AT (600) after the clear, with a shot after each:
// U D L R A B X Y, l r (L / R), z Z (ZL / ZR); h j k l the left stick (left, down, up, right); t a tap at
// RECOMP_MOD_FLOW_TEST_TAP (x/y in game pixels, Quit's 603/530 by default); < > ^ v K real arrow / K key events.
// True while the keys go on.
static bool result_keys(uint64_t t, uint64_t now, uint64_t *b, uint64_t *nk, uint64_t *k0) {
    const char *keys = getenv("RECOMP_MOD_FLOW_TEST_RESULT_KEYS");
    const char *at = getenv("RECOMP_MOD_FLOW_TEST_RESULT_AT");
    *nk = keys ? strlen(keys) : 0, *k0 = at ? strtoull(at, NULL, 0) : 600;
    if (!*nk) return false;
    if (t < *k0) return true;
    if (t >= *k0 + 50 * *nk) return t < *k0 + 50 * *nk + 60;
    uint64_t i = (t - *k0) / 50, in = (t - *k0) % 50;
    char key = keys[i];
    static bool tap_down;
    if (in < 8) {
        static const char letters[] = "UDLRABXYlrzZ";
        static const uint64_t bits[] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_A, BTN_B, 1 << 2, BTN_Y,
                                        BTN_L,  BTN_R,    1 << 8,   1 << 9};
        const char *p = strchr(letters, key);
        if (p) *b = bits[p - letters];
        extern int32_t g_test_lx, g_test_ly;  // runtime/hle/input.c
        extern uint64_t g_test_stick_until;
        static const char sticks[] = "hjkl";
        static const int32_t sx[] = {-32767, 0, 0, 32767}, sy[] = {0, -32767, 32767, 0};
        const char *sp = strchr(sticks, key);
        if (sp) g_test_lx = sx[sp - sticks], g_test_ly = sy[sp - sticks], g_test_stick_until = now + 6;
    }
    extern void touch_test(int32_t x, int32_t y, bool down);  // runtime/hle/touch.c
    int tx = 603, ty = 530;
    const char *tp = getenv("RECOMP_MOD_FLOW_TEST_TAP");
    if (tp) sscanf(tp, "%d/%d", &tx, &ty);
    if (key == 't' && in < 8 && !tap_down) tap_down = true, touch_test(tx, ty, true);
    else if (tap_down && in >= 8) tap_down = false, touch_test(tx, ty, false);
    // < > ^ v and K: real key events (the player's arrows and A key, through the host input path)
    extern void input_test_key(const char *name, bool down);  // runtime/hle/input.c
    static const char real[] = "<>^vK[]";  // ([ ] the ZL / ZR keys)
    static const char *const real_names[] = {"Left", "Right", "Up", "Down", "K", "1", "3"};
    static const char *key_down;
    const char *rp = strchr(real, key);
    if (rp && in < 8 && !key_down) key_down = real_names[rp - real], input_test_key(key_down, true);
    else if (key_down && in >= 8) input_test_key(key_down, false), key_down = NULL;
    static uint64_t shot_for;  // (one shot and one log line per key)
    if (shot_for != drv_since + i + 1) {
        shot_for = drv_since + i + 1, mod_shot("key", 40);
        // (the inputs of the comment button [main+0x1be7d30] and of the ratings [main+0x1be6d30]: the course's
        // +0x570 / +0x860, the comment count +0x7896c against the two allowances; the rating's can / why)
        uint64_t ci = g64(MAIN_ADDR(0x2c4b710)), ui = g64(MAIN_ADDR(0x2c115e0));
        LOG("[mod] result key '%c': course +0x570 %u +0x860 %u count %d, comment can %u map %u/%u, rating can %u "
            "why %u\n", key, g8(ci + 0x570), g8(ci + 0x860), (int)g32(ci + 0x7896c), g8(ui + 0x1b8958),
            g8(ui + 0x1b8960), g8(ui + 0x1b8961), g8(ui + 0x1b9c48), g32(ui + 0x1b9c4c));
    }
    return true;
}

// (test) RECOMP_MOD_TEST_SWITCH=<letters>: Challenge Modes switches as a player makes them, through the host's input
// path (both sides read it): from 5 s after the Endless menu first shows, one letter every 36 frames: z ZL, Z ZR (the
// 1 / 3 keys, held 6 frames), t a tap on the mode header (400/40), . nothing.
static void switch_test(uint64_t now) {
    static const char *script;
    static bool read;
    static uint64_t start;
    static int i = -1;
    static const char *key_down;
    static bool tap_down;
    if (!read) read = true, script = getenv("RECOMP_MOD_TEST_SWITCH");
    if (!script || !menu_seen) return;
    if (!start) start = now + 300;
    if (now < start) return;
    uint64_t k = (now - start) / 36, in = (now - start) % 36;
    extern void input_test_key(const char *name, bool down);  // runtime/hle/input.c
    extern void touch_test(int32_t x, int32_t y, bool down);  // runtime/hle/touch.c
    if (in >= 6) {
        if (key_down) input_test_key(key_down, false), key_down = NULL;
        if (tap_down) touch_test(400, 40, false), tap_down = false;
        return;
    }
    if ((int)k == i || k >= strlen(script)) return;
    i = (int)k;
    char c = script[k];
    if (c == '.') return;
    LOG("[mod] switch test: '%c' (%s)\n", c, mod_smm2_session() ? "on SMM2's Endless" : "on 100 Mario");
    mod_shot("switch", 30);
    if (c == 'z' || c == 'Z') input_test_key(key_down = c == 'z' ? "1" : "3", true);
    else if (c == 't') touch_test(400, 40, true), tap_down = true;
}

// (test) RECOMP_MOD_MISS_MASH=<from>:<to>[:<keys>[:<jitter>]]: after each miss, from <from> to <to> presented frames
// on (both later by 0..<jitter> frames, a different amount each miss), the
// player's own presses as a real player makes them (key events through the bindings; taps on the touch screen):
// one of <keys> every 8 frames in turn (a the A key, b the B key, t a tap mid-screen, w / W a swipe left / right, p Plus,
// m Minus, y Y, . none),
// held 4 frames ("ab" by default). With it, every 2 s a line says where the run is (the hang watch's evidence).
static volatile uint64_t miss_at;
static volatile uint64_t endless_play_at;
extern _Atomic int g_present_hidden;  // runtime/nvn/objects.c (quick level return)
static void miss_mash(uint64_t now) {
    static const char *spec;
    static bool read;
    static long from0, to0, jitter, from, to;
    static char keys[32] = "ab";
    if (!read) {
        read = true, spec = getenv("RECOMP_MOD_MISS_MASH");
        if (spec) sscanf(spec, "%ld:%ld:%31[^:]:%ld", &from0, &to0, keys, &jitter);
        from = from0, to = to0;
    }
    if (!spec) return;
    static uint64_t logged;
    if (now - logged >= 120) {
        logged = now;
        char d[256];
        hundred_flow_describe(d, sizeof d);
        LOG("[mod] mash watch: frame %llu, miss %lld ago, play state %lld ago, started pending %d, hidden %d, drv %d "
            "(flow: %s)\n", (unsigned long long)now, miss_at ? (long long)(now - miss_at) : -1LL,
            endless_play_at ? (long long)(now - endless_play_at) : -1LL, started_pending, (int)g_present_hidden,
            drv, d);
    }
    static uint64_t shots_for;  // (shots of what shows: 5, 10, 20 s after each miss)
    if (miss_at && shots_for != miss_at) {
        static long n;
        long j = jitter > 0 ? (n++ * 53) % (jitter + 1) : 0;
        from = from0 + j, to = to0 + j;
        LOG("[mod] mash: frames %ld..%ld after this miss, '%s'\n", from, to, keys);
        shots_for = miss_at, mod_shot("mash5", 300), mod_shot("mash10", 600), mod_shot("mash20", 1200);
    }
    extern void input_test_key(const char *name, bool down);  // runtime/hle/input.c
    extern void touch_test(int32_t x, int32_t y, bool down);  // runtime/hle/touch.c
    static const char *key_down;
    static bool tap_down;
    static int32_t tap_x;
    long t = miss_at ? (long)(now - miss_at) : -1;
    bool in = t >= from && t < to;
    long k = in ? (t - from) / 8 : -1, ph = in ? (t - from) % 8 : 8;
    if (ph >= 4 || !in) {
        if (key_down) input_test_key(key_down, false), key_down = NULL;
        if (tap_down) touch_test(tap_x, 360, false), tap_down = false;
        return;
    }
    char c = keys[k % (long)strlen(keys)];
    if (c == 'w' || c == 'W') {  // (a swipe across the screen: left, or W right, over the 4 frames)
        long x = c == 'w' ? 1000 - ph * 200 : 280 + ph * 200;
        tap_x = (int32_t)x, touch_test(tap_x, 360, true), tap_down = true;
        return;
    }
    if (key_down || tap_down) return;
    if (c == 't') tap_x = 640, touch_test(640, 360, true), tap_down = true;
    else if (c != '.') {
        const char *n = c == 'a' ? "K" : c == 'b' ? "J" : c == 'p' ? "Return" : c == 'm' ? "Backspace" : c == 'y' ? "I" : NULL;
        if (n) input_test_key(key_down = n, true);
    }
}

// (diagnosis: SMM2 leaving its map for the course while the course scene never comes - the owner's black screen on
// the iPad, 2026-10-31: the map scene kept drawing, its CourseIn state ran, the play scene was never made)
static volatile bool course_scene_due;
static volatile uint64_t left_map_at;              // present count when the CourseIn was let go (0: the scene came)
static volatile uint32_t course_in_runs, course_in_posts;  // its exec since then; the frames it queued 0x80
#define UI_QUEUE MAIN_ADDR(0x2c52c20)              // *: +0x578 queued events, +0x57c room (CourseIn's 0x80 goes there)
#define SCENE_STATE MAIN_ADDR(0x2a39080)           // *: +0x344 a scene change is under way


// (test) RECOMP_MOD_TEST_EARLY_PAUSE=<when>[,<when>...] (#145: Start right as a course begins): the player's Start (the
// Return key, a real key event through the host input path and the flow's capture, as a player's) at each course
// start / retry, <when> = s<n>: n frames after the start request, p<n>: n frames after the course's first play frame
// (one entry per start, the last one again after). The pause is closed again with Start 180 frames later; the log
// says when each press went in, whether SMM2's pause opened and whether the course plays again after it.
static volatile uint64_t first_play_at;  // (the course's first play frame since the last start request)
static volatile uint64_t pause_seen_at;  // (pause_exec's last frame)
static void early_pause_test(uint64_t now) {
    extern char g_window_shot_request[256];  // runtime/game_hooks.c (weak), saved by the renderer
    static const char *spec;
    static bool read;
    if (!read) read = true, spec = getenv("RECOMP_MOD_TEST_EARLY_PAUSE");
    if (!spec || !*spec) return;
    extern void input_test_key(const char *name, bool down);  // runtime/hle/input.c
    static uint64_t for_start, pressed_at, picked_at;
    static int n, step;  // (step: 0 waiting, 1 Start held, 2 Start up, 3 the close held, 4 closed, 5 done, 6 picked)
    static const char *pick;
    static bool pick_read;
    if (!pick_read) pick_read = true, pick = getenv("RECOMP_MOD_TEST_PAUSE_PICK");
    if (step == 6) {
        if (now - picked_at <= 600 && (now - picked_at) % 30 == 0) {
            LOG("[mod] early pause test: %llu frames after the pick:\n", (unsigned long long)(now - picked_at));
            (void)coop_players_standing();
        }
        if (now - picked_at == 150) snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/pause_pick_after.png");
        if (now - picked_at > 600) step = 5;
        return;
    }
    static bool told;
    uint64_t s = started_since;
    if (s && s != for_start) for_start = s, step = 0, n++;
    if (!for_start || step >= 5) return;
    char buf[256];
    snprintf(buf, sizeof buf, "%s", spec);
    char *tok = strtok(buf, ","), *last = tok;
    for (int i = 1; i < n && tok; i++) last = tok, tok = strtok(NULL, ",");
    if (!tok) tok = last;
    if (!tok) return;
    long v = atol(tok + 1);
    uint64_t anchor = tok[0] == 'p' ? (first_play_at > for_start ? first_play_at : 0) : for_start;
    if (step == 0 && anchor && now >= anchor + (uint64_t)(v < 0 ? 0 : v)) {
        input_test_key("Return", true), step = 1, pressed_at = now;
        LOG("[mod] early pause test: Start (%s) %llu frames after the start request, %s\n", tok,
            (unsigned long long)(now - for_start), first_play_at > for_start ? "the course playing" : "before its first play frame");
    } else if (step == 1 && now - pressed_at >= 8) input_test_key("Return", false), step = 2;
    else if (step == 2 && pick && now - pressed_at >= 120) {
        // (test) RECOMP_MOD_TEST_PAUSE_PICK=<key>[+<key>...]: in place of the close, these keys pressed in turn (SDL
        // names: "Down+K" moves to the pause menu's second item and presses A), 30 frames apart; then the players'
        // states are logged for 10 s (co-op: who is down, in a bubble, standing)
        static int k;
        static uint64_t at;
        char keys[64], *save = NULL, *key;
        snprintf(keys, sizeof keys, "%s", pick);
        if (!at) {
            at = now;
            snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/pause_pick_menu.png");
        }
        key = strtok_r(keys, "+", &save);
        for (int i = 0; i < k / 2 && key; i++) key = strtok_r(NULL, "+", &save);
        if (!key) { step = 6, picked_at = now; LOG("[mod] early pause test: picked %s\n", pick); }
        else if (now - at >= (uint64_t)(30 * (k / 2) + (k & 1) * 8)) {
            input_test_key(key, !(k & 1));
            if (!(k & 1)) LOG("[mod] early pause test: key %s\n", key);
            else snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/pause_pick_k%d.png", k / 2);
            k++;
        }
    }
    else if (step == 2 && now - pressed_at >= 180) input_test_key("Return", true), step = 3, LOG("[mod] early pause test: Start again (close)\n");
    else if (step == 3 && now - pressed_at >= 188) input_test_key("Return", false), step = 4;
    if (step == 1) told = false;
    if (step == 2 && !told && now - pressed_at >= 60)
        told = true, LOG("[mod] early pause test: 60 frames after Start: %s\n", pause_seen_at > pressed_at ? "the pause is open" : "NO pause");
    if (step == 4 && now - pressed_at >= 300) {
        uint64_t pf = g64(MAIN_ADDR(0x2a37ed8));  // (PAUSE_FLAGS below: +0x330 bit 0, the pause's world stop)
        bool stopped = pf && (g32(pf + 0x330) & 1);
        step = 5, LOG("[mod] early pause test: 2 s after the close: %s\n",
                      endless_play_at > pressed_at + 240 && pause_seen_at < pressed_at + 240 && !stopped
                          ? "the course plays" : stopped ? "NOT playing (the world stopped)" : "NOT playing");
    }
}

static void *driver(void *arg) {
    (void)arg;
    const char *ap = getenv("RECOMP_MOD_AUTOPLAY");
    bool pound = ap && !strcmp(ap, "pound");  // (=pound: jump, and at the jump's top Down alone: ground pounds)
    bool jump = ap && (!strcmp(ap, "jump") || pound);
    uint64_t skip_after =
        (getenv("RECOMP_MOD_AUTOPLAY_SKIP") ? strtoull(getenv("RECOMP_MOD_AUTOPLAY_SKIP"), NULL, 0) : 20) * 60;
    uint64_t sw_prev_b = 0;
    bool sw_prev_touch = false;
    for (;;) {
        usleep(20000);
        uint64_t now = renderer_present_count(), t = now - drv_since, b = 0;
        if (mod_hundred_offered()) switch_sample(&sw_prev_b, &sw_prev_touch, now);
        switch_test(now);
        miss_mash(now);
        early_pause_test(now);
        if ((drv == DRV_NEW_GAME || drv == DRV_CONTINUE) && tab_target >= 0 && now - menu_seen > 10) {
            // (not on SMM2's Endless menu yet, e.g. still leaving the last run: wait for it)
            static uint64_t logged;
            if (now - logged > 600) logged = now, LOG("[mod] bridge: waiting for SMM2's Endless menu\n");
            drv_since = now;
            g_test_buttons = 0, g_test_buttons_until = 0;
            continue;
        }
        if ((drv == DRV_NEW_GAME || drv == DRV_CONTINUE) && tab_target >= 0) {
            // the difficulty, the way a player picks it: L / R until the menu's difficulty (main+0x2c3f618) is the
            // one wanted (calling the tab's handler directly can leave the buttons without a focus when Continue
            // goes away); after 12 presses, the handler (menu_disp)
            int cur = (int)g32(MAIN_ADDR(0x2c3f618));
            // (after a switch from SMM2's Endless the page still shows SMM2's run on the difficulty it was left on:
            // its Continue, with the focus on it, while the records say 100 Mario's. Already on the difficulty
            // wanted, a tab next to it first, so coming back redraws the buttons from the records - issue #67)
            if (page_stale && cur == tab_target && tab_via < 0) {
                tab_via = tab_target ? tab_target - 1 : 1;
                MLOG("bridge: the menu still shows SMM2's run: difficulty %d first, so it redraws\n", tab_via);
            }
            int want = tab_via >= 0 ? tab_via : tab_target;
            if (tab_via >= 0 && cur == tab_via) {
                tab_via = -1, page_stale = false, tab_presses = 0, drv_since = now;
            } else if (cur == tab_target && tab_via < 0) {  // (on it with the tab next to it still to pass: not yet)
                MLOG("bridge: difficulty %d on the menu\n", tab_target);
                tab_target = -1, tab_presses = 0, drv_since = now;
                mod_shot("tab", 60), mod_shot("tab", 95);
            } else if (tab_presses >= 12) {
                pending_tab = tab_target, tab_target = -1, tab_via = -1, tab_presses = 0, tab_moved = true;
            } else if (t >= 30) {
                b = cur < want ? BTN_R : BTN_L;
                tab_moved = true;
                if (tab_via < 0) page_stale = false;  // (arriving on tab_target from another tab redraws the page)
                if (t >= 38) tab_presses++, drv_since = now;
            }
            g_test_buttons = b;
            g_test_buttons_until = b ? now + 4 : 0;
            continue;
        }
        // (hundred_start.h: SMM2's menus after a touch show no focus and take no A until a direction comes, so each
        // try presses Right first; then it waits for SMM2's answer - its New Game, or the run's course search - and
        // presses again, or gives up after HS_TRIES: start_retry)
        switch (drv) {
        case DRV_NEW_GAME:  // (the tab is set first, on the game thread) New Game, then the confirm window's Yes.
                            // With a saved run the focus starts on Continue, right of New Game [obs]
            if (pending_tab >= 0) { drv_since = now; break; }
            static uint64_t asked_at;  // (once per New Game: whether the menu shows Continue, so the confirm comes)
            if (asked_at != drv_since && t < 30) {
                extern int endless_menu_offers_continue(int d);
                int mc = endless_menu_offers_continue(run_d);
                asked_at = drv_since;
                if (mc >= 0 && (mc != 0) != over_save) {
                    MLOG("bridge: the menu %s Continue: New Game %s its confirm window\n", mc ? "shows" : "doesn't show",
                         mc ? "with" : "without");
                    over_save = mc != 0;
                }
            }
            // (after L / R the focus is on the tab bar [obs]: Down brings it to the buttons; twice, in case the
            // first falls into the tab change. Without L / R it is on the buttons already, and Down would take it
            // to the Back button: A then left for Course World, and the map's Play presses opened the Mii outfit.)
            /* fall through */
        case DRV_CONTINUE: {  // (the tab is set first) Continue: the focused button when a run is saved [obs]
            if (pending_tab >= 0) { drv_since = now; break; }
            int kind = drv == DRV_CONTINUE ? HS_CONTINUE : HS_NEW_GAME;
            b = hs_start_buttons(kind, tab_moved, over_save, t);
            static uint64_t woke_for;  // (tests: a shot of the focus coming back, once a try)
            if (b == HS_BTN_RIGHT && t < 110 && woke_for != drv_since) woke_for = drv_since, mod_shot("wake", 12);
            int v = b ? HS_GO_ON : hs_start_verdict(kind, over_save, t, start_acked, start_tries, now - menu_seen <= 10);
            if (v == HS_PLAY) set_drv(DRV_PLAY);
            else if (v != HS_GO_ON) start_retry(now, kind == HS_CONTINUE ? "Continue" : "New Game");
            break;
        }
        case DRV_PLAY: {  // the map's Play, every second until the course starts (presses during the map's walk /
                          // telop are ignored by the map)
            if (t > 30 && t % 60 < 8) b = BTN_A;
            static uint64_t said;  // (a long wait says where SMM2 is, every 10 s)
            if (t >= 600 && t % 600 < 2 && said != now / 600) {
                said = now / 600;
                char d[256];
                hundred_flow_describe(d, sizeof d);
                LOG("[mod] bridge: Play pressed for %llu s, no course yet (the menu's Disp %llu frames ago; flow: %s)\n",
                    (unsigned long long)t / 60, (unsigned long long)(now - menu_seen), d);
            }
            break;
        }
        case DRV_COURSE:
            if (!ap) break;
            if (hint_up) {  // SMM2's skip hint window: its OK
                if (t % 60 < 8) b = BTN_A;
            } else if (now - course_since > skip_after) {
                if ((now - course_since - skip_after) % 240 < 200) b = BTN_MINUS;  // (pulsed: see the retry card)
            } else if (t > 120) {
                b = BTN_RIGHT | BTN_Y;
                if (jump && t % 90 < 20) b |= BTN_A;
                if (pound && t % 90 >= 26 && t % 90 < 34) b = BTN_DOWN;
            }
            break;
        case DRV_BROKEN: {  // "The course data is corrupt." on the map: its OK leaves for Course World's menu, the
                            // focus on Courses [obs]. Back in: a tap on Challenge Modes every 4 s from 4 s after
                            // the OK while the Endless menu isn't up, then (menu_disp) Continue and Play: the run
                            // goes on without the course. (A minute at most.)
            extern void touch_test(int32_t x, int32_t y, bool down);  // runtime/hle/touch.c
            static bool down;
            if (t >= 60 && t < 68) b = BTN_A;
            else if (t >= 300 && (t - 300) % 240 < 8 && now - menu_seen > 60 && !down)
                down = true, broken_tap = now, touch_test(864, 466, true);  // (the button's middle, 1280x720)
            else if (down && (t - 300) % 240 >= 8) down = false, touch_test(864, 466, false);
            else if (t > 3600) {
                LOG("[mod] bridge: no way back from the corrupt course\n");
                set_drv(DRV_IDLE);
            }
            break;
        }
        case DRV_PAUSE_TEST:  // (flow test) + in the course: SMM2's pause, which the mod keeps closed
            if (t < 8) b = BTN_PLUS;
            else if (t > 30) set_drv(DRV_COURSE);
            break;
        case DRV_SKIP:  // SMM1's skip, free: hold - (pulsed: a hold begun during a transition doesn't count)
            if (t % 240 < 200) b = BTN_MINUS;
            break;
        case DRV_AFTER_CLEAR: {  // the result screen (Boo / I like it / Quit / Next): Next, then back on the map
            uint64_t nk = 0, k0 = 0;
            if (result_keys(t, now, &b, &nk, &k0)) break;
            if (nk) t = t - (k0 + 50 * nk + 60) + 480;
            static uint64_t shot_for;  // (tests: RECOMP_MOD_RESULT_SHOT=<png>, the screen at 20 s, Next pressed after it)
            if (getenv("RECOMP_MOD_RESULT_SHOT")) t = t >= 780 ? t - 780 : 0;
            if (getenv("RECOMP_MOD_RESULT_SHOT") && awaiting_next && now - drv_since >= 1200 && shot_for != drv_since) {
                extern char g_window_shot_request[256];
                snprintf(g_window_shot_request, sizeof g_window_shot_request, "%s", getenv("RECOMP_MOD_RESULT_SHOT"));
                shot_for = drv_since;
            }
            // A (Next has the focus [obs]) every 2 s from 8 s on until the game leaves the result screen (cNextScene),
            // up to a minute (the screen may come late when the machine is busy)
            if (awaiting_next && t >= 480 && t < 4080) {
                if ((t - 480) % 120 < 8) b = BTN_A;
            } else if (t >= 480) {
                set_drv(play_queued ? DRV_PLAY : DRV_IDLE);
                play_queued = false;
            }
            break;
        }
        case DRV_RESULT_QUIT: {  // (flow test) the result screen's Quit, tapped: the D-pad doesn't move the focus off
                                 // Next there [obs]; Quit goes straight back to the menu (no window [obs])
            extern void touch_test(int32_t x, int32_t y, bool down);  // runtime/hle/touch.c
            static bool down;
            if (t >= 600 && t < 610 && !down) down = true, touch_test(603, 530, true);
            else if (t >= 610 && down) down = false, touch_test(603, 530, false);
            else if (t > 1300) set_drv(DRV_IDLE);
            break;
        }
        case DRV_BACK: {  // B on the Endless menu: back to Course World, once the player's own B is released;
                          // again every 1.5 s while the menu is still there (at most 4 times)
            bool on_menu = now - menu_seen <= 2;
            if ((!on_menu && t > 30) || t >= 4 * 90) set_drv(DRV_IDLE);
            else if (input_player_buttons() & BTN_B) drv_since = now;  // (wait for the release)
            else if (t % 90 >= 10 && t % 90 < 18 && on_menu) b = BTN_B;
            break;
        }
        case DRV_SAVE_QUIT:  // the map's Quit (+), then the window's Yes (Right + A until the suspend is posted)
            if (t < 8) b = BTN_PLUS;
            else if (t >= 60 && t < 660 && !suspend_posted) {
                if ((t - 60) % 120 < 8) b = BTN_RIGHT;
                else if ((t - 60) % 120 >= 40 && (t - 60) % 120 < 48) b = BTN_A;
            } else if (t >= 660 || suspend_posted) set_drv(DRV_IDLE);
            break;
        default: break;
        }
        // (diagnosis: the course scene's state while a start / retry is pending - the owner's black screen after a
        // miss was a retry whose play state never came: the log now says which state it stayed in)
        if (started_pending && g_scene) {
            static uint32_t last = ~0u;
            static uint64_t for_start;
            uint32_t st = g32(g_scene + 0x280);
            if (for_start != started_since) for_start = started_since, last = ~0u;
            if (st != last) {
                last = st;
                MLOG("bridge: course scene state %u, %llu frames after the start\n", st, (unsigned long long)(now - started_since));
            }
        }
        if (started_pending && !course_waiting && now - started_since > 600 && hundred_flow_ready_to_start()) {
            char d[256];
            hundred_flow_describe(d, sizeof d);
            LOG("[mod] bridge: no play state 10 s after the start: course scene %#llx in state %u (flow: %s)\n",
                (unsigned long long)g_scene, g_scene ? g32(g_scene + 0x280) : 0, d);
            // (what every guest thread waits for: the owner's black screen after a retry, where the play state never
            // came - the next occurrence's log says where the game stopped)
            static int dumps;
            if (dumps++ < 3) {
                extern void kernel_dump_threads(void);
                extern void audio_guard_report(const char *when);
                kernel_dump_threads(), audio_guard_report("no play state");
            }
            course_started("fallback");
        }
        if (course_scene_due && left_map_at && now - left_map_at > 600) {
            uint64_t q = g64(UI_QUEUE), sc = g64(SCENE_STATE);
            char d[256];
            hundred_flow_describe(d, sizeof d);
            LOG("[mod] bridge: no course scene 10 s after leaving the map: CourseIn ran %u times since, queued 0x80 %u "
                "times; event queue %d of %d, scene change under way %d (flow: %s)\n", course_in_runs, course_in_posts,
                q ? (int)g32(q + 0x578) : -1, q ? (int)g32(q + 0x57c) : -1, sc ? (int)g8(sc + 0x344) : -1, d);
            left_map_at = 0;
            static int dumps;
            if (dumps++ < 3) {
                extern void kernel_dump_threads(void);
                extern void audio_guard_report(const char *when);
                kernel_dump_threads(), audio_guard_report("no course scene");
            }
        }
        // (test) RECOMP_MOD_TEST_START_DEAF=<n>: the first n New Game / Continue tries press nothing, as when SMM2's
        // menu doesn't take them (the retries, the give-up, leaving meanwhile)
        if (drv == DRV_CONTINUE || drv == DRV_NEW_GAME) {
            static long deaf_left = -1;
            static uint64_t deaf_try = ~0ull;
            static bool deaf;
            if (deaf_left < 0) deaf_left = getenv("RECOMP_MOD_TEST_START_DEAF") ? atol(getenv("RECOMP_MOD_TEST_START_DEAF")) : 0;
            if (deaf_try != drv_since && tab_target < 0 && pending_tab < 0) {
                deaf_try = drv_since, deaf = deaf_left > 0;
                if (deaf) deaf_left--, LOG("[mod] bridge: (test) this try presses nothing (%ld more)\n", deaf_left);
            }
            if (deaf) b = 0;
        }
        if (awaiting_next && next_menu_since && now - next_menu_since > 300) {
            // back on the menu after a clear and no map walk: Quit on the result screen, the run is kept
            awaiting_next = false, next_menu_since = 0;
            int d = run_d;
            run_d = -1;
            LOG("[mod] bridge: Quit on the result screen (difficulty %d): the run is kept\n", d);
            result(HUNDRED_GIVEUP_SAVE);
        }
        g_test_buttons = b;
        // (the lease outlasts a late wake: this thread sleeps 20 ms but on a busy Mac it came late by more than 4
        // frames, so held buttons dropped between wakes - the autoplay's Right + Y flickered and its Minus hold never
        // finished SMM2's "Skip!" count (~112 frames, a release restarts it): 11 minutes of "Skip!" at 37 fps.
        // b = 0 still releases at the next wake)
        g_test_buttons_until = b ? now + 30 : 0;
    }
    return NULL;
}

static void test_result(int outcome);
static void result(int outcome) {
    if (test_difficulty() >= 0) test_result(outcome);
    else hundred_course_result(outcome);
}

// The run side back to no run: nothing pressed or waited for. (The server keeps whatever run it holds.)
static void run_side_reset(void) {
    run_d = -1;
    tab_target = -1, tab_via = -1, tab_presses = 0, tab_moved = false, page_stale = false, pending_tab = -1;
    play_queued = over_save = false;
    started_pending = course_waiting = false;
    awaiting_next = false, next_menu_since = 0;
    start_tries = 0, start_acked = false;
    set_drv(DRV_IDLE);
}

// A New Game / Continue that SMM2 never took: the run as it was (a New Game's fresh run wasn't sent: the saved one's
// record again), the run side reset, and the flow back on its select (HUNDRED_ERROR)
extern void endless_restore_run(int d);  // endless.c
static void start_failed(const char *what) {
    int d = run_d;
    LOG("[mod] bridge: SMM2's Endless menu didn't take %s (difficulty %d, %d tries, its Disp %llu frames ago): the run "
        "stays as it was, back to the select\n", what, d, start_tries,
        (unsigned long long)(renderer_present_count() - menu_seen));
    if (!start_acked) endless_restore_run(d);
    run_side_reset();
    result(HUNDRED_ERROR);
}

// (driver thread) a New Game / Continue try SMM2 didn't take (hundred_start.h's verdict): the presses again while its
// menu is still up, HS_TRIES in all, then the run side gives up
static void start_retry(uint64_t now, const char *what) {
    if (hs_start_verdict(drv == DRV_CONTINUE ? HS_CONTINUE : HS_NEW_GAME, over_save, ~0ull, false, start_tries,
                         now - menu_seen <= 10) == HS_AGAIN) {
        start_tries++;
        LOG("[mod] bridge: SMM2's Endless menu didn't take %s (try %d): pressed again\n", what, start_tries);
        tab_moved = false;  // (the focus is on the buttons by now: Down would take it to Back)
        drv_since = now;
        return;
    }
    start_tries++;
    start_failed(what);
}

static void driver_start(void) {
    pthread_t th;
    pthread_create(&th, NULL, driver, NULL);
    pthread_detach(th);
}

// ---- the Endless menu page, caught in its Disp state (v3.0.3: page state machine registered at main+0x1a23f50)
#define MENU_DISP_EXEC MAIN_ADDR(0x1a24bf0)
#define MENU_TAB0 MAIN_ADDR(0x1a22260)  // the four tab handlers, 0xc0 apart (Easy .. Super Expert)

// Challenge Modes on SMM2's side: on SMM2's Endless menu, ZL / ZR or a tap on its header ("ZL < Endless Challenge >
// ZR", relabel.c; the header's band at the top left) switch to the 100 Mario Challenge. A press is caught both on the
// driver thread (50 Hz) and on the menu's Disp, and is good for a second: the Disp doesn't run while the menu changes
// difficulty or redraws its map (as right after each switch), and a press then used to be lost.
extern bool touch_first(int32_t *x, int32_t *y);  // runtime/hle/touch.c
static volatile uint64_t switch_press_at;  // presented frame of the last ZL / ZR press or header touch (0: none)
static volatile bool switch_blocked;       // after a switch: nothing counts until ZL, ZR and the touch are let go
static void switch_sample(uint64_t *prev_b, bool *prev_touch, uint64_t now) {
    uint64_t b = input_player_buttons() & (1u << 8 | 1u << 9);  // ZL, ZR
    int32_t x = 0, y = 0;
    bool down = touch_first(&x, &y), touch = down && x >= 90 && x < 760 && y < 90;
    if (switch_blocked) {
        if (!b && !down) switch_blocked = false;
    } else if ((b & ~*prev_b) || (touch && !*prev_touch)) {
        switch_press_at = now ? now : 1;
    }
    *prev_b = b, *prev_touch = touch;
}
static bool mode_switch_pressed(uint64_t now) {
    static uint64_t prev_b;
    static bool prev_touch;
    switch_sample(&prev_b, &prev_touch, now);
    uint64_t at = switch_press_at;
    if (!at) return false;
    switch_press_at = 0;
    return now - at < 60;
}

// choose the difficulty asked for (pending_tab) the way the tab buttons do, on the menu page's Disp
static void select_pending_tab(Cpu *c, uint64_t page) {
    if (pending_tab < 0) return;
    int d = pending_tab;
    uint64_t save[8];
    memcpy(save, c->x, sizeof save);
    c->x[0] = g64(page + 0x48);  // (the tab buttons' handlers get the page's owner [obs: their this = page+0x48])
    // (a handler does nothing for the difficulty already shown (main+0x2c3f618): another one first, so the page
    // redraws the run as the records say now [inf, main+0x1a22260])
    s32(MAIN_ADDR(0x2c3f618), (uint32_t)(d + 1) % 4);
    if (c->x[0]) guest_call(c, MENU_TAB0 + 0xc0ull * (uint64_t)d);
    memcpy(c->x, save, sizeof save);
    pending_tab = -1, page_stale = false;
    MLOG("bridge: difficulty %d selected\n", d);
}

// Inside Challenge Modes (hybrid.h hy_hundred_part): from Course World's Endless Activate (or the menu's first Disp)
// until the menu's Disappear towards Course World. A course of a run, its result screen and the pause are inside. In
// split mode only then is a course request about a course the hub dealt the mod's: mod_hundred_rules() stays true in
// Course World after a 100 Mario visit (the mode the next one opens on).
static volatile bool in_challenge;
bool hundred_in_challenge(void) { return in_challenge; }

static void menu_disp(Cpu *c) {
    pthread_once(&once, driver_start);  // (its thread also catches the Challenge Modes presses)
    in_challenge = true;
    uint64_t now0 = renderer_present_count();
    bool opened = opening_since;  // (the flow opened as the menu was asked for: not again, even if B closed it)
    opening_since = 0;
    if (drv == DRV_BROKEN && broken_d >= 0 && broken_tap > drv_since) {  // (back after a corrupt course)
        LOG("[mod] bridge: back on the Endless menu after the corrupt course: Continue\n");
        tab_target = broken_d, broken_d = -1, over_save = false, tab_moved = false;
        set_drv(DRV_CONTINUE);
    }
    // (re)entering the menu with no run going: Challenge Modes opens on the mode used last
    if (mod_hundred_offered() && test_difficulty() < 0 && run_d < 0 && now0 - menu_seen > 30 && g_mod.mode_endless &&
        !mod_smm2_session() && !hundred_flow_active() && !leaving_won && !suspending)
        mod_set_smm2_session(true);
    // (SMM2's own Endless Challenge: 100 Mario not offered, or Challenge Modes on Endless)
    if ((!mod_hundred_offered() || mod_smm2_session()) && test_difficulty() < 0) {
        bool settled = now0 - menu_seen <= 30;
        menu_seen = now0;
        select_pending_tab(c, c->x[0]);  // (after a switch: the page shows the records as this mode sees them)
        guest_call_orig(c, MENU_DISP_EXEC);
        if (mod_hundred_offered() && settled && mode_switch_pressed(now0)) {
            LOG("[mod] bridge: Challenge Modes: to the 100 Mario Challenge\n");
            switch_blocked = true;
            // (the records are 100 Mario's from here on (endless_apply_mode), but the page keeps the buttons it
            // drew for SMM2's run until its tab changes: hundred_run_start's L / R pass another tab first)
            page_stale = true;
            mod_remember_mode(false);
            mod_set_smm2_session(false);
            hundred_flow_open();
        }
        return;
    }
    uint64_t page = c->x[0], now = now0;
    bool back = now - menu_seen > 30;  // (first Disp frame after a while: the menu is (back) on screen)
    menu_page = page, menu_seen = now;
    select_pending_tab(c, page);
    guest_call_orig(c, MENU_DISP_EXEC);
    if (back && leaving_won) {  // a won run: SMM2 is back on its menu, ready for the next one
        leaving_won = suspending = false;
        set_drv(DRV_IDLE);
        LOG("[mod] bridge: back on SMM2's Endless menu after the win\n");
        return;
    }
    if (back && awaiting_next && !suspending) next_menu_since = now;  // (Next walks Mario on the map; Quit doesn't)
    if (back && suspending) {  // Save & Quit done: the game is back on its Endless menu
        suspending = false, awaiting_next = false;
        int d = run_d;
        run_d = -1;
        set_drv(DRV_IDLE);
        LOG("[mod] bridge: Save & Quit done (difficulty %d)\n", d);
        result(HUNDRED_GIVEUP_SAVE);
        return;
    }
    if (!back || run_d >= 0) return;
    if (test_difficulty() >= 0) {
        LOG("[mod] bridge: Endless menu entered: flow test run\n");
        const char *cont = getenv("RECOMP_MOD_FLOW_TEST_CONTINUE");
        hundred_run_start(test_difficulty(), cont && atoi(cont));
    } else if (!opened && !hundred_flow_active()) {  // (normally it opened already, seq_activate below)
        LOG("[mod] bridge: Endless menu entered: the 100 Mario flow opens\n");
        hundred_flow_open();
    }
}

// ---- Challenge Modes chosen on Course World: the 100 Mario select comes instead of SMM2's Endless menu
// Course World's Endless sub-sequence (NetworkEndlessModeSeq, registered at main+0x1b20910) leaves its Idle for
// Activate (index 2, exec main+0x1a22730) once Course World has the run records (its status download: the spinner).
// Activate's first frame activates the menu page; the next ones wait for the page and go on to Appear, which brings
// the menu in (its In) [obs research/decomp/menus/v303/endlessseq; frames 4852 / 4856 / 4882 for Activate, the
// menu's Appear and its first Disp]. In the 100 Mario mode the flow opens on that first frame and Activate is held
// until the select has faded in over Course World, so SMM2's menu comes in under it unseen. (The flow used to open
// on the menu's first Disp, and SMM2's Endless menu showed for half a second before the select.) A run's Save & Quit
// comes back without Activate (the sequence is in Appear at once, its menu up under SMM2's fade from black [obs]):
// menu_disp reports it there and the select fades in over that menu, as before.
#define SEQ_ACTIVATE_EXEC MAIN_ADDR(0x1a22730)
__attribute__((weak)) bool hundred_flow_covering(void) { return true; }

static void seq_activate(Cpu *c) {
    uint64_t now = renderer_present_count();
    if (g32(c->x[0] + 0x244) == 0) {
        in_challenge = true;
        // (menu_disp's conditions for opening: no run going or coming back, Challenge Modes on 100 Mario)
        if (test_difficulty() < 0 && hs_flow_opens(mod_hundred_offered(), g_mod.mode_endless, mod_smm2_session(), run_d,
                                                   hundred_flow_active(), leaving_won, suspending)) {
            LOG("[mod] bridge: Challenge Modes chosen: the 100 Mario flow opens\n");
            opening_since = now ? now : 1;
            hundred_flow_open();
        } else if (mod_hundred_offered() && test_difficulty() < 0 && !g_mod.mode_endless && !mod_smm2_session()) {
            // (100 Mario is the mode, yet SMM2's menu comes: say what held the flow back)
            LOG("[mod] bridge: Challenge Modes chosen, the flow doesn't open: run %d, driver %d, flow up %d, won %d, "
                "suspending %d\n", run_d, drv, hundred_flow_active(), leaving_won, suspending);
        }
    } else if (opening_since && !hundred_flow_covering() && now - opening_since < 40) {
        return;  // (the select is still fading in: the menu waits; at most 40 frames, e.g. a switch to Endless)
    }
    guest_call_orig(c, SEQ_ACTIVATE_EXEC);
}

// ---- back from a run's Save & Quit (from the pause, or Quit on the result screen): black until the select
// SMM2's scene changes go through its resident fade (ResidentSeq/UISceneFadeSeq): Out (enter main+0x192f1a0, exec
// main+0x192f470: the Out animation, 30 frames for the plain black one), then a state that only waits, the screen
// black, while the next scene loads (enter main+0x192f580), then In (main+0x192f5a0) [obs research/decomp (the
// fade's state functions); frames 8730 / 8761 / 8771 for Out, black and In on the way back after a Quit]. The way
// back to the Endless menu skips Activate (above): the menu is up under SMM2's fade from black, and the select used
// to come over it ~0.3 s later. So on that black the flow's own black comes up and stays, and the select comes out
// of it when the menu reports the run (menu_disp: HUNDRED_GIVEUP_SAVE). (A won run goes back under the flow's
// ending; a game over goes through SMM2's GAME OVER scene to Course World, not the menu [obs]: neither shows it.)
#define FADE_OUT_ENTER MAIN_ADDR(0x192f1a0)
#define FADE_BLACK_ENTER MAIN_ADDR(0x192f580)
__attribute__((weak)) void hundred_flow_cover(void) {}
static volatile uint64_t fade_page;  // the fade's page (its Out's this): the black state's enter is a bare return

static void fade_out(Cpu *c) {
    fade_page = c->x[0];
    guest_call_orig(c, FADE_OUT_ENTER);
}
static void fade_black(Cpu *c) {
    guest_call_orig(c, FADE_BLACK_ENTER);
    if (c->x[0] != fade_page || test_difficulty() >= 0 || !mod_hundred_rules() || leaving_won) return;
    if (suspending && run_d >= 0) {
        LOG("[mod] bridge: SMM2 goes back to its Endless menu: the flow keeps the screen black\n");
        hundred_flow_cover();
    }
}

// ---- the course's start with SMM2's course-in card (the "SMM1 course card" setting off)
// The Endless menu's CourseIn state (index 0xb of its machine; exec main+0x1a258f0) posts 0x80 (to the course) every
// frame once the map Mario's Decide animation is over [obs research/decomp/mods/menu]. The flow's map and iris come
// first: the state is held (its exec not run) until the flow is ready (hundred_flow_ready_to_start), so SMM2 changes
// scene under the flow's black and its card shows whole; the course scene's first state tells the flow
// (hundred_flow_course_in), which lets go of the black. The play scene's two download states (cCourseListDownLoad,
// enter main+0x1bbb820; cCourseDataDownLoad, enter main+0x1bbb9a0) and the course start request are where the course
// scene shows first [obs research/specs/endless-challenge.md 4.3].
#define MENU_COURSEIN_EXEC MAIN_ADDR(0x1a258f0)
#define PLAY_LIST_DOWNLOAD_ENTER MAIN_ADDR(0x1bbb820)
#define PLAY_DATA_DOWNLOAD_ENTER MAIN_ADDR(0x1bbb9a0)
// (course_scene_due, above: the CourseIn was let go, the next course scene goes to the flow)
__attribute__((weak)) void hundred_flow_course_in(void) {}

bool bridge_start_hidden(void);
static void menu_course_in(Cpu *c) {
    if (run_d >= 0 && mod_hundred_rules() && test_difficulty() < 0 && hundred_smm1_card()) {
        extern void quick_retry_find_fade_page(Cpu *c);  // (for bridge_start_hidden's writes, quick_retry.c)
        quick_retry_find_fade_page(c);
        // Under SMM1's map and card (#145) SMM2's map isn't seen: its Mario's Decide animation (130 frames), which the
        // exec waits for before it posts 0x80, isn't waited for. The exec looks the animation up through the map
        // (its +0x288, then +0x238; none: no wait [obs 0x7101a258f0]); that pointer reads 0 for this one call, and the
        // game's own exec posts 0x80 as it does once the animation is over.
        uint64_t map = g64(c->x[0] + 0x288);
        if (bridge_start_hidden() && map) {
            static uint64_t said;
            if (said != started_since + 1) said = started_since + 1, LOG("[mod] SMM1 card: SMM2's hidden map Play not waited for\n");
            uint64_t anim = g64(map + 0x238);
            s64(map + 0x238, 0);
            guest_call_orig(c, MENU_COURSEIN_EXEC);
            s64(map + 0x238, anim);
            return;
        }
    }
    if (run_d >= 0 && mod_hundred_rules() && test_difficulty() < 0 && !hundred_smm1_card()) {
        static bool held;
        if (!hundred_flow_ready_to_start()) {
            if (!held) held = true, LOG("[mod] bridge: Play pressed on SMM2's map: it waits for the flow's map\n");
            return;
        }
        if (held || !course_scene_due) {
            held = false, course_scene_due = true;
            LOG("[mod] bridge: SMM2 leaves its map for the course\n");
            mod_burst("courseIn", 480);
            left_map_at = renderer_present_count(), course_in_runs = course_in_posts = 0;
        }
    }
    uint64_t q = left_map_at ? g64(UI_QUEUE) : 0;
    int queued = q ? (int)g32(q + 0x578) : 0;
    guest_call_orig(c, MENU_COURSEIN_EXEC);
    if (q) course_in_runs++, course_in_posts += (int)g32(q + 0x578) > queued;
}
static void course_scene(const char *why) {
    if (!course_scene_due) return;
    course_scene_due = false, left_map_at = 0;
    LOG("[mod] bridge: SMM2's course scene (%s): its card comes\n", why);
    if (test_difficulty() < 0) hundred_flow_course_in();
}
static void play_list_download(Cpu *c) {
    mod_timing("state cCourseListDownLoad");
    course_scene("course list");
    guest_call_orig(c, PLAY_LIST_DOWNLOAD_ENTER);
}
static void play_data_download(Cpu *c) {
    mod_timing("state cCourseDataDownLoad");
    course_scene("course data");
    guest_call_orig(c, PLAY_DATA_DOWNLOAD_ENTER);
}

// ---- SMM2's pause during a run course -> SMM1's pause (the flow's)
// The Endless play scene's pause state (cPausePlay, index 3 of its machine at scene+0x238) runs this exec each frame
// (the scene's virtual at vtable+0x390: v3.0.3 main+0x1bba050, the Endless play scene's only). With a 100 Mario run
// the pause menu is not opened: the play stays held in that state while the flow shows SMM1's pause, and its choice
// leaves the state the way the menu's own items do: resume -> state 1 (as when the menu closes), Start Over -> 0x13
// cRestartEndlessMode, Save & Quit -> 0x12 cSuspendEndlessMode (as after the confirm window's Yes).
// [obs: 0x7101bba050, 0x7101bbad00, 0x7101bbb350]
#define PAUSE_EXEC MAIN_ADDR(0x1bba050)
#define CHANGE_STATE MAIN_ADDR(0x8b9320)  // (machine, state index)
#define PAUSE_FLAGS MAIN_ADDR(0x2a37ed8)  // ptr: +0x330 bit 0 cleared when the pause closes
#define RUN_OBJECT MAIN_ADDR(0x2c56bb0)   // ptr: the Endless run (+0x49: u16 cleared before a suspend)
enum { PAUSE_NONE, PAUSE_RESUME, PAUSE_RETRY, PAUSE_SAVE_QUIT };
static volatile int pause_cmd;
static volatile bool paused, restart_from_pause;
static void test_pause(void);

static void change_state(Cpu *c, uint64_t machine, uint32_t st) {
    uint64_t save[8];
    memcpy(save, c->x, sizeof save);
    c->x[0] = machine, c->x[1] = st;
    guest_call(c, CHANGE_STATE);
    memcpy(c->x, save, sizeof save);
}

static void vcall(Cpu *c, uint64_t obj, uint32_t slot) {
    uint64_t save[8];
    memcpy(save, c->x, sizeof save);
    c->x[0] = obj;
    guest_call(c, g64(g64(obj) + slot));
    memcpy(c->x, save, sizeof save);
}

static void pause_exec(Cpu *c) {
    uint64_t s = c->x[0];
    pause_seen_at = renderer_present_count();
    // (owner, 2026-10-19: SMM2's own pause during a run; its Save & Quit suspends the run. The SMM1 pause below only
    // with RECOMP_MOD_SMM1_PAUSE=1.)
    static int smm1_pause = -1;
    if (smm1_pause < 0) smm1_pause = getenv("RECOMP_MOD_SMM1_PAUSE") && atoi(getenv("RECOMP_MOD_SMM1_PAUSE"));
    if (!smm1_pause || !mod_hundred_rules() || run_d < 0) { guest_call_orig(c, PAUSE_EXEC); return; }
    uint64_t p = g64(s + 0x2e0);
    uint32_t ps = p ? g32(p + 0xa8) - 3 : 99;
    bool ps_on = ps < 4 && ((0xbu >> ps) & 1);
    if (ps_on && g32(p + 0x248) == 5) { guest_call_orig(c, PAUSE_EXEC); return; }  // (the game's own skip path)
    if (g32(s + 0x244) == 0) {  // just paused
        s32(s + 0x280, 1);
        if (ps_on) vcall(c, p, 0xb0);  // (what the pause does first, as the game's own)
        pause_cmd = PAUSE_NONE, paused = true;
        LOG("[mod] bridge: paused (SMM1's pause)\n");
        mod_shot("paused", 60);
        if (g_mod.log) {  // the machine's first states (enter / exec / exit member pointers), for the record
            uint64_t tab = g64(s + 0x268);
            for (int i = 0; i < 3 && tab; i++)
                LOG("[mod]   play state %d: enter %llx/%llx exec %llx/%llx exit %llx/%llx\n", i,
                    (unsigned long long)g64(tab + 0x40 * i + 0x10), (unsigned long long)g64(tab + 0x40 * i + 0x18),
                    (unsigned long long)g64(tab + 0x40 * i + 0x20), (unsigned long long)g64(tab + 0x40 * i + 0x28),
                    (unsigned long long)g64(tab + 0x40 * i + 0x30), (unsigned long long)g64(tab + 0x40 * i + 0x38));
        }
        if (test_difficulty() >= 0) test_pause();
        else hundred_flow_pause();
        return;
    }
    int cmd = pause_cmd;
    if (cmd == PAUSE_NONE) return;
    pause_cmd = PAUSE_NONE, paused = false;
    uint64_t flags = g64(PAUSE_FLAGS);
    switch (cmd) {
    case PAUSE_RESUME:
        if (flags) s32(flags + 0x330, g32(flags + 0x330) & ~1u);
        s32(s + 0x280, 4);
        change_state(c, s + 0x238, 1);
        LOG("[mod] bridge: pause closed, the course goes on\n");
        break;
    case PAUSE_RETRY:
        restart_from_pause = true;
        s32(s + 0x280, 4);
        change_state(c, s + 0x238, 0x13);
        LOG("[mod] bridge: Start Over\n");
        break;
    case PAUSE_SAVE_QUIT:
        suspending = true;
        s8(s + 0x2c0, 1);
        s32(s + 0x280, 4);
        change_state(c, s + 0x238, 0x12);
        if (g64(RUN_OBJECT)) s16(g64(RUN_OBJECT) + 0x49, 0);
        LOG("[mod] bridge: Save & Quit from the pause\n");
        break;
    }
}

// The play state (index 1 of the same machine; exec = the Endless scene's virtual at vtable+0x350, main+0x1bb9440)
// runs while the course plays: its first frame after a course start (or a retry) is when the course is on screen
// and playing, and the flow hears hundred_flow_course_started() then. (Fallback: 10 s after the start request.)
#define PLAY_EXEC MAIN_ADDR(0x1bb9440)

static void course_started(const char *why) {
    if (!started_pending) return;
    started_pending = false;
    first_play_at = renderer_present_count();
    MLOG("bridge: course on screen (%s)\n", why);
    mod_shot("playing", 120);
    if (test_difficulty() < 0) hundred_flow_course_started();
}

// The course being played is an Endless / 100 Mario run's (SMM2's Endless and SMM1's 100 Mario keep records): the
// Endless scene's play state ran within a few frames of the last player update (games/smm2/trace.c, lanky.c).
bool bridge_endless_course(void) {
    extern uint64_t lanky_last_player_update(void);
    uint64_t p = lanky_last_player_update(), e = endless_play_at;
    return e && e + 30 >= p;
}

// (test) RECOMP_MOD_TEST_PIT=<frames>[:<jitter>]: after <frames> (+ 0..<jitter>, a different amount each attempt) play
// frames of an attempt, player 1 is put below the course: a pit miss, the game's own, wherever the attempt got to (deep
// into a busy course with RECOMP_MOD_AUTOPLAY): many misses on one course after another, quick level return on or off.
static void test_pit(void) {
    static const char *spec;
    static bool read;
    static long base, jitter, frames, want, n;
    static uint64_t attempt;
    if (!read) read = true, spec = getenv("RECOMP_MOD_TEST_PIT"), spec && sscanf(spec, "%ld:%ld", &base, &jitter);
    if (!spec || base <= 0) return;
    if (attempt != miss_at + 1) attempt = miss_at + 1, frames = 0, want = base + (jitter > 0 ? (n++ * 97) % (jitter + 1) : 0);
    if (started_pending || g_present_hidden) { frames = 0; return; }  // (from the attempt's start on screen)
    if (++frames < want || frames > want + 60) return;
    uint64_t pm = g64(MAIN_ADDR(0x2c19290)), pl = pm ? g64(pm + 0x28) : 0;  // (lanky.c PLAYERS: player 1)
    if (!pl) return;
    float y = -400.0f, vy = -20.0f;
    uint32_t w, wv;
    memcpy(&w, &y, 4), memcpy(&wv, &vy, 4);
    if (frames == want) LOG("[mod] test pit: player 1 below the course after %ld play frames\n", frames);
    s32(pl + 0x234, w), s32(pl + 0x240, wv);  // (y: lanky.c / smw_goal.c's +0x234; vy +0x240), for a second
}

__attribute__((weak)) void hundred_flow_course_ready(void) {}
__attribute__((weak)) bool hundred_flow_card_shown(void) { return false; }

static bool froze;  // (course_held set the pause's world stop)
static bool course_held(void) {
    // A course loaded underneath the flow's screens waits at its first play frame until the flow lets it go
    // (hundred_flow_ready_to_start), so it doesn't run hidden: with SMM2's card once the flow's iris has closed, with
    // SMM1's card once that card has gone. SMM1 plays its card's Out (150 frames) after the course has loaded and
    // starts the course after it [obs SMM1 0x02547e40: MarioClubIn -> MarioClubOut -> Out; research/specs/
    // smm1-100mario-screens.md 4.2]: the flow hears that the course is here (hundred_flow_course_ready) on the first
    // held frame. (#145: the course used to play under the card's Out, 2.5 s of a still card while Mario could move.)
    static uint64_t held_since, first_held;
    static bool card_was;
    if (started_pending && run_d >= 0 && mod_hundred_rules() && test_difficulty() < 0 && !hundred_flow_ready_to_start()) {
        uint64_t now = renderer_present_count();
        bool card = hundred_flow_card_shown();
        if (!course_waiting) {
            course_waiting = true, held_since = first_held = now, card_was = card;
            LOG("[mod] bridge: the course waits for the flow's card\n");
            if (hundred_smm1_card()) hundred_flow_course_ready();
        }
        if (card && !card_was) held_since = now;  // (10 s from the card's coming: the flow's map before it is timed)
        card_was = card;
        if (now - held_since < 600 && now - first_held < 2400) {
            // Holding the play state doesn't stop the course: the player and the objects are updated by the course
            // scene whatever the Endless scene's state, and Mario ran under the card [obs: his x moved through the
            // hold, 2026-12-16]. The pause's world stop does: bit 0 of *PAUSE_FLAGS + 0x330, set while SMM2's pause is
            // open and cleared when it closes (pause_exec). Set while the course waits under SMM1's card (Mario stood
            // still through the card's Out [obs]); cleared when it goes.
            uint64_t pf = g64(PAUSE_FLAGS);
            if (pf && hundred_smm1_card() && !(g32(pf + 0x330) & 1)) s32(pf + 0x330, g32(pf + 0x330) | 1), froze = true;
            return true;
        }
        // (10 s: never in a good run; owner, 2026-10-22, once stayed black after a miss) say why, and let it go
        char d[256];
        hundred_flow_describe(d, sizeof d);
        LOG("[mod] bridge: the course waited %llu s for the flow: let go (flow: %s)\n",
            (unsigned long long)(now - first_held) / 60, d);
        started_pending = false;
        if (test_difficulty() < 0) hundred_flow_course_started();
    }
    if (froze) {
        uint64_t pf = g64(PAUSE_FLAGS);
        if (pf) s32(pf + 0x330, g32(pf + 0x330) & ~1u);
        froze = false;
    }
    return false;
}

static void play_exec(Cpu *c) {
    g_scene = c->x[0];
    test_pit();
    coop_test_tick(c);
    if (course_held()) return;
    if (course_waiting) {
        // The play state's exec does its entry on the state's first frame only: with the machine's frame count
        // (+0x244) at 0 it resets its step (+0x280) to 0, and steps 0-2 start the play (the page at +0x298, the
        // course's own start calls) before step 3, the play itself, which opens the pause when Start is pressed
        // [obs 0x7101bb9460: frames 0 -> step 0; steps > 3 do nothing]. The held frames counted, so the exec first ran
        // hundreds of frames into the state, with the step the previous state left (4): no entry, and the play
        // never took the pause. Start set the pause's world stop and nothing more, the course stood still for good
        // (#145). Held, the course is at its first play frame: the exec sees it as that frame (hundred_start.h).
        s32(c->x[0] + 0x244, hs_play_frames_on_release(true, g32(c->x[0] + 0x244)));
        course_waiting = false, LOG("[mod] bridge: the course starts\n");
    }
    extern void quick_retry_play_state(void);  // (quick_retry.c: the course is playing again after a miss)
    quick_retry_play_state();
    endless_play_at = renderer_present_count();
    if (started_pending) course_started("play state");
    guest_call_orig(c, PLAY_EXEC);
}

// A 100 Mario course is on its way under SMM1's map and card: the run side is taking SMM2 to it (New Game / Continue,
// the map's Play, after a clear's Next) or SMM2 has started it, the flow covers the screen, and the course hasn't
// reached its first play frame yet (menu_course_in and quick_retry.c end SMM2's hidden waits then)
bool bridge_start_hidden(void) {
    int d = drv;
    bool on_way = started_pending || d == DRV_NEW_GAME || d == DRV_CONTINUE || d == DRV_PLAY || d == DRV_AFTER_CLEAR;
    return run_d >= 0 && mod_hundred_rules() && test_difficulty() < 0 && hundred_smm1_card() && on_way &&
           hundred_flow_active() && !course_waiting;
}

// ---- SMM2's skip hint (cExplainSlidePass, play state 0x10): on the 4th attempt at a course (after 3 misses) SMM2
// explains the skip in a window before the course plays, while the player has skipped fewer than 3 times
// (research/specs/endless-challenge.md 2.5). PreCheck (state 0x0f, exec main+0x1bba8d0) decides it once the scene
// fade is done; the window's state waits for its answer (message 6) [obs main+0x1bbac20].
// (test) RECOMP_MOD_TEST_SKIP_HINT=1: the hint comes at the next course start, whatever the attempt.
#define PRECHECK_EXEC MAIN_ADDR(0x1bba8d0)
#define EXPLAIN_ENTER MAIN_ADDR(0x1bbab80)
#define EXPLAIN_EXEC MAIN_ADDR(0x1bbac20)
static void precheck_exec(Cpu *c) {
    uint64_t s = c->x[0];
    g_scene = s;
    uint32_t before = g32(s + 0x280);
    guest_call_orig(c, PRECHECK_EXEC);
    static int nlog;
    if (getenv("RECOMP_MOD_TEST_SKIP_HINT") && nlog < 6 && before != g32(s + 0x280))
        nlog++, LOG("[mod] bridge: (test) pre-check state %u -> %u, run %llx\n", before, g32(s + 0x280), (unsigned long long)g64(RUN_OBJECT));
    static int force = -1;
    if (force < 0) force = getenv("RECOMP_MOD_TEST_SKIP_HINT") && atoi(getenv("RECOMP_MOD_TEST_SKIP_HINT"));
    uint64_t run = g64(RUN_OBJECT);
    if (before != 3 && g32(s + 0x280) == 3 && run)
        MLOG("bridge: course pre-check (run from the menu %u, hint shown %u, attempt %u)\n", g8(run + 0x49),
             g8(run + 0x4a), g8(run + 0x4b));
    if (force && before == 2 && g32(s + 0x280) == 3 && run && !g8(run + 0x4a)) {
        LOG("[mod] bridge: (test) SMM2's skip hint on this attempt\n");
        s8(run + 0x4a, 1);
        change_state(c, s + 0x238, 0x10);
    }
}
static void explain_enter(Cpu *c) {
    LOG("[mod] bridge: SMM2's skip hint window (4th attempt)\n");
    hint_up = true;
    mod_shot("hint", 30), mod_shot("hint", 120);
    guest_call_orig(c, EXPLAIN_ENTER);
}
static void explain_exec(Cpu *c) {
    uint64_t s = c->x[0];
    guest_call_orig(c, EXPLAIN_EXEC);
    static uint64_t logged_for;
    if (g32(s + 0x280) == 4 && logged_for != started_since) logged_for = started_since, LOG("[mod] bridge: the skip hint answered\n");
    if (g32(s + 0x280) != 0x10) hint_up = false;
}

// ---- Start Over in a co-op course: SMM2's restart (the Endless play scene's cRestartEndlessMode, state 0x13: its
// exec) takes down the player in slot 0 only (the player kill 0x71015a8270 with 1, the restart's, and +0x48c bit 7),
// then waits (cWaitRestartEndlessMode) for the miss that restarts the course. With co-op's other players standing,
// SMM2's local multiplayer rule put the one taken down in a bubble instead, and the wait never ended (owner, 2026-12-27:
// the bubble popped, the game stopped). Here every other player standing is taken down the same way first, so all are
// down and the course restarts as after any miss. [obs v3.0.3 0x7101bbb350, 0x71015a8270; the table 0x7101bb9a50]
#define RESTART_EXEC MAIN_ADDR(0x1bbb350)
#define PLAYER_KILL MAIN_ADDR(0x15a8270)  // (player, restart) -> taken down
static void restart_exec(Cpu *c) {
    if (coop_in_course()) {
        uint64_t pm = g64(MAIN_ADDR(0x2c19290));
        int n = 0;
        coop_restart_begin();
        for (int i = 1; i < 4 && pm; i++) {
            uint64_t p = g64(pm + 0x28 + 8 * (uint64_t)i);
            if (!p || g32(p + 0x2424) == 3 || ((g8(p + 0x48c) >> 5) & 1)) continue;  // (none, down, in a bubble)
            uint64_t save[8];
            memcpy(save, c->x, sizeof save);
            c->x[0] = p, c->x[1] = 1;
            guest_call(c, PLAYER_KILL);
            bool down = c->x[0] & 1;
            memcpy(c->x, save, sizeof save);
            if (down) s32(p + 0x48c, g32(p + 0x48c) | 0x80), n++;
        }
        LOG("[mod] co-op: Start Over: %d other player(s) taken down with player 1\n", n);
    }
    guest_call_orig(c, RESTART_EXEC);
}

bool bridge_take_start_over(void) {  // endless.c: the life being posted is a Start Over
    bool v = restart_from_pause;
    restart_from_pause = false;
    return v;
}

// ---- RECOMP_MOD_SHOTS=<name>: window shots at the run's moments (tests and evidence), build/<name>_<n>_<what>.png
extern char g_window_shot_request[256];  // runtime/game_hooks.c (weak), saved by the renderer
struct shot { uint64_t at; char name[48]; };
static void *shot_later(void *arg) {
    struct shot *s = arg;
    while (renderer_present_count() < s->at) usleep(5000);
    static int n;
    snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/%s_%03d_%s.png", getenv("RECOMP_MOD_SHOTS"),
             ++n, s->name);
    free(s);
    return NULL;
}
static void mod_shot(const char *what, uint64_t after_frames) {
    if (!getenv("RECOMP_MOD_SHOTS")) return;
    struct shot *s = malloc(sizeof *s);
    s->at = renderer_present_count() + after_frames;
    snprintf(s->name, sizeof s->name, "%s", what);
    pthread_t th;
    pthread_create(&th, NULL, shot_later, s);
    pthread_detach(th);
}

// RECOMP_MOD_SHOT_BURST=<every>: a window shot every <every> frames for a while after the run's transitions (Next,
// SMM2 leaving its map), build/<RECOMP_MOD_SHOTS>_<n>_<what>.png
struct burst { uint64_t from, frames, every; char name[40]; };
static void *burst_run(void *arg) {
    struct burst *b = arg;
    static int n;
    for (uint64_t at = b->from; at < b->from + b->frames; at += b->every) {
        while (renderer_present_count() < at) usleep(2000);
        if (g_window_shot_request[0]) continue;
        snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/%s_b%04d_%s_%llu.png",
                 getenv("RECOMP_MOD_SHOTS") ? getenv("RECOMP_MOD_SHOTS") : "burst", ++n, b->name,
                 (unsigned long long)(at - b->from));
    }
    free(b);
    return NULL;
}
static void mod_burst(const char *what, uint64_t frames) {
    const char *e = getenv("RECOMP_MOD_SHOT_BURST");
    if (!e || atoi(e) <= 0) return;
    struct burst *b = malloc(sizeof *b);
    b->from = renderer_present_count(), b->frames = frames, b->every = (uint64_t)atoi(e);
    snprintf(b->name, sizeof b->name, "%s", what);
    pthread_t th;
    pthread_create(&th, NULL, burst_run, b);
    pthread_detach(th);
}

// ---- events from endless.c (the game's own requests)
void bridge_event(const char *what, uint32_t d) {
    pthread_once(&once, driver_start);
    if (!strcmp(what, "start") || !strcmp(what, "retry")) mod_shot(what, 300), mod_shot(what, 900);
    else if (!strcmp(what, "miss")) mod_shot(what, 20);
    else if (!strncmp(what, "clear", 5)) mod_shot("clear", 30), mod_shot("result", 600), mod_shot("result", 900);
    if (!strcmp(what, "start")) {
        course_scene("course start");
        drv = DRV_COURSE, drv_since = course_since = renderer_present_count();
        started_since = renderer_present_count(), started_pending = true;
    } else if (!strcmp(what, "miss")) {
        miss_at = renderer_present_count();
        drv = DRV_COURSE, drv_since = renderer_present_count();  // (SMM2 retries the course by itself)
        result(HUNDRED_MISS);
    } else if (!strcmp(what, "retry")) {  // (hooks.c: the course is set up again after a miss / Start Over)
        coop_restart_end();
        drv = DRV_COURSE, drv_since = renderer_present_count();  // (the autoplay's skip time counts on)
        LOG("[mod] bridge: the course again (retry)\n");
        extern void audio_guard_report(const char *when);  // (audio_guard.c: effects added / removed so far)
        audio_guard_report("retry");
        started_since = renderer_present_count(), started_pending = true;
    } else if (!strcmp(what, "clear") || !strcmp(what, "clear_last")) {
        // (the result screen's comment button wants the course's "comments on" flag, course global +0x860 [inf,
        // main+0x1be7d30]: our server takes comments on every course)
        uint64_t course = g64(MAIN_ADDR(0x2c4b710));
        if (course) s8(course + 0x860, 1);  // (not +0x861: that one greys the Tag button [obs])
        // SMM2's own clear: goal, fanfare, result screen (Boo / Like / Quit / Next) are the player's. Next shows up
        // as the map's Mario walk (HUNDRED_NEXT); Quit as the menu without it (HUNDRED_GIVEUP_SAVE).
        run_won = !strcmp(what, "clear_last");
        awaiting_next = true, next_menu_since = 0;
        // (the flow test, or the autoplay standing in for the player, presses Next itself)
        set_drv(test_difficulty() >= 0 || getenv("RECOMP_MOD_AUTOPLAY") ? DRV_AFTER_CLEAR : DRV_IDLE);
        result(HUNDRED_CLEAR);
    } else if (!strcmp(what, "skip")) {
        set_drv(DRV_IDLE);  // (SMM2's Endless starts the next course at once)
        result(HUNDRED_SKIP);
    } else if (!strcmp(what, "search") || !strcmp(what, "list")) {  // (the run's course search: Continue was taken)
        if (!start_acked && (drv == DRV_CONTINUE || drv == DRV_NEW_GAME)) MLOG("bridge: SMM2 took the %s\n", drv == DRV_CONTINUE ? "Continue" : "New Game");
        start_acked = true;
    } else if (!strcmp(what, "new")) {
        run_d = (int)d;
        start_acked = true;
        mod_shot("map", 200);
    } else if (!strcmp(what, "broken")) {  // "The course data is corrupt.": OK, then the run goes on (Play)
        LOG("[mod] bridge: a broken course: the window is answered, the next course comes\n");
        mod_shot("broken", 30), mod_shot("broken", 300), mod_shot("broken", 700), mod_shot("broken", 1200);
        broken_d = (int)d;
        set_drv(DRV_BROKEN);
        result(HUNDRED_SKIP);
    } else if (!strcmp(what, "suspend")) {
        suspend_posted = true;
        if (!leaving_won) suspending = true;
    }
}

// ---- the run side's API (hundred.h)
bool hundred_run_status(struct hundred_status *out) {
    endless_fill_status(out, run_d);
    return true;
}

bool hundred_run_start(int difficulty, bool resume_saved) {
    if (difficulty < 0 || difficulty > 3 || (!mod_hundred_rules() && test_difficulty() < 0)) return false;
    struct hundred_status st;
    endless_fill_status(&st, -1);
    if (!st.unlocked[difficulty]) return false;
    if (resume_saved && !st.can_continue[difficulty]) resume_saved = false;
    over_save = !resume_saved && st.can_continue[difficulty];
    pthread_once(&once, driver_start);
    endless_prepare_run(difficulty, resume_saved);
    run_d = difficulty;
    tab_target = difficulty, tab_via = -1, tab_presses = 0, tab_moved = false;
    start_tries = 0, start_acked = false;
    suspending = paused = false;
    set_drv(resume_saved ? DRV_CONTINUE : DRV_NEW_GAME);
    mod_shot("menu", 60), mod_shot("menu", 330);
    LOG("[mod] bridge: run %s, difficulty %d\n", resume_saved ? "continued" : "start", difficulty);
    return true;
}

bool hundred_play_next(void) {
    if (run_d < 0) return false;
    if (drv == DRV_AFTER_CLEAR) play_queued = true;
    else if (drv == DRV_IDLE) set_drv(DRV_PLAY);
    return true;
}

void hundred_play_resume(void) {
    if (paused) pause_cmd = PAUSE_RESUME;
}
void hundred_play_retry(void) {  // Start Over from the pause (after a miss SMM2's Endless retries by itself)
    if (paused) pause_cmd = PAUSE_RETRY;
}
void hundred_play_skip(void) { set_drv(DRV_SKIP); }

static void *post_async(void *path) {
    Json *j = srv_call("POST", (const char *)path, "{}", NULL);
    json_free(j);
    free(path);
    return NULL;
}

static void post_later(const char *what) {
    static const char *const diff[4] = {"easy", "normal", "expert", "super_expert"};
    if (run_d < 0) return;
    char *path = malloc(80);
    snprintf(path, 80, "/api/endless/%s/%s?ruleset=hundred", diff[run_d], what);
    pthread_t th;
    pthread_create(&th, NULL, post_async, path);
    pthread_detach(th);
}

// Save & Quit: from the pause, the pause's own suspend; after a clear, the result screen's Quit; else the map's
// Quit. The game posts the suspend itself; back on its menu the flow gets HUNDRED_GIVEUP_SAVE.
void hundred_run_save_quit(void) {
    if (run_d < 0) return;
    if (paused) { pause_cmd = PAUSE_SAVE_QUIT; return; }
    suspending = true, suspend_posted = false;
    set_drv(drv == DRV_AFTER_CLEAR ? DRV_RESULT_QUIT : DRV_SAVE_QUIT);
}

void hundred_run_finish(void) {
    LOG("[mod] bridge: run finished (difficulty %d)%s\n", run_d, run_won ? ": back to SMM2's menu" : "");
    mod_shot("finished", 300), mod_shot("finished", 900);  // (tests: what follows a game over / the ending)
    post_later("finish");
    endless_forget_run(run_d);
    run_d = -1;
    awaiting_next = false;
    if (run_won) {  // (won: the last result screen's Next became its Quit, SMM2 is going back to its menu)
        run_won = false;
        set_drv(DRV_IDLE);
    } else if (drv != DRV_RESULT_QUIT && drv != DRV_SAVE_QUIT) {
        set_drv(DRV_IDLE);
    }
}

// B on SMM1's difficulty select: SMM2's own Endless Challenge, whose menu is underneath (both challenges in one
// build). Leaving that menu (B there) ends it: the next visit opens 100 Mario again.
void hundred_flow_exit(void) {  // (B on SMM2's Endless menu underneath: Course World)
    LOG("[mod] bridge: back to Course World\n");
    pthread_once(&once, driver_start);
    back_since = renderer_present_count(), disappear_seen = 0;
    set_drv(DRV_BACK);
}
// After hundred_flow_exit: SMM2's Endless menu has finished leaving (its Disappear ran and has stopped), so Course
// World is what is under the select. (false until then; the flow also gives up waiting after a while)
bool hundred_menu_left(void) {
    uint64_t now = renderer_present_count();
    return back_since && disappear_seen > back_since && now - disappear_seen > 2;
}
// (the menu reaches its Disp about 45 frames after the flow opens on Activate; 300 frames: it never came)
bool hundred_menu_in(void) { return !opening_since || renderer_present_count() - opening_since > 300; }

bool hundred_modes_available(void) { return mod_hundred_offered(); }
void hundred_mode_switch(void) {  // ZL / ZR / the tap on the flow's select: SMM2's own Endless Challenge
    LOG("[mod] bridge: Challenge Modes: to SMM2's Endless Challenge\n");
    set_drv(DRV_IDLE);
    mod_remember_mode(true);
    mod_set_smm2_session(true);
    switch_press_at = 0, switch_blocked = true;  // (the press that switched is no press on SMM2's menu)
    uint32_t d = g32(MAIN_ADDR(0x2c3f618));  // (the menu's difficulty: its tab again redraws the run shown)
    pending_tab = d < 4 ? (int)d : 0;
}

// (the flow's: whether a course may start playing; this stand-in, for builds without it, says yes)
__attribute__((weak)) bool hundred_flow_ready_to_start(void) { return true; }
__attribute__((weak)) void hundred_flow_describe(char *out, size_t n) { snprintf(out, n, "no flow"); }

// The Endless menu's Disappear state (index 5 of its machine; exec main+0x1a24d30): the menu closes towards Course
// World (a course start goes through CourseIn / InFade instead).
#define MENU_DISAPPEAR_EXEC MAIN_ADDR(0x1a24d30)
// The course-end machine after SMM2's result screen (registered at main+0x1bed050). Its cPostRatingCheckCan exec
// (main+0x1bef440) acts on the result screen's choice (screen object +0x2a0, done +0x2a4): 5 Next -> cNextScene
// (0x4b, enter main+0x1bf6430), 6 / 7 the two ratings, 8 Quit -> in the Endless Challenge cEndlessMode_GetStatus
// (0x4d, enter main+0x1bf6630) and back to the menu, 9 comment, 10 tags [inf, from the code].
#define END_NEXT_SCENE_ENTER MAIN_ADDR(0x1bf6430)
#define END_ENDLESS_STATUS_ENTER MAIN_ADDR(0x1bf6630)
#define END_CHECK_CAN_EXEC MAIN_ADDR(0x1bef440)
// After the run's last clear, Next is turned into Quit (SMM2's Endless would go on to its map and another course):
// SMM2 goes back to its Endless menu underneath while the flow plays the ending, which Next starts (HUNDRED_NEXT).
// The result screen's buttons (Play_CourseClear_00): its N_Btn_00 holds L_Btn_00 (Next) and L_Btn_01 (Quit) [obs:
// the pane tree at run time]; that N_Btn_00 is screen +0xa0 -> +0x2d8 -> +0x278 -> +0x168. ui2d panes (edit.c): +0x18
// parent, +0x20 the child list (each child's link at its +0x08 {prev, next}), +0x58 flags (bit 0 visible), +0xb0 name.
#include "../../../runtime/rt.h"
extern uint64_t kernel_heap_size(void);
static bool in_heap(uint64_t a) { return a >= HEAP_BASE && a < HEAP_BASE + kernel_heap_size() - 0x300 && !(a & 7); }
static bool pane_is(uint64_t p, const char *name) {
    return in_heap(p) && !strncmp((const char *)(uintptr_t)(p + 0xb0), name, 24);
}
static uint64_t pane_child(uint64_t p, const char *name) {
    uint64_t head = p + 0x20;
    for (uint64_t link = g64(head + 8), k = 0; in_heap(link - 8) && link != head && k < 32; link = g64(link + 8), k++)
        if (pane_is(link - 8, name)) return link - 8;
    return 0;
}
static uint64_t result_quit_pane(uint64_t screen) {
    static const uint32_t path[] = {0xa0, 0x2d8, 0x278, 0x168};
    uint64_t p = screen;
    for (size_t i = 0; i < sizeof path / sizeof *path; i++) {
        p = g64(p + path[i]);
        if (!in_heap(p)) return 0;
    }
    return pane_is(p, "N_Btn_00") ? pane_child(p, "L_Btn_01") : 0;
}

// (the run is won: Next only - owner, 2026-10-30; Quit's button is hidden, and does what Next does anyway). Each frame
// of cRating (the screen waiting for a choice) and at the choice.
static void hide_quit(uint64_t screen) {
    uint64_t quit = awaiting_next && run_won && run_d >= 0 && screen ? result_quit_pane(screen) : 0;
    if (quit && (g8(quit + 0x58) & 1)) {
        s8(quit + 0x58, (uint8_t)(g8(quit + 0x58) & ~1u));
        static uint64_t said;
        if (said != screen) said = screen, LOG("[mod] bridge: the won run's result screen: Quit hidden\n");
    }
}
#define END_RATING_EXEC MAIN_ADDR(0x1bef3c0)  // the course-end machine's cRating exec (state 3): the result screen up
static void end_rating(Cpu *c) {
    uint64_t screen = g64(c->x[0] + 0x288);
    guest_call_orig(c, END_RATING_EXEC);
    hide_quit(screen);
}

static void end_check_can(Cpu *c) {
    uint64_t screen = g64(c->x[0] + 0x288);
    hide_quit(screen);
    // (Quit on that last screen does the same as Next: the run is won, there is nothing to keep - owner, 2026-10-30)
    uint32_t choice = screen ? g32(screen + 0x2a0) : 0;
    if (awaiting_next && run_won && run_d >= 0 && screen && g8(screen + 0x2a4) && (choice == 5 || choice == 8)) {
        s32(screen + 0x2a0, 8);
        awaiting_next = false, next_menu_since = 0, leaving_won = true;
        LOG("[mod] bridge: %s on the result screen (the run is won): SMM2 goes back to its menu\n",
            choice == 5 ? "Next" : "Quit (as Next)");
        result(HUNDRED_NEXT);
    }
    guest_call_orig(c, END_CHECK_CAN_EXEC);
}
static void end_next_scene(Cpu *c) {
    if (awaiting_next && run_d >= 0) {
        awaiting_next = false, next_menu_since = 0;
        LOG("[mod] bridge: Next on the result screen%s\n", run_won ? " (the run is won)" : "");
        mod_burst("next", 900);
        result(HUNDRED_NEXT);
    }
    guest_call_orig(c, END_NEXT_SCENE_ENTER);
}
static void end_endless_status(Cpu *c) {
    if (awaiting_next && run_d >= 0) {  // Quit: the run is kept; the menu's return reports HUNDRED_GIVEUP_SAVE
        awaiting_next = false, next_menu_since = 0, suspending = true;
        LOG("[mod] bridge: Quit on the result screen\n");
    }
    guest_call_orig(c, END_ENDLESS_STATUS_ENTER);
}
__attribute__((weak)) void hundred_flow_close(void) {}
static void menu_disappear(Cpu *c) {
    disappear_seen = renderer_present_count();
    // (towards Course World: the next visit opens on the mode used last)
    if (g32(c->x[0] + 0x244) == 0) {
        if (in_challenge) MLOG("bridge: Challenge Modes left for Course World\n");
        in_challenge = false;  // (Course World's requests are the service's from here, whatever the mode)
        bool hundred = mod_hundred_rules();  // (the mode left; SMM2's own Endless sets run_d too, at its New Game)
        mod_set_smm2_session(g_mod.mode_endless);
        // Nothing of a run goes on in Course World (but a corrupt course's way back in, DRV_BROKEN): a run that hadn't
        // reached its course (SMM2's menu didn't take its New Game / Continue, the player went back) is dropped here,
        // with the flow's screens, and the next visit opens the select again. (The owner's iPad, 2026-12-17: run_d
        // and the driver stayed as they were, and every later Challenge Modes opened SMM2's Endless until a restart;
        // with a controller the driver's Play presses would even have taken Course World back into the run.)
        if (drv != DRV_BROKEN) {
            bool dropped = hs_leave_drops(run_d, hundred, false);
            if (dropped) {
                LOG("[mod] bridge: the run (difficulty %d) hadn't reached its course: dropped (the server keeps it), "
                    "the select opens next time\n", run_d);
                if (!start_acked) endless_restore_run(run_d);
            }
            run_side_reset();
            suspending = suspend_posted = leaving_won = false, opening_since = 0;
            if (dropped && test_difficulty() < 0) hundred_flow_close();
        }
    }
    guest_call_orig(c, MENU_DISAPPEAR_EXEC);
}

// ---- RECOMP_MOD_FLOW_TEST=<difficulty>: an unattended run in place of the flow (evidence, regression checks). The
// flow's screens are left out (hundred_flow_open is not called); the run starts on menu entry (Continue with
// RECOMP_MOD_FLOW_TEST_CONTINUE=1), Play follows every clear, and the win plays the ending (hundred_ending_show) and
// finishes the run. RECOMP_MOD_FLOW_TEST_PAUSE=<script> pauses in the courses and answers the pause with the script's
// letters in turn (r resume, o Start Over, q Save & Quit), each 8 s into a course.
static int flow_test = -2;

static int test_difficulty(void) {
    if (flow_test == -2) flow_test = getenv("RECOMP_MOD_FLOW_TEST") ? atoi(getenv("RECOMP_MOD_FLOW_TEST")) : -1;
    return flow_test;
}

static void *test_win(void *arg) {
    (void)arg;
    struct hundred_status st;
    hundred_run_status(&st);
    hundred_ending_show(st.difficulty, st.ncredits, st.credits);
    for (int i = 0; i < 30 * 60 * 50 && !hundred_ending_done(); i++) usleep(20000);
    hundred_run_finish();
    return NULL;
}

static void test_result(int outcome) {
    static const char *const names[] = {"clear", "miss", "skip", "save & quit", "error", "next"};
    struct hundred_status st;
    hundred_run_status(&st);
    LOG("[mod] flow test: result %s, lives %d, cleared %d / %d\n", names[outcome], st.lives, st.cleared, st.total);
    if (outcome == HUNDRED_CLEAR) {
        static int quits;  // RECOMP_MOD_FLOW_TEST_QUIT_AFTER_CLEAR=<n>: Quit on the first n result screens
        const char *qa = getenv("RECOMP_MOD_FLOW_TEST_QUIT_AFTER_CLEAR");
        if (qa && quits < atoi(qa) && !(st.total && st.cleared >= st.total)) {
            quits++;
            LOG("[mod] flow test: Quit on the result screen\n");
            hundred_run_save_quit();
        }
        return;
    }
    if (outcome != HUNDRED_NEXT) return;
    if (st.total && st.cleared >= st.total) {
        LOG("[mod] flow test: 100 Mario Challenge won\n");
        pthread_t th;
        pthread_create(&th, NULL, test_win, NULL);
        pthread_detach(th);
    } else {
        hundred_play_next();
    }
}

static int test_pause_step;
static void *test_pause_answer(void *arg) {
    int what = (int)(intptr_t)arg;
    usleep(3000000);
    struct hundred_status st;
    hundred_run_status(&st);
    LOG("[mod] flow test: pause answered '%c' (lives %d, course %s)\n", what, st.lives, st.current_code);
    if (what == 'o') hundred_play_retry();
    else if (what == 'q') hundred_run_save_quit();
    else hundred_play_resume();
    return NULL;
}
static void test_pause(void) {
    const char *script = getenv("RECOMP_MOD_FLOW_TEST_PAUSE");
    int what = script && script[test_pause_step] ? script[test_pause_step++] : 'r';
    pthread_t th;
    pthread_create(&th, NULL, test_pause_answer, (void *)(intptr_t)what);
    pthread_detach(th);
}

static void *test_pauser(void *arg) {  // presses + 8 s into each course while the script has letters
    (void)arg;
    const char *script = getenv("RECOMP_MOD_FLOW_TEST_PAUSE");
    uint64_t last = 0;
    for (;;) {
        usleep(100000);
        if (!script || !script[test_pause_step]) return NULL;
        uint64_t now = renderer_present_count();
        if (drv == DRV_COURSE && course_since != last && now - course_since > 480) {
            last = course_since;
            set_drv(DRV_PAUSE_TEST);
        }
    }
}

static void tab_probe(Cpu *c) {
    uint64_t x0 = c->x[0], pc = c->pc;
    long off = -1;
    for (long o = 0; menu_page && o < 0x800; o += 8)
        if (g64(menu_page + (uint64_t)o) == x0) { off = o; break; }
    LOG("[mod] tab handler %llx: this %llx, menu page %llx, found at page+%#lx\n", (unsigned long long)pc,
        (unsigned long long)x0, (unsigned long long)menu_page, off);
    guest_call_orig(c, pc);
}

void bridge_register(void) {
    extern void audio_guard_register(void);  // (audio_guard.c)
    audio_guard_register();
    hle_override(MENU_DISP_EXEC, menu_disp, "mod: Endless menu Disp (bridge)");
    hle_override(SEQ_ACTIVATE_EXEC, seq_activate, "mod: Course World's Endless Activate (bridge)");
    hle_override(FADE_OUT_ENTER, fade_out, "mod: scene fade Out (bridge)");
    hle_override(FADE_BLACK_ENTER, fade_black, "mod: scene fade black (bridge)");
    hle_override(PAUSE_EXEC, pause_exec, "mod: Endless pause (bridge)");
    coop_register();
    hle_override(RESTART_EXEC, restart_exec, "mod: Endless play cRestartEndlessMode (bridge: co-op takes every player down)");
    hle_override(PLAY_EXEC, play_exec, "mod: Endless play state (bridge)");
    hle_override(PRECHECK_EXEC, precheck_exec, "mod: Endless play cPreCheck (bridge)");
    hle_override(EXPLAIN_ENTER, explain_enter, "mod: Endless play cExplainSlidePass enter (bridge)");
    hle_override(EXPLAIN_EXEC, explain_exec, "mod: Endless play cExplainSlidePass (bridge)");
    hle_override(MENU_DISAPPEAR_EXEC, menu_disappear, "mod: Endless menu Disappear (bridge)");
    hle_override(END_NEXT_SCENE_ENTER, end_next_scene, "mod: course end cNextScene (bridge)");
    hle_override(END_ENDLESS_STATUS_ENTER, end_endless_status, "mod: course end cEndlessMode_GetStatus (bridge)");
    hle_override(END_CHECK_CAN_EXEC, end_check_can, "mod: course end cPostRatingCheckCan (bridge)");
    hle_override(END_RATING_EXEC, end_rating, "mod: course end cRating (bridge: the won run's Quit hidden)");
    hle_override(MENU_COURSEIN_EXEC, menu_course_in, "mod: Endless menu CourseIn (bridge)");
    hle_override(PLAY_LIST_DOWNLOAD_ENTER, play_list_download, "mod: Endless play cCourseListDownLoad (bridge)");
    hle_override(PLAY_DATA_DOWNLOAD_ENTER, play_data_download, "mod: Endless play cCourseDataDownLoad (bridge)");
    if (getenv("RECOMP_MOD_TABPROBE")) {
        hle_override(MENU_TAB0, tab_probe, "probe");
        hle_override(MENU_TAB0 + 0xc0, tab_probe, "probe");
    }
    if (test_difficulty() >= 0 && getenv("RECOMP_MOD_FLOW_TEST_PAUSE")) {
        pthread_t th;
        pthread_create(&th, NULL, test_pauser, NULL);
        pthread_detach(th);
    }
}
