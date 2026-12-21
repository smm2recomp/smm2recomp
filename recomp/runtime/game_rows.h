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
    const char *line;   // a one-line hint under the row (NULL: the description's first sentence, when short)
} GameModRow;

// ---- The built-in mods as the menu lays them out (runtime/ui/mods_page.mm; a game's own code fills it in:
// games/smm2/mods/settings.c; runtime/game_hooks.c: none, and the Mods tab lists game_mod_toggles as they come). The
// same switches as game_mod_toggles (the same bools; game_mod_toggles_changed applies a change), with plain names, a
// one-line hint, a tag for what the change needs, grouped, and each on the tab it belongs on.
enum { GMI_MODS = 0, GMI_ADVANCED = 1 };
typedef struct {
    const char *group;  // the section it is under (rows of a group are consecutive)
    const char *label;  // its plain name
    const char *hint;   // one line under it
    const char *desc;   // the full description
    bool *value;
    bool def;
    const char *tag;    // "Restart", "Next course" (NULL: at once)
    int place;          // GMI_*
} GameModItem;

#ifdef __cplusplus
extern "C" {
#endif
int game_mod_rows(const GameModRow **out);  // how many, and where (runtime/game_hooks.c: none)
int game_mod_items(const GameModItem **out); // the built-in mods' switches, laid out (runtime/game_hooks.c: none)
void game_mod_rows_changed(void);           // one of them was changed in the menu
// The secret rows go back to "set" / "not set" (runtime/ui/menu.mm calls this when the menu closes; drawn and
// defined by runtime/ui/mods_page.mm, the Mods tab's Online page)
void game_mod_rows_hide(void);

// ---- The first-start "Online service" page (runtime/ui/online_setup.mm draws it in the overlay menu; a game's own
// code fills it in: games/smm2/mods/online_setup.c; runtime/game_hooks.c: none, no page). Shown once at a start
// while the game says it is due; the Online tab opens it again.
typedef struct {
    const char *label;   // "OpenCourse World (recommended)"
    const char *line;    // one short plain sentence, shown under it
    const char *desc;    // more, in the description pane: what it needs, what choosing it changes
    const char *status;  // a live state, shown under the line ("" none): "Not responding right now."
    bool warn;           // ... and it is bad news (drawn as a warning)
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
    int pick;                   // the choice picked as the page opens: -1 "Keep what I have" when offered, else the
                                // one in use, else the recommended one (SMM2: OpenCourse World, 0.7.20)
    const char *notice;         // a sentence at the top of the page, drawn as a warning (NULL: none). SMM2: the
                                // service the settings named is gone (Nextendo Network, #152)
    // The Online tab's one "Online service" row (games/smm2/mods/online_rules.h OsService: the page's choices and the
    // old "Online backend" row in one): its values' names, how many, and the one in use (-1: none chosen yet)
    const char *const *services;
    int nservices, service;
} GameOnlineSetup;
bool game_online_setup_due(void);              // show the page at this start
bool game_online_setup(GameOnlineSetup *out);  // the page's contents now (false: the game has none)
// Choose (0..n-1, or -1 "Keep what I have"): saved at once; note gets what happens next, for the page to show
void game_online_setup_choose(int choice, char *note, unsigned long cap);
void game_online_setup_later(bool never);      // closed without a choice ("Later"; never: "Don't ask again")
int game_online_setup_rows(int choice, const GameModRow **out);  // a choice's own fields while it is picked
void game_online_setup_rows_changed(int choice);
// The Online tab's service row: pick one (0..nservices-1; saved at once, note gets what happens next), and its own
// fields while it is the one in use (OpenCourse World's domain and token, a server's address and token)
void game_online_service_choose(int service, char *note, unsigned long cap);
int game_online_service_rows(int service, const GameModRow **out);
void game_online_service_rows_changed(int service);

// ---- The optional offline course pack (0.7.20; recomp/docs/course-supply.md "I4"): its rows on the first-start page
// (runtime/ui/online_setup.mm, section "OFFLINE COURSES (OPTIONAL)") and on the Online tab (runtime/ui/mods_page.mm,
// "OFFLINE COURSES"). A game's own code fills it in (games/smm2/mods/course_pack.c); runtime/game_hooks.c: none, and
// the rows are not drawn. Called on the UI thread: answers from state the game keeps, never a network wait.
typedef enum {
    GCP_NONE,         // no pack chosen
    GCP_PLANNED,      // chosen, the download not started yet
    GCP_DOWNLOADING,  // percent says how far
    GCP_PAUSED,       // cancelled, the app was in the background, or no connection: goes on from where it was
    GCP_READY,
    GCP_ERROR,        // status says why
    GCP_MISSING,      // deleted outside the game (the Files app): "Not there any more"
} GameCoursePackState;
typedef struct {
    int state;                    // GameCoursePackState
    unsigned have, want, played;  // courses held, chosen, dealt so far
    unsigned long long bytes, total;  // on disk now; estimated on disk at want
    int percent;                  // of the download (0-100)
    const char *const *sizes;     // the SIZE ring's names: "None", "10,000 courses (about 51 MB)", ...
    int nsizes, size;             // ... how many, and the one chosen (0: None)
    int suggested;                // ... the one to pre-select when the player picks one (10,000)
    int use;                      // USE IT: 0 "When needed", 1 "Never"
    const char *status;           // COURSE PACK's value: "None", "Downloading 42%", "Ready, 10,000 courses, 51 MB"...
    const char *desc;             // ... its description ("... N played so far.")
    const char *supply;           // CHALLENGE COURSES' value: "OpenCourse World: 37 ready", "Not answering: course pack"
    const char *supply_desc;      // ... its description (the courses ready per difficulty, from where)
    const char *note;             // what the last action did ("Deleted: 9,800 courses removed from this device."; "")
    const char *credit;           // ABOUT THESE COURSES: the attribution (CC BY-NC-SA 4.0, TheGreatRambler)
    unsigned long long free_bytes;  // free on this device where the pack goes (0: not known)
    bool delete_armed;            // DELETE was pressed once: the next press deletes
} GameCoursePack;
bool game_course_pack(GameCoursePack *out);     // its state now (false: no pack in this game or build: no rows)
void game_course_pack_set(int size, int use);   // SIZE / USE IT changed (saved at once: course_pack=, course_pack_use=)
void game_course_pack_download(bool start);     // DOWNLOAD (true) / CANCEL DOWNLOAD (false)
void game_course_pack_delete(void);             // DELETE: the first press arms, the second deletes

// ---- 100 Mario's course source (the Online tab's "100 MARIO COURSES", runtime/ui/mods_page.mm): SMM2 courses (the
// default), the SMM1 archive, or a mix of both (SMM2: smm1_courses= in smm2mods.ini, games/smm2/mods/course_pack.c).
// runtime/game_hooks.c: none, no row. UI thread; answers from state the game keeps.
typedef struct {
    const char *const *choices;  // the ring's names
    int nchoices, use;           // ... how many, and the one chosen
    const char *hint, *desc;     // the line under the row, and its description
    const char *status;          // what it does now ("SMM1 archive: 37 ready", "From the next start", ""), and why
    const char *status_desc;
} GameCourseSource;
bool game_course_source(GameCourseSource *out);  // false: the game has no such choice (no row)
void game_course_source_set(int use);            // chosen (saved at once; takes effect when the game starts again)

// ---- The setup screen's "Online and settings" card (owner, 2026-12-08: the online service and the main settings
// chosen before the first start; runtime/ui/launcher.mm draws it). A game's own code fills it in
// (games/smm2/mods/setup_card.c); runtime/game_hooks.c: none, no card. Its state is the game's: the launcher changes
// pick, the switches' values, size and the rows' text in place, and nothing is written until game_setup_card_save
// (Set up and play / Play), which writes only what was changed - a returning player's Play changes nothing. The
// game may not have started yet: the game reads its settings from its files, never from the running game.
typedef struct {
    int n;                        // the online service's choices: the first-start page's (GameOnlineSetup), in order
    const char *const *label;     // ... their names ("OpenCourse World (recommended)")
    const char *const *line;      // ... the page's sentence under each
    const char *const *more;      // ... what the card adds under it ("" nothing)
    bool keep;                    // "Keep what I have" (-2) offered: what the player has is none of the choices
    const char *kept;             // ... its sentence
    const char *later;            // the sentence under "Decide when the game starts" (-1)
    int pick;                     // the choice: 0..n-1, -1 decide when the game starts, -2 keep what I have
    const char *link, *link_text; // a choice's web page (where OpenCourse World's domain and token come from)
    int link_choice;              // ... which choice's
    GameModRow *switches;         // switches (value: the game's own bools, which the launcher flips)
    int nswitches;
    const char *const *sizes;     // the offline course pack's sizes ("None", "10,000 courses (about 51 MB)"...)
    int nsizes, size, suggested;  // ... how many (0: no pack in this build), the one chosen, the one to suggest
    const char *pack_line;        // ... the sentence under it
    const char *note;             // what the last save refused ("" nothing): a course pack that doesn't fit
} GameSetupCard;
GameSetupCard *game_setup_card(void);  // NULL: no card
int game_setup_card_rows(int choice, const GameModRow **out);  // a choice's own fields (text rows) while it is picked
void game_setup_card_save(void);
#ifdef __cplusplus
}
#endif
