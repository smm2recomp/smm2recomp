// The first-start online service page's rules (online_rules.h).
#include <stdio.h>
#include <string.h>

#include "hybrid.h"
#include "online_rules.h"

const char *os_courses(const char *value, bool set) {
    if (!set || !value || !*value) return "local";
    if (!strcmp(value, "tgrcode")) return "tgrcode";
    if (!strcmp(value, "local")) return "local";
    return "server";
}

bool os_page_due(const char *setup, bool scripted, bool env_chose, const char *force) {
    if (force && !strcmp(force, "1")) return true;
    if (force && !strcmp(force, "0")) return false;
    bool ask = force && !strcmp(force, "ask");
    if (!ask && (scripted || env_chose)) return false;
    return !setup || !*setup || !strcmp(setup, "later");
}

bool os_existing_player(bool ini_found, const char *setup) { return ini_found && (!setup || !*setup); }

bool os_keep_offered(bool ini_found, const char *setup, int current) {
    return os_existing_player(ini_found, setup) || (current >= OS_PAGE_COUNT && current < OS_COUNT);
}

int os_page_current(int current) { return current >= 0 && current < OS_PAGE_COUNT ? current : -1; }

int os_preselect(bool keep, int current) {
    return keep ? -1 : current >= 0 && current < OS_PAGE_COUNT ? current : OS_OCW;
}

bool os_probe_tgrcode(const char *courses) { return courses && !strcmp(courses, "tgrcode"); }

static int put(OsWrite *out, int n, const char *key, const char *val) {
    if (n < OS_MAX_WRITES) out[n] = (OsWrite){key, val};
    return n < OS_MAX_WRITES ? n + 1 : n;
}

int os_choice_writes(OsChoice c, OsWrite out[OS_MAX_WRITES]) {
    int n = 0;
    switch (c) {
    case OS_NEXTENDO:  // (Course World from Nextendo: nothing of the mod's would feed it, hybrid.h)
        n = put(out, n, "backend", "nextendo");
        n = put(out, n, "course_world", "backend");
        n = put(out, n, "online_setup", "nextendo");
        break;
    case OS_OCW:
        n = put(out, n, "backend", "ocw");
        n = put(out, n, "online_setup", "ocw");
        break;
    case OS_TGRCODE:  // (hundred=1: with our backend the mod must answer the login, or SMM2 asks for its own sign-in)
        n = put(out, n, "backend", "ours");
        n = put(out, n, "hundred", "1");
        n = put(out, n, "courses", "tgrcode");
        n = put(out, n, "online_setup", "tgrcode");
        break;
    case OS_SERVER:  // (server= and token= are its own rows')
        n = put(out, n, "backend", "ours");
        n = put(out, n, "hundred", "1");
        n = put(out, n, "courses", "server");
        n = put(out, n, "online_setup", "server");
        break;
    default: break;
    }
    return n;
}

int os_keep_writes(int backend_setting, bool courses_set, const char *course_world, OsWrite out[OS_MAX_WRITES]) {
    const char *cw = course_world ? course_world : "";
    int n = 0;
    if (backend_setting == 2 && !courses_set && strcmp(cw, "mod") && strcmp(cw, "backend"))
        n = put(out, n, "course_world", "mod");
    if (!courses_set) n = put(out, n, "courses", "tgrcode");
    return put(out, n, "online_setup", "kept");
}

int os_later_writes(const char *setup, bool ini_found, bool never, int backend_setting, bool courses_set,
                    const char *course_world, OsWrite out[OS_MAX_WRITES]) {
    bool unanswered = !setup || !*setup || !strcmp(setup, "later");
    if (!unanswered) return 0;
    bool existing = os_existing_player(ini_found, setup);
    if (never && existing) {  // (what they have, kept: their old settings' meaning, as "Keep what I have" keeps it)
        int n = os_keep_writes(backend_setting, courses_set, course_world, out);
        out[n - 1].val = "never";
        return n;
    }
    if (never) return put(out, 0, "online_setup", "never");
    return existing ? 0 : put(out, 0, "online_setup", "later");
}

int os_current(int backend_setting, const char *courses, bool courses_set, const char *course_world) {
    switch (backend_setting) {
    case 0: {
        const char *c = os_courses(courses, courses_set);
        return !strcmp(c, "tgrcode") ? OS_TGRCODE : !strcmp(c, "server") ? OS_SERVER : -1;
    }
    case 2: return hy_mode(2, false, course_world, courses_set).hybrid ? -1 : OS_NEXTENDO;
    case 3: return OS_OCW;
    default: return -1;
    }
}

bool os_fallback_notice(const char *why, bool unsigned_nx, const char *courses, const char *hint, char *out, size_t cap) {
    char who[200];
    if (why && *why) snprintf(who, sizeof who, "%s", why);
    else if (unsigned_nx) snprintf(who, sizeof who, "You aren't signed in to Nextendo Network");
    else return false;
    const char *c = courses ? courses : "local";
    if (!strcmp(c, "tgrcode"))
        snprintf(out, cap, "%s, so Network Play is off until the next start. Course World, the Endless Challenge and "
                 "100 Mario use TGRCode's archive, as before. To choose another service, %s.", who, hint);
    else if (!strcmp(c, "server"))
        snprintf(out, cap, "%s, so Network Play is off until the next start. Course World, the Endless Challenge and "
                 "100 Mario play your course server's courses as usual.", who);
    else
        snprintf(out, cap, "%s, so Network Play is off and Course World and the Endless Challenge have only this "
                 "device's own courses until the next start. To sign in or choose another service, %s.", who, hint);
    return true;
}

// ---- the setup screen's card (online_rules.h)
static bool answered(const char *setup) { return setup && *setup && strcmp(setup, "later"); }

int os_card_pick(bool ini_found, const char *setup, int current) {
    if (answered(setup)) return os_page_current(current) >= 0 ? current : OS_CARD_KEEP;
    if (setup && !strcmp(setup, "later")) return OS_CARD_LATER;
    if (os_existing_player(ini_found, setup)) return OS_CARD_KEEP;
    return os_preselect(false, current);
}

int os_card_writes(int pick, int initial, bool ini_found, const char *setup, bool ready, bool nx_signed_in,
                   bool other_writes, OsWrite out[OS_MAX_WRITES]) {
    if (pick == OS_CARD_KEEP || (pick == initial && ini_found)) return 0;
    if (pick >= 0 && pick < OS_COUNT && (pick != OS_OCW || ready)) {
        int n = os_choice_writes((OsChoice)pick, out);
        if (pick == OS_NEXTENDO && !nx_signed_in && n) out[n - 1].val = "later";  // (the page signs in)
        return n;
    }
    if (answered(setup) || (!ini_found && other_writes)) return put(out, 0, "online_setup", "later");
    return 0;
}
