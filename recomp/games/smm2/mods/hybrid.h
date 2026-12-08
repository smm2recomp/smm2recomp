// Which parts of Course World the SMM2 mod answers, for each online backend (games/smm2/mods/mod.h,
// runtime/net/netcfg.h). Plain C11, no guest headers (tools/test_hybrid.c tests it on its own).
//
// - ours: the mod answers everything with hundred=1 (Course World, the Endless Challenge, 100 Mario and the login:
//   the enl session logs in without NEX), nothing without it.
// - nextendo: all of Course World is Nextendo's (the mod answers nothing) unless a course source of the mod's is set:
//   course_world=mod, or courses= set without course_world= (DECISIONS.md 2026-12-08: TGRCode is no default any more,
//   and with courses= unset nothing of the mod's could feed Course World). Then hybrid ("Nextendo for multiplayer
//   only", DECISIONS.md 2026-10-20): the game's own NEX client logs in to Nextendo, Network Play is theirs; Course
//   World, the Endless Challenge and 100 Mario are the mod's, whatever hundred= says. course_world=backend always
//   leaves Course World to Nextendo.
// - local-nex: the game's own NEX client against a local test server; course_world=mod makes it hybrid (tests).
// - ocw: OpenCourse World answers all of it (mods/ocw.c), so the mod answers nothing - as course_world=backend does
//   for nextendo. Course World, the Endless Challenge and 100 Mario are OCW's own.
// - split (0.7.20, hy_mode_split): with nextendo's or ocw's Course World (and local-nex with course_world=backend, for
//   the tests) the mod still answers the 100 Mario part of Challenge Modes, from the built-in server ("the hub"), and
//   nothing else: Course World, Network Play and SMM2's own Endless Challenge stay the backend's.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool world;   // the mod answers Course World's requests: courses, makers, the Endless Challenge, 100 Mario
    bool login;   // ... and the login: the enl session and Course World's login sequence (no NEX connection)
    bool hybrid;  // the game's own NEX client is logged in to the backend while the mod answers Course World
    bool part;    // split (0.7.20, recomp/docs/course-supply.md): world is false, and the mod answers only the 100
                  // Mario part of Challenge Modes (its run on the built-in server, the "hub"); Course World, Network
                  // Play and SMM2's own Endless Challenge stay the backend's. Set by hy_mode_split only.
} HyMode;

// backend: the NetBackend in effect (0 ours, 1 local-nex, 2 nextendo, 3 ocw); hundred: hundred=1;
// course_world: "" (unset), "mod" or "backend" (any other value counts as unset); courses_set: courses= was given
// (smm2mods.ini or RECOMP_MOD_COURSES)
HyMode hy_mode(int backend, bool hundred, const char *course_world, bool courses_set);

// ---- Split routing (0.7.20; the contract is recomp/docs/course-supply.md, "I1", with its leak list: which request
// goes where during a 100 Mario run). tools/test_hybrid.c's split_table, mod_answers and feeds cases.

// hy_mode plus the split: part is set for nextendo with Course World the backend's (course_world=backend, or unset
// with courses= unset) and for ocw - unless challenge_service (challenge=service in smm2mods.ini: the escape hatch,
// Challenge Modes all the backend's as before 0.7.20, no 100 Mario). Never together with world.
HyMode hy_mode_split(int backend, bool hundred, const char *course_world, bool courses_set, bool challenge_service);

// ruleset=smm2 (100 Mario turned off on the Mods tab) keeps the split's part off altogether: no status or play info of
// the mod's, no hub started, no harvest, no service player id sent (the contract's "split mode then answers nothing").
// world, login and hybrid are left as they are. Applied after hy_mode_split (settings.c mode()).
HyMode hy_mode_ruleset(HyMode m, bool ruleset_hundred);

// hy_mod_answers' hundred_part: Challenge Modes is on 100 Mario (hundred_rules: mod_hundred_rules()) and the player
// is inside it now (in_challenge: from Course World's Endless Activate to its menu's Disappear towards Course World,
// bridge.c hundred_in_challenge). mod_hundred_rules() alone stays true all through Course World after a 100 Mario
// visit (it is the mode the next visit opens on), and Course World's requests about a course the hub dealt are the
// service's there.
bool hy_hundred_part(bool hundred_rules, bool in_challenge);

// Split mode, the service's own read of SMM2's Endless (108 status, 115 play info) failed. hundred_mode: Challenge
// Modes is on 100 Mario (mod_hundred_rules()). True: the request fails (the game's error, as before 0.7.20) - in
// SMM2's part, where "no run" would offer New Game, and its Init (109, the service's there) resets the real run.
// False (in 100 Mario, or not split): the failure is ignored, SMM2's runs are unknown (hy_init_blocked).
bool hy_native_read_fails(HyMode m, bool hundred_mode);

// Split mode, a New Game (109) in SMM2's part while SMM2's runs are unknown (native_unknown: the last 108 or 115 of the
// service's failed and was ignored, in 100 Mario; the player switched to SMM2's Endless since): it fails at once and
// goes nowhere, rather than to the service, which may hold a run the menu didn't show.
bool hy_init_blocked(HyMode m, bool hundred_mode, bool native_unknown);

// What kind of request a wrapper is (the leak list in course-supply.md names every wrapper's kind).
typedef enum {
    HY_RUN,     // an Endless run request: status (108), New Game (109), start (110), clear (111), skip (112), suspend
                // (113), finish (114), play info (115), rank (116), the Endless search (79, type 0xE)
    HY_COURSE,  // a request about one course: GetObject (PrepareGetObject 25 + the file), GetCourses (70), the
                // course list info, the id check, comments, the bug report (142), CanPostRatingAndComment,
                // PostRatingInfo, PostPlayResult
    HY_WORLD,   // everything else of Course World and its login: lists, makers, uploads, Super Worlds, the
                // application config, the player's own record
} HyKind;

// The mod answers this request (else the game's own request goes to the backend). hundred_part: the player is in
// the 100 Mario part of Challenge Modes now (hy_hundred_part: mod_hundred_rules() and inside Challenge Modes);
// mod_course: the request's course is one the hub
// dealt (endless_has_course(id); ignored for HY_RUN and HY_WORLD).
//   world set: true (as before 0.7.20). part set: HY_RUN -> hundred_part; HY_COURSE -> hundred_part && mod_course;
//   HY_WORLD -> false. Neither: false.
bool hy_mod_answers(HyMode m, HyKind kind, bool hundred_part, bool mod_course);

// The built-in server's course feed for these settings, written into out (cap bytes): "tgrcode", "ocw:<base>"
// (ocw_base: "https://<domain>", or "https://<domain>@<ip>" with an "ip" in ocw-config.json; never a token),
// "nextendo" (push only: courses come from the player's own native play, no requests of the hub's), or "" (the hub
// with no feed: held courses and the pack). Returns out, or NULL when no hub runs for these settings (courses=server
// with the mod answering: the player's own server). courses: as resolved (online_rules.h os_courses).
const char *hy_feed(int backend, HyMode m, const char *courses, const char *ocw_base, char *out, size_t cap);
