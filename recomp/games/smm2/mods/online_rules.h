// The online service a player picks on the first-start "Online service" page (runtime/ui/online_setup.mm draws it,
// games/smm2/mods/online_setup.c fills it in), and the rules around it. Plain C11, no guest headers
// (tools/test_online_setup.c tests them on their own).
//
// The page's choice is kept in smm2mods.ini as online_setup=<what> (DECISIONS.md 2026-12-08):
//   (absent)   the page was never answered: it shows. With an smm2mods.ini already there, the player is from before
//              the page and "Keep what I have" is theirs to choose (their old defaults: TGRCode).
//   later      a new player closed it with "Later": it shows again at the next start
//   never      "Don't ask again": it never shows again (the Online tab still opens it)
//   ocw | tgrcode | server | kept   what was chosen: it never shows again (tgrcode: chosen on the page before TGRCode
//              was hidden, the same day)
//   nextendo   chosen while Nextendo Network was offered. It shut down for good (December 2026, #152): read as
//              "later" (os_setup_read), so the page shows again for a new choice, and settings.c writes it so.
//
// TGRCode is hidden (owner, 2026-12-08, DECISIONS.md "TGRCode hidden"): its archive answered 502 for days, so the page
// doesn't offer it and nothing checks it unless the player's settings already use it (courses=tgrcode, or
// RECOMP_MOD_COURSES=tgrcode). Its code stays: OS_TGRCODE is a choice the page doesn't show (after OS_PAGE_COUNT), so
// what such a player has is still recognised, kept and described, and it can come back by moving it into the page.
#pragma once
#include <stdbool.h>
#include <stddef.h>

// The page's choices in the order it shows them. OpenCourse World first: it is the recommended, pre-selected one
// since 0.7.20 (owner, 2026-12-08; recomp/docs/course-supply.md). Nextendo Network, offered until it shut down for
// good (#152), is gone. Only the names are written to smm2mods.ini, never these numbers.
typedef enum { OS_OCW, OS_SERVER, OS_PAGE_COUNT, OS_TGRCODE = OS_PAGE_COUNT, OS_COUNT } OsChoice;

// online_setup= as the rules take it: "nextendo" (a service that is gone) reads as "later", so the page shows again;
// anything else as it is (NULL stays NULL).
const char *os_setup_read(const char *setup);

// The choice the page has picked when it opens: "Keep what I have" (-1) when offered, else the one in use
// (current: os_page_current's answer), else the recommended one (OS_OCW).
int os_preselect(bool keep, int current);

// courses= as it is resolved: "tgrcode", "local" (the course server built into the app with only its own courses,
// nothing fetched from anywhere) or "server" (server= / token=). Unset: "local" - TGRCode is no default any more
// (#131: its archive answered 502 for days and every new player's Course World was empty). Any other value: "server",
// as before.
const char *os_courses(const char *value, bool set);

// The page shows at this start: online_setup= is absent or "later"; never in a scripted run (a test's input or a
// replay: scripted), nor when the environment chose the service (RECOMP_NET_BACKEND / RECOMP_MOD_COURSES: env_chose).
// force (RECOMP_ONLINE_SETUP): "1" always, "0" never, "ask" the ini's answer alone (a test of the page itself), NULL or
// anything else: the rule above.
bool os_page_due(const char *setup, bool scripted, bool env_chose, const char *force);

// A player from before the page: an smm2mods.ini without online_setup=.
bool os_existing_player(bool ini_found, const char *setup);

// "Keep what I have" is offered: to a player from before the page, and to one whose settings amount to a choice the
// page doesn't show (current: os_current's answer; OS_TGRCODE, hidden) - so the page doesn't read as if they had
// nothing.
bool os_keep_offered(bool ini_found, const char *setup, int current);

// The choice the page marks as the one in use (current: os_current's answer): -1 for one the page doesn't show.
int os_page_current(int current);

// TGRCode's archive is checked (a request to tgrcode.com in the background) only when it is the course source in use
// (courses: as resolved, os_courses) - never for a player who doesn't use it.
bool os_probe_tgrcode(const char *courses);

// The smm2mods.ini lines a choice writes, key = value; returns how many (at most OS_MAX_WRITES). online_setup= is
// always the last one.
#define OS_MAX_WRITES 6
typedef struct { const char *key, *val; } OsWrite;
int os_choice_writes(OsChoice c, OsWrite out[OS_MAX_WRITES]);

// "Keep what I have" (a player from before the page): the lines that keep what their settings meant before
// 2026-12-08 - courses=tgrcode where courses= was unset (the old default) - then online_setup=kept.
// backend_setting: the NetBackend set (0 ours, 1 local-nex, 2 ocw); course_world: as read. (Both only mattered for
// the nextendo backend, which is gone: #152.)
int os_keep_writes(int backend_setting, bool courses_set, const char *course_world, OsWrite out[OS_MAX_WRITES]);

// "Later" (and closing the page): nothing for a player from before the page (so they keep "Keep what I have" until
// they choose), online_setup=later for a new one (so a later start doesn't take them for one from before), nothing
// once a choice is made (the page opened again from the Online tab and left). "Don't ask again": online_setup=never,
// unless a choice is made already - and for a player from before the page what "Keep what I have" writes, with
// online_setup=never (they would read it as "leave my setup alone": without it the page's new defaults would take
// their Course World away from TGRCode, for good and with nothing said).
// setup: online_setup= as read; ini_found: smm2mods.ini was there; the rest as os_keep_writes.
int os_later_writes(const char *setup, bool ini_found, bool never, int backend_setting, bool courses_set,
                    const char *course_world, OsWrite out[OS_MAX_WRITES]);

// Which of the choices the settings amount to now (-1: none of them - a player before any choice, with this device's
// own courses; hybrid; local-nex). courses: as set (NULL / "" unset).
int os_current(int backend_setting, const char *courses, bool courses_set, const char *course_world);

// The notice as the game logs in to Course World while the backend set isn't used this session (games/smm2/mods/
// online.c): why (net_backend_fallback_why(): its login failed...). What Course World has then is the mod's course
// source (courses: as resolved): TGRCode's or the player's server's courses as usual, or with "local" only this
// device's own courses, which it says, with where to choose a service. With TGRCode (hidden) it says TGRCode's
// archive, as before, and where to choose another service (not "as usual": its archive has stopped answering for
// days at a time).
// Returns false (out untouched) when there is nothing to say. hint: where the menu's Online tab is.
bool os_fallback_notice(const char *why, const char *courses, const char *hint, char *out, size_t cap);

// The notice, once, in the session whose settings still named Nextendo Network (retired: net_backend_retired(), NULL
// or "" for none) - it shut down for good (#152): Network Play is gone, and what Course World has now (courses: as
// resolved; as os_fallback_notice). Returns false (out untouched) when there is nothing to say.
bool os_retired_notice(const char *retired, const char *courses, const char *hint, char *out, size_t cap);

// ---- The setup screen's "Online and settings" card (runtime/ui/launcher.mm, before the game starts; owner,
// 2026-12-08: "have the most useful settings show up ... including setting up OCW from the start"). It offers the
// page's choices, plus "Decide when the game starts" (OS_CARD_LATER) and, for a player who has something none of them
// is, "Keep what I have" (OS_CARD_KEEP). A choice there writes what the page would, so the page doesn't show again -
// except "Decide when the game starts".
#define OS_CARD_LATER (-1)
#define OS_CARD_KEEP (-2)

// The choice the card opens with: what smm2mods.ini says now (ini_found: it is there; setup: online_setup= as read;
// current: os_current's answer). Answered: the choice in use, else "Keep what I have" (TGRCode, "kept", "never" with
// none of the choices); online_setup=later: "Decide when the game starts"; a player from before the page: "Keep what I
// have" (the page offers it to them first too); a new player (no smm2mods.ini): the recommended one, OpenCourse World.
int os_card_pick(bool ini_found, const char *setup, int current);

// What the card's choice writes into smm2mods.ini (online_setup= last; 0: nothing), when the player presses Set up
// and play / Play. pick: the card's choice now; initial: os_card_pick's; ready: the choice's own fields are filled
// in (OpenCourse World: the domain and the token; the others: true, as on the page); other_writes: the card writes
// other settings into smm2mods.ini too.
//   - unchanged with an smm2mods.ini there (a returning player): nothing, whatever it is
//   - "Keep what I have": nothing
//   - a choice (ready): what the page writes (os_choice_writes)
//   - "Decide when the game starts", or OpenCourse World without its domain and token: online_setup=later for a
//     player who had answered (the page shows again); for a new player only when other settings create the
//     smm2mods.ini (without online_setup= they would be taken for one from before the page, os_existing_player);
//     nothing for a player from before the page (the page shows, with "Keep what I have", as before)
int os_card_writes(int pick, int initial, bool ini_found, const char *setup, bool ready, bool other_writes,
                   OsWrite out[OS_MAX_WRITES]);

// ---- The Online tab's one "Online service" choice (owner, 2026-12-17: the tab had two rows for one thing - "Choose a
// service" (the page above: OpenCourse World / my own course server) and "Online backend" (the network setting:
// "Our server" / OpenCourse World / the local test server)). One row now; its value is what both meant:
//   backend=ocw                                 OpenCourse World
//   backend=ours, courses=server (or any other) My own server
//   backend=ours, courses=tgrcode               TGRCode's archive (hidden: offered only while it is in use)
//   backend=ours, courses unset / local         none chosen yet (the row says "Not chosen")
//   backend=local-nex                           Local test server (a developer's; offered only where one is set up)
// Picking one writes what the page's choice writes (os_choice_writes; the test server: backend=local-nex alone), so
// the old keys and values stay as they were and both old rows read back the same.
typedef enum { OSV_OCW, OSV_SERVER, OSV_TGRCODE, OSV_TEST_SERVER, OSV_COUNT } OsService;
extern const char *const os_service_names[OSV_COUNT];
// what the settings amount to (backend_setting: 0 ours, 1 local-nex, 2 ocw; courses: as set), -1 none
int os_service_current(int backend_setting, const char *courses, bool courses_set);
// the row's services in order (out) and the one selected (*sel, an index into out; -1 none); test_server: one is set up
int os_service_list(int backend_setting, const char *courses, bool courses_set, bool test_server, int out[OSV_COUNT],
                    int *sel);
// the smm2mods.ini / network lines picking svc writes; how many
int os_service_writes(int svc, OsWrite out[OS_MAX_WRITES]);
// the backend setting a service stands for (0 ours, 1 local-nex, 2 ocw; -1 none): the old "Online backend" row's value
int os_service_backend(int svc);

// ---- Network Play (online multiplayer: Co-op, Versus, Play with friends; #159). It found other players through
// Nextendo Network, which shut down for good (#152); OpenCourse World and our server serve courses only. The game's
// own client then fails the search and shows the system's error dialog with a bare code (2306-0116 with OpenCourse
// World: am.c's error applet). Instead the notice says what happened and what still works.
// module, desc: the error's code as the dialog shows it (2306, 116), 0 for an error without one; netplay: the game
// asked its online session for a match since the last error (online.c: an enl matchmaking command); backend: the
// NetBackend in effect (0 ours, 1 local-nex, 2 ocw).
// True (and the notice in out) for a NEX error (module 2306) while Network Play is looking for players, and for
// 2306-0116 itself (Network Play's code, #159) - with ours or ocw only: local-nex is a developer's test server that
// does matchmaking (tools/nex_test_server), its errors stay the game's. False (out untouched) otherwise.
#define OS_NETPLAY_MODULE 2306
#define OS_NETPLAY_DESC 116
bool os_netplay_notice(unsigned module, unsigned desc, bool netplay, int backend, char *out, size_t cap);
// The notice's text; with a code (module not 0) it ends with it. With our server (the mod answers the enl session) a
// match asked for gets no error at all - the game would show "Searching for a room..." for good - so online.c shows
// this, without a code, as the request comes (the game's flow unchanged: B goes back as before).
void os_netplay_text(unsigned module, unsigned desc, char *out, size_t cap);
