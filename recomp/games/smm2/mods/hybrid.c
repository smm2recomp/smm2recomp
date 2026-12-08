// Which parts of Course World the mod answers, per online backend (hybrid.h).
#include <string.h>

#include "hybrid.h"

HyMode hy_mode(int backend, bool hundred, const char *course_world, bool courses_set) {
    const char *cw = course_world ? course_world : "";
    HyMode none = {false, false, false}, hybrid = {true, false, true};
    switch (backend) {
    case 0: return (HyMode){hundred, hundred, false};          // ours: the mod's whole path, or nothing
    case 1: return !strcmp(cw, "mod") ? hybrid : none;          // local-nex: hybrid only when asked for (tests)
    case 2:                                                     // nextendo: Course World theirs unless the mod's
        if (!strcmp(cw, "backend")) return none;                //   (asked for, or a course source of its own set)
        return !strcmp(cw, "mod") || courses_set ? hybrid : none;
    case 3: return none;                                        // ocw: all of it is OCW's own, the mod answers none
    default: return none;
    }
}
