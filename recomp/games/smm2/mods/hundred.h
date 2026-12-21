// The 100 Mario Challenge as in SMM1: the bridge between the host-drawn SMM1 screens ("the flow",
// games/smm2/mods/smm1/flow.c) and the 100 Mario mod (games/smm2/mods/*.c: our server, the run's rules, SMM2's
// course play).
//
// The flow shows SMM1's screens (difficulty select, world map, start card, pause, clear, game over, ending) over or
// instead of the game's frame and sends the player's choices; the mod owns the run (lives, the course list, saving)
// and plays each course in SMM2's own play scene. Each side defines its functions strongly and has weak stubs of
// the other's, so either builds alone. Everything is called on the game's threads except where noted; the flow
// queues what it is told and acts on it at its next tick (60 Hz, the presented frames).
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct hundred_credit {
    char name[66];   // course name, UTF-8
    char maker[22];  // maker name, UTF-8
    char code[20];   // course ID, XXX-XXX-XXX, or an SMM1 archive course's XXXX-XXXX-XXXX-XXXX ("" if unknown)
};

// The players at the last goal, for the ending's rescue scene (endless.c reads them when the clear is posted)
struct hundred_look {
    int players;  // 1, or in co-op the players in the course (slot order: Mario, Luigi, Toad, Toadette)
    int form[4];  // SMM2's power-up form: 0 small, 1 Super, 2 Fire, 3 Propeller, 4 Cape, 5 Raccoon, 6 Big (Mega),
                  // 7 Cat, 8 Builder, 9 Superball, 10 Link, 11 Frog, 12 Power Balloon, 13 Super Acorn, 14 Boomerang,
                  // 15 SMB2 Mushroom
    int mount[4];  // 0 none, 1 Goomba's Shoe / Yoshi, 2 the other one (Stiletto / Red Yoshi)
    int theme;     // the course's (main area's) theme: 0 ground .. 9 forest (the course format's), -1 unknown
};

struct hundred_status {
    int difficulty;  // 0..3 Easy, Normal, Expert, Super Expert; -1 no run
    int lives, cleared, total;  // total: 8, 16, 16, 6 (SMM1's run lengths)
    bool unlocked[4], can_continue[4];
    int continue_lives[4], continue_cleared[4];
    struct hundred_credit current;  // the course about to be / being played
    char current_code[20];          // its course code, as the player is shown it ("" none)
    int style;                      // the current (or last) course's game style: 0 SMB1, 1 SMB3, 2 SMW, 3 NSMBU, 4 SM3DW
    int ncredits;                   // the courses cleared so far in this run, in order
    struct hundred_credit credits[16];
    struct hundred_look look;  // the players at the last goal (the ending's rescue scene)
    bool loading;  // the server is still gathering this difficulty's courses (TGRCode: up to a minute): show it
};

enum {
    HUNDRED_CLEAR,        // reached the goal
    HUNDRED_MISS,         // lost a life (the mod has taken it off; status.lives says what is left)
    HUNDRED_SKIP,         // the skip finished (SMM1: free, the next course)
    HUNDRED_GIVEUP_SAVE,  // Save & Quit done
    HUNDRED_ERROR,        // the course could not be fetched or loaded
    HUNDRED_NEXT,         // after a clear: the player left SMM2's result screen with Next (the run goes on, or is won)
};

// ---- the flow's (mods/smm1/flow.c), called by the mod
void hundred_flow_open(void);            // the player chose 100 Mario (Course World's Endless Challenge, ruleset hundred)
bool hundred_flow_active(void);          // an SMM1 full screen is up: the game's frame is hidden, input goes to the flow
bool hundred_flow_covering(void);        // ... and has faded in all the way: nothing of the game's frame shows
bool hundred_flow_overlay(void);         // an SMM1 overlay is up over the course (pause, skip, clear, card): input to it
void hundred_flow_pause(void);           // the player paused during a run (the mod keeps SMM2's own pause from opening)
void hundred_flow_course_started(void);  // the course is on screen and playing (the start card may go)
void hundred_flow_describe(char *out, size_t n);  // the flow's state in a line (logs)
void hundred_flow_course_in(void);       // SMM2 has left its map for the course scene (SMM2's course-in card comes)
void hundred_flow_cover(void);           // SMM2's screen is black on its way back to its Endless menu after a Save &
                                         // Quit: keep it black until the select comes out of it
void hundred_course_result(int outcome);
void hundred_flow_close(void);           // Challenge Modes left for Course World with a run that never reached its
                                         // course (SMM2's menu didn't take its New Game / Continue): the flow's
                                         // screens close, so the next visit opens the select again
bool hundred_flow_ready_to_start(void);  // the course may start playing (SMM1's card has gone, or no SMM1 screen is
                                         // up): SMM2 loads underneath the map and card and holds the course's first
                                         // play frame until this is true (asked every frame; the mod's stand-in says
                                         // yes). With SMM2's card SMM2 waits on its map instead (its Endless menu's
                                         // CourseIn) until the flow's iris has closed
void hundred_flow_course_ready(void);    // (SMM1's card) the course has loaded and waits at its first play frame: the
                                         // card may play its Out; the course plays once it has gone
bool hundred_flow_card_shown(void);      // the flow's start card is up (or leaving)
bool hundred_smm1_card(void);  // the "SMM1 course card" setting (mods/smm1_extras.c): SMM1's start card at a course's
                               // start; off: SMM2's own course-in card (lives, loading), as after a miss

// ---- the mod's, called by the flow
bool hundred_run_status(struct hundred_status *out);        // any time (unlocks / continue data with no run)
bool hundred_run_start(int difficulty, bool resume_saved);  // false: not enough courses or a server error
bool hundred_play_next(void);  // starts fetching the next course and loading it into SMM2's play (asynchronous: an
                               // error comes back as hundred_course_result(HUNDRED_ERROR))
void hundred_play_resume(void);    // close the pause: back to the course
void hundred_play_retry(void);     // the same course again (after a miss with lives left, or Start Over)
void hundred_play_skip(void);      // SMM1's skip (held button): end this course, the next one comes
void hundred_run_save_quit(void);  // Save & Quit: keep the continue data, leave the course
void hundred_run_finish(void);     // the run is over (won, or game over): clear its continue data
void hundred_flow_exit(void);      // B on the difficulty select: back to SMM2's Course World (the flow closes)
bool hundred_menu_in(void);        // SMM2's Endless menu is up under the select, so B can take it back (false for a
                                   // moment after Challenge Modes: the select opens while that menu is still coming)
bool hundred_menu_left(void);      // after hundred_flow_exit: that menu has finished leaving for Course World (the
                                   // select stays up until then, so the menu isn't seen sliding away)

// Challenge Modes (owner, 2026-10-19): Course World's "Challenge Modes" button opens the mode used last; ZL / ZR (or a
// tap on the header) switch between the 100 Mario Challenge and SMM2's own Endless Challenge; L / R stay the
// difficulty, B stays back. The flow draws "ZL ◀ 100 Mario Challenge ▶ ZR" on its select; the mod does SMM2's side.
bool hundred_modes_available(void);  // true: show the header and take ZL / ZR / the tap on the select
void hundred_mode_switch(void);      // ZL / ZR / the tap on the select: to SMM2's Endless Challenge (remembered); the
                                     // flow closes its screens after calling it (SMM2's Endless menu is underneath)

// ---- the earlier ending-only interface (kept for the mod's first calls): the ending alone, with these credits
void hundred_ending_show(int difficulty, int n, const struct hundred_credit *credits);
bool hundred_ending_done(void);
