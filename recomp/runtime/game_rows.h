// A game's mod settings that are not switches, in the overlay menu's Mods tab after the switches
// (runtime/game_hooks.c for the neutral defaults, runtime/ui/menu.mm for the drawing, a game's own code to fill
// them in - games/smm2/mods/ocw.c).
//
// One row is a section title (value and text both NULL), a switch (value), or a text field (text; A or a click
// turns it into a field, with the on-screen keyboard for a controller).
//
// A field marked `secret` is not shown: the row says "set" or "not set", and activating it once shows the field so a
// new value can be typed. It is hidden again when the menu closes, so a token is not sitting on screen whenever the
// tab is opened (it never reaches a log either: runtime/net/netcfg.h net_log_secret). Revealing on demand rather
// than masking in place is deliberate - a mask would mean swapping the buffer under a live text field.
//
// The rows are shown whether or not any mod is on, so a setting that has to be entered *before* its mod can work is
// reachable (GameModToggle's rows are hidden when nothing is on).
//
// This struct is shared rather than repeated per file: GameModToggle is copied into each of its users, which is
// survivable for four fields and not for these nine.
#pragma once
#include <stdbool.h>

typedef struct {
    const char *label, *desc;
    bool *value;        // a switch (text NULL)
    bool def;           // its default
    char *text;         // a text field, the game's own buffer (value NULL)
    unsigned long cap;  // its size
    const char *hint;   // shown when the field is empty ("not set")
    bool secret;        // not shown until the row is activated (and hidden again when the menu closes)
    int max_len;        // longest value accepted (0: the buffer's size decides)
} GameModRow;

#ifdef __cplusplus
extern "C" {
#endif
int game_mod_rows(const GameModRow **out);  // how many, and where (runtime/game_hooks.c: none)
void game_mod_rows_changed(void);           // one of them was changed in the menu
// The secret rows go back to "set" / "not set" (runtime/ui/menu.mm calls this when the menu closes; drawn and
// defined by runtime/ui/mods_page.mm, the Mods tab's Online page)
void game_mod_rows_hide(void);

// ---- The first-start "Online service" page (runtime/ui/online_setup.mm draws it in the overlay menu; a game's own
// code fills it in: games/smm2/mods/online_setup.c; runtime/game_hooks.c: none, no page). Shown once at a start
// while the game says it is due; the Online tab opens it again.
typedef struct {
    const char *label;   // "Nextendo Network (recommended)"
    const char *line;    // one short plain sentence, shown under it
    const char *desc;    // more, in the description pane: what it needs, what choosing it changes
    const char *status;  // a live state, shown under the line ("" none): "Not responding right now."
    bool warn;           // ... and it is bad news (drawn as a warning)
    bool account;        // the Nextendo Network account's sign-in goes under it while it is picked
} GameOnlineChoice;
typedef struct {
    int n;                      // the choices
    const GameOnlineChoice *c;
    int current;                // the one the settings amount to now (-1: none)
    const char *now;            // ... when that is none of the choices, its name (NULL: nothing chosen); the Online
                                // tab shows it (SMM2: "TGRCode's archive", which the page no longer offers)
    bool keep;                  // "Keep what I have" is offered (choice -1): a player from before the page, or one
                                // whose setup is none of the choices
    const char *kept;           // ... what that keeps, in a sentence
    bool answered;              // a choice is made already (the page opened again from the Online tab)
} GameOnlineSetup;
bool game_online_setup_due(void);              // show the page at this start
bool game_online_setup(GameOnlineSetup *out);  // the page's contents now (false: the game has none)
// Choose (0..n-1, or -1 "Keep what I have"): saved at once; note gets what happens next, for the page to show
void game_online_setup_choose(int choice, char *note, unsigned long cap);
void game_online_setup_later(bool never);      // closed without a choice ("Later"; never: "Don't ask again")
int game_online_setup_rows(int choice, const GameModRow **out);  // a choice's own fields while it is picked
void game_online_setup_rows_changed(int choice);
#ifdef __cplusplus
}
#endif
