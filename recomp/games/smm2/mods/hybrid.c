// Which parts of Course World the mod answers, per online backend (hybrid.h).
#include <stdio.h>
#include <string.h>

#include "hybrid.h"

HyMode hy_mode(int backend, bool hundred, const char *course_world, bool courses_set) {
    const char *cw = course_world ? course_world : "";
    HyMode none = {false, false, false, false}, hybrid = {true, false, true, false};
    switch (backend) {
    case 0: return (HyMode){hundred, hundred, false, false};          // ours: the mod's whole path, or nothing
    case 1: return !strcmp(cw, "mod") ? hybrid : none;          // local-nex: hybrid only when asked for (tests)
    case 2:                                                     // nextendo: Course World theirs unless the mod's
        if (!strcmp(cw, "backend")) return none;                //   (asked for, or a course source of its own set)
        return !strcmp(cw, "mod") || courses_set ? hybrid : none;
    case 3: return none;                                        // ocw: all of it is OCW's own, the mod answers none
    default: return none;
    }
}

// ---- split routing (hybrid.h; recomp/docs/course-supply.md "I1"): the service keeps Course World, Network Play and
// SMM2's own Endless Challenge, the mod answers only the 100 Mario part of Challenge Modes (its run on the hub).
HyMode hy_mode_split(int backend, bool hundred, const char *course_world, bool courses_set, bool challenge_service) {
    HyMode m = hy_mode(backend, hundred, course_world, courses_set);
    const char *cw = course_world ? course_world : "";
    bool split;
    switch (backend) {
    case 1: split = !strcmp(cw, "backend"); break;                         // local-nex: asked for (the leak test)
    case 2: split = !m.world && (!strcmp(cw, "backend") || !courses_set); break;  // nextendo: Course World theirs
    case 3: split = true; break;                                           // ocw: always (it has no mod path)
    default: split = false;                                                // ours: the mod's whole path or nothing
    }
    if (split && !challenge_service) m.part = true;  // (challenge=service: all of it the service's, as before 0.7.20)
    return m;
}

bool hy_mod_answers(HyMode m, HyKind kind, bool hundred_part, bool mod_course) {
    if (m.world) return true;
    if (!m.part) return false;
    switch (kind) {
    case HY_RUN: return hundred_part;
    case HY_COURSE: return hundred_part && mod_course;  // (a course of the service's own, even in 100 Mario: theirs)
    default: return false;                              // (Course World, the config, the own record: the service's)
    }
}

const char *hy_feed(int backend, HyMode m, const char *courses, const char *ocw_base, char *out, size_t cap) {
    const char *c = courses ? courses : "";
    if (m.part) {  // (the hub's feed follows the service, whatever courses= says)
        if (backend == 2) snprintf(out, cap, "nextendo");  // (push only: the player's own native play)
        else if (backend == 3 && ocw_base && *ocw_base) snprintf(out, cap, "ocw:%s", ocw_base);
        else snprintf(out, cap, "%s", "");                // (no domain known, or local-nex: held courses and the pack)
        return out;
    }
    if (!m.world) return NULL;  // (the mod off, or challenge=service: no hub)
    if (strcmp(c, "tgrcode") && strcmp(c, "local")) return NULL;  // (courses=server: the player's own server)
    snprintf(out, cap, "%s", !strcmp(c, "tgrcode") ? "tgrcode" : "");
    return out;
}

HyMode hy_mode_ruleset(HyMode m, bool ruleset_hundred) {
    if (!ruleset_hundred) m.part = false;  // (100 Mario off: nothing of the split's, not even its status or harvest)
    return m;
}

bool hy_hundred_part(bool hundred_rules, bool in_challenge) { return hundred_rules && in_challenge; }

bool hy_native_read_fails(HyMode m, bool hundred_mode) { return m.part && !hundred_mode; }

bool hy_init_blocked(HyMode m, bool hundred_mode, bool native_unknown) {
    return m.part && !hundred_mode && native_unknown;
}
