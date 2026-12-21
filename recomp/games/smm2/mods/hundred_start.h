// The run side's New Game / Continue on SMM2's hidden Endless menu (bridge.c), as plain rules with no game state, so
// tools/test_hundred_start.c can check them: which buttons a try presses when, when a try is over (taken, again, or
// given up), whether Challenge Modes opens the 100 Mario flow, and what leaving Challenge Modes drops.
//
// SMM2's menus after a touch (Challenge Modes tapped on Course World, as on an iPad) show no focus, and A does nothing
// there until a direction brings the focus back [obs, the owner's iPad 2026-12-17 and the Mac with a tap]. So each try
// presses Right before A: it brings the focus back, or keeps it, on the rightmost of the buttons (Continue when the
// menu shows it, else New Game) [obs]; New Game over a saved run then goes Left onto New Game.
#ifndef HUNDRED_START_H
#define HUNDRED_START_H

#include <stdbool.h>
#include <stdint.h>

enum { HS_BTN_A = 1 << 0, HS_BTN_B = 1 << 1, HS_BTN_LEFT = 1 << 12, HS_BTN_RIGHT = 1 << 14, HS_BTN_DOWN = 1 << 15 };
enum { HS_CONTINUE, HS_NEW_GAME };
enum { HS_GO_ON, HS_PLAY, HS_AGAIN, HS_GIVE_UP };
#define HS_TRIES 3          // tries in all before the run side gives up
#define HS_CONTINUE_WAIT 460  // (frames into a Continue try) no course search by then: not taken [it comes within
                              // a few frames of A, obs]

// The buttons of a try, t presented frames after it began (the difficulty already on the menu). tab_moved: L / R were
// pressed, the focus is on the tab bar (Down brings it to the buttons). over_save: New Game over a saved run (the
// menu shows Continue too, and the confirm window "Previous save data will be overwritten" opens on No, Yes right of
// it [obs]).
static inline uint64_t hs_start_buttons(int kind, bool tab_moved, bool over_save, uint64_t t) {
    if (tab_moved && ((t >= 40 && t < 48) || (t >= 70 && t < 78))) return HS_BTN_DOWN;
    if (kind == HS_CONTINUE) {
        if (t >= 100 && t < 108) return HS_BTN_RIGHT;  // (the focus back on Continue)
        if (t >= 130 && t < 138) return HS_BTN_A;
        return 0;
    }
    if (t >= 90 && t < 98) return HS_BTN_RIGHT;  // (the focus back: on Continue, or on New Game when it's alone)
    if (over_save && t >= 110 && t < 118) return HS_BTN_LEFT;
    if (t >= 130 && t < 138) return HS_BTN_A;
    if (over_save && t >= 300 && t < 780) {  // the confirm window: Right then A, again in case it came late (on the
                                             // map Right does nothing and A is Play)
        if ((t - 300) % 120 < 8) return HS_BTN_RIGHT;
        if ((t - 300) % 120 >= 40 && (t - 300) % 120 < 48) return HS_BTN_A;
        return 0;
    }
    if (!over_save && t >= 420 && t < 428) return HS_BTN_A;
    return 0;
}

// Whether the try is over at t: SMM2 took it (acked: its New Game, or the run's course search, came) and the map's
// Play comes next; or not taken: again while the menu is still up (on_menu) and tries are left (tries: the ones
// already given up on), else give up (the run stays as it was, the flow goes back to its select).
static inline int hs_start_verdict(int kind, bool over_save, uint64_t t, bool acked, int tries, bool on_menu) {
    uint64_t end = kind == HS_CONTINUE ? HS_CONTINUE_WAIT : over_save ? 780 : 440;
    if (kind == HS_CONTINUE && acked && t > 160) return HS_PLAY;
    if (t <= end) return HS_GO_ON;
    if (acked) return HS_PLAY;
    return tries + 1 < HS_TRIES && on_menu ? HS_AGAIN : HS_GIVE_UP;
}

// Challenge Modes chosen on Course World (its Endless Activate): the 100 Mario flow opens, rather than SMM2's own
// Endless menu, when 100 Mario is offered and is the mode, and nothing of a run is under way (run_d: the run side's
// run, -1 none; flow_up: one of the flow's full screens is up; won: a won run's way back; suspending: a Save & Quit's)
static inline bool hs_flow_opens(bool offered, bool mode_endless, bool smm2_session, int run_d, bool flow_up,
                                 bool won, bool suspending) {
    return offered && !mode_endless && !smm2_session && run_d < 0 && !flow_up && !won && !suspending;
}

// Challenge Modes left for Course World (SMM2's Endless menu's Disappear): the run side starts over with no run - but on
// a corrupt course's way back in (broken), which goes through Course World on purpose. True: a 100 Mario run that
// hadn't reached its course is dropped (the server keeps it; the flow's screens close).
static inline bool hs_leave_drops(int run_d, bool hundred_rules, bool broken) {
    return !broken && run_d >= 0 && hundred_rules;
}

// A course held at its first play frame (bridge.c course_held: under SMM1's card the Endless play state's exec isn't
// called until the card has gone) is let go: the frame count the exec is called with on that frame. The game counts
// the state's frames (+0x244) whatever the exec does, and the exec does its entry (its step +0x280 back to 0, steps
// 0-2: the play's start) only when that count is 0 [obs 0x7101bb9460]; it is the course's first play frame, so 0.
// Not held: as the game has it. (#145: the count kept, the exec never left the step the previous state had left, 4,
// which does nothing: Start set the pause's world stop and the play never opened the pause, a frozen course.)
static inline uint32_t hs_play_frames_on_release(bool held, uint32_t frames) { return held ? 0 : frames; }

#endif
