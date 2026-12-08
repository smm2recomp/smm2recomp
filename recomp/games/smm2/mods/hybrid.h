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
#pragma once
#include <stdbool.h>

typedef struct {
    bool world;   // the mod answers Course World's requests: courses, makers, the Endless Challenge, 100 Mario
    bool login;   // ... and the login: the enl session and Course World's login sequence (no NEX connection)
    bool hybrid;  // the game's own NEX client is logged in to the backend while the mod answers Course World
} HyMode;

// backend: the NetBackend in effect (0 ours, 1 local-nex, 2 nextendo, 3 ocw); hundred: hundred=1;
// course_world: "" (unset), "mod" or "backend" (any other value counts as unset); courses_set: courses= was given
// (smm2mods.ini or RECOMP_MOD_COURSES)
HyMode hy_mode(int backend, bool hundred, const char *course_world, bool courses_set);
