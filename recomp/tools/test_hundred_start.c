// Unit tests for the run side's New Game / Continue on SMM2's hidden Endless menu (games/smm2/mods/hundred_start.h),
// against a model of that menu: after a touch it shows no focus and takes no A until a direction brings the focus
// back (the owner's iPad, 2026-12-17: Continue never taken, SMM2's Endless menu showed instead, and every later
// Challenge Modes opened SMM2's Endless until the app was restarted). Checks that each try is taken whether the menu
// is in touch mode or not, with or without the tab moved, that a menu that takes nothing gets HS_TRIES tries and then
// the give-up, and that after a give-up or leaving Challenge Modes the next Challenge Modes opens the 100 Mario flow.
// usage: make test-hundred-start
#include <stdio.h>
#include <string.h>

#include "../games/smm2/mods/hundred_start.h"

static int failures;
#define CHECK(cond)                                                                                                   \
    do { if (!(cond)) { printf("FAIL: %s (line %d)\n", #cond, __LINE__); failures++; } } while (0)

// ---- the menu, as observed: buttons New Game and Continue (when a run is saved) side by side, Continue on the right,
// Back below-left of New Game; the tab bar above. The confirm window over a saved run opens on No, Yes right of it.
enum { F_HIDDEN, F_TABS, F_NEW, F_CONT, F_BACK, F_NO, F_YES };
enum { R_NONE, R_CONTINUE, R_NEW_GAME, R_LEFT_MENU };
typedef struct {
    bool has_cont;  // the menu shows Continue
    int focus, touch_default;
    bool deaf;      // takes nothing (a stand-in for whatever else keeps it from answering)
    int swallow;    // presses lost while the page redraws after a tab change (the first Down after L / R [obs])
    int result;
    uint64_t prev;
} Menu;

static Menu menu(bool has_cont, bool touched, bool tab_moved) {
    Menu m = {has_cont, has_cont ? F_CONT : F_NEW, has_cont ? F_CONT : F_NEW, false, 0, R_NONE, 0};
    if (tab_moved) m.focus = F_TABS, m.swallow = 1;  // (L / R: the focus on the tab bar, button mode)
    else if (touched) m.focus = F_HIDDEN;  // (the player's tap on Course World: touch mode)
    return m;
}

static void press(Menu *m, uint64_t b) {
    uint64_t down = b & ~m->prev;
    m->prev = b;
    if (!down || m->deaf || m->result != R_NONE) return;
    if (m->swallow > 0) { m->swallow--; return; }
    if (m->focus == F_HIDDEN) {  // touch mode: a direction brings the focus back where it was; A does nothing
        if (down & (HS_BTN_LEFT | HS_BTN_RIGHT | HS_BTN_DOWN)) m->focus = m->touch_default;
        return;
    }
    switch (m->focus) {
    case F_TABS: if (down & HS_BTN_DOWN) m->focus = m->has_cont ? F_CONT : F_NEW; break;
    case F_NEW:
        if (down & HS_BTN_RIGHT && m->has_cont) m->focus = F_CONT;
        else if (down & HS_BTN_DOWN) m->focus = F_BACK;
        else if (down & HS_BTN_A) {
            if (m->has_cont) m->focus = F_NO;  // (the confirm window)
            else m->result = R_NEW_GAME;
        }
        break;
    case F_CONT:
        if (down & HS_BTN_LEFT) m->focus = F_NEW;
        else if (down & HS_BTN_DOWN) m->focus = F_BACK;
        else if (down & HS_BTN_A) m->result = R_CONTINUE;
        break;
    case F_BACK: if (down & HS_BTN_A) m->result = R_LEFT_MENU; break;
    case F_NO:
        if (down & HS_BTN_RIGHT) m->focus = F_YES;
        else if (down & HS_BTN_A) m->focus = F_NEW;  // (No: the window closes)
        break;
    case F_YES: if (down & HS_BTN_A) m->result = R_NEW_GAME; break;
    }
}

// a start as the driver runs it, frame by frame: the tries' presses, the verdicts. Returns the last verdict; *tries the
// tries given up on, *frames how long it took
static int drive(Menu *m, int kind, bool tab_moved, bool over_save, int *tries, uint64_t *frames) {
    uint64_t t = 0, all = 0;
    *tries = 0;
    for (; all < 20000; all++, t++) {
        uint64_t b = hs_start_buttons(kind, tab_moved, over_save, t);
        press(m, b);
        bool acked = m->result == (kind == HS_CONTINUE ? R_CONTINUE : R_NEW_GAME);
        int v = b ? HS_GO_ON : hs_start_verdict(kind, over_save, t, acked, *tries, m->result == R_NONE);
        if (v == HS_PLAY || v == HS_GIVE_UP) { *frames = all; return v; }
        if (v == HS_AGAIN) (*tries)++, t = 0, tab_moved = false;
    }
    *frames = all;
    return -1;
}

int main(void) {
    int tries;
    uint64_t frames;
    // Continue: taken in touch mode (the iPad's case), in button mode, after L / R
    for (int touched = 0; touched < 2; touched++)
        for (int tab = 0; tab < 2; tab++) {
            Menu m = menu(true, touched, tab);
            CHECK(drive(&m, HS_CONTINUE, tab, false, &tries, &frames) == HS_PLAY);
            CHECK(m.result == R_CONTINUE);
            CHECK(tries == 0);
        }
    // New Game over a saved run: New Game (not Continue), through the confirm window's Yes
    for (int touched = 0; touched < 2; touched++)
        for (int tab = 0; tab < 2; tab++) {
            Menu m = menu(true, touched, tab);
            CHECK(drive(&m, HS_NEW_GAME, tab, true, &tries, &frames) == HS_PLAY);
            CHECK(m.result == R_NEW_GAME);
            CHECK(tries == 0);
        }
    // New Game with nothing saved (the button alone)
    for (int touched = 0; touched < 2; touched++)
        for (int tab = 0; tab < 2; tab++) {
            Menu m = menu(false, touched, tab);
            CHECK(drive(&m, HS_NEW_GAME, tab, false, &tries, &frames) == HS_PLAY);
            CHECK(m.result == R_NEW_GAME);
        }
    // the presses that took nothing before: A alone, in touch mode (what the driver did until 2026-12-17)
    {
        Menu m = menu(true, true, false);
        for (uint64_t t = 0; t < 2000; t++) press(&m, t % 60 < 8 ? HS_BTN_A : 0);
        CHECK(m.result == R_NONE);
    }
    // a menu that takes nothing: HS_TRIES tries, then the give-up, in bounded time (under 30 s at 60 fps)
    {
        Menu m = menu(true, true, false);
        m.deaf = true;
        CHECK(drive(&m, HS_CONTINUE, false, false, &tries, &frames) == HS_GIVE_UP);
        CHECK(tries == HS_TRIES - 1);
        CHECK(frames < 30 * 60);
        m = menu(true, false, true), m.deaf = true;
        CHECK(drive(&m, HS_NEW_GAME, true, true, &tries, &frames) == HS_GIVE_UP);
        CHECK(frames < 60 * 60);
    }
    // the menu gone meanwhile (not on it any more): no more tries
    CHECK(hs_start_verdict(HS_CONTINUE, false, HS_CONTINUE_WAIT + 1, false, 0, false) == HS_GIVE_UP);
    CHECK(hs_start_verdict(HS_CONTINUE, false, HS_CONTINUE_WAIT + 1, false, 0, true) == HS_AGAIN);
    CHECK(hs_start_verdict(HS_CONTINUE, false, HS_CONTINUE_WAIT + 1, false, HS_TRIES - 1, true) == HS_GIVE_UP);
    CHECK(hs_start_verdict(HS_CONTINUE, false, 100, false, 0, true) == HS_GO_ON);
    CHECK(hs_start_verdict(HS_CONTINUE, false, 200, true, 0, true) == HS_PLAY);
    // the flow opens with no run going; not with one (the owner's case: the run side kept its run after leaving)
    CHECK(hs_flow_opens(true, false, false, -1, false, false, false));
    CHECK(!hs_flow_opens(true, false, false, 0, false, false, false));
    CHECK(!hs_flow_opens(true, true, false, -1, false, false, false));   // (SMM2's Endless is the mode)
    CHECK(!hs_flow_opens(true, false, true, -1, false, false, false));
    CHECK(!hs_flow_opens(false, false, false, -1, false, false, false));  // (100 Mario not offered)
    CHECK(!hs_flow_opens(true, false, false, -1, false, false, true));    // (a Save & Quit on its way back)
    // leaving Challenge Modes drops a 100 Mario run that hadn't reached its course (so run_d is -1 next time and the
    // flow opens), but not on a corrupt course's way back in, and not SMM2's own Endless run
    CHECK(hs_leave_drops(0, true, false));
    CHECK(!hs_leave_drops(0, true, true));
    CHECK(!hs_leave_drops(-1, true, false));
    CHECK(!hs_leave_drops(2, false, false));
    // #145: Start right as a course begins under SMM1's card. The Endless play state as the game has it [obs
    // 0x7101bb9460]: the machine counts the state's frames (+0x244) after each exec call; the exec resets its step
    // (+0x280) on the frame count 0; step 0 goes to 2 in the same call, step 2 to 3 the next frame and on into step
    // 3, which takes Start (the pause: the world stop, then the pause state); steps above 3 do nothing. The previous
    // state leaves step 4. Start comes from frame 1 of the play on (on frame 0 the game itself has no step 3 yet).
    for (int held = 0; held < 300; held += 37)
        for (int start_at = 1; start_at < 120; start_at += 7)
            for (int fixed = 0; fixed < 2; fixed++) {
                uint32_t frames = 0, step = 4;
                bool world_stop = false, paused = false;
                for (int f = 0; f < held + 200 && !paused; f++) {
                    bool exec = f >= held;  // (held frames: the bridge doesn't call the exec)
                    if (exec && f == held && fixed) frames = hs_play_frames_on_release(held > 0, frames);
                    if (exec) {
                        if (frames == 0) step = 0;
                        if (step == 0 || step == 1) step = 2;
                        else if (step == 2) step = 3;
                        if (step == 3 && f - held == start_at) world_stop = true, paused = true;
                        else if (step > 3 && f - held == start_at) world_stop = true;  // (the press's own part)
                    }
                    frames++;
                }
                if (fixed || held == 0) CHECK(paused);   // the pause opens however long the course was held
                else CHECK(!paused && world_stop);      // (the bug, as the model has it: stopped, never paused)
            }
    CHECK(hs_play_frames_on_release(true, 331) == 0);
    CHECK(hs_play_frames_on_release(false, 5) == 5);
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("hundred start: all passed\n");
    return 0;
}
