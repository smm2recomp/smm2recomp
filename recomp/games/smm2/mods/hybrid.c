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

// ---- split routing (hybrid.h; recomp/docs/course-supply.md "I1"). WP0 skeleton: answers as before the split; WP1
// fills these in.
HyMode hy_mode_split(int backend, bool hundred, const char *course_world, bool courses_set, bool challenge_service) {
    (void)challenge_service;
    return hy_mode(backend, hundred, course_world, courses_set);  // (TODO WP1: part for nextendo-backend and ocw)
}

bool hy_mod_answers(HyMode m, HyKind kind, bool hundred_part, bool mod_course) {
    (void)kind, (void)hundred_part, (void)mod_course;
    return m.world;  // (TODO WP1: the part rules)
}

const char *hy_feed(int backend, HyMode m, const char *courses, const char *ocw_base, char *out, size_t cap) {
    (void)backend, (void)m, (void)ocw_base;
    // (what the built-in server is started with today, settings.c start_builtin_server; TODO WP1: ocw, nextendo)
    const char *c = courses ? courses : "";
    if (strcmp(c, "tgrcode") && strcmp(c, "local")) return NULL;
    snprintf(out, cap, "%s", !strcmp(c, "tgrcode") ? "tgrcode" : "");
    return out;
}
