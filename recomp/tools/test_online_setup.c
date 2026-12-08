// Tests for games/smm2/mods/online_rules.c (with hybrid.c): the first-start "Online service" page's rules - what
// courses= resolves to, when the page shows, who is offered "Keep what I have", what each choice writes into
// smm2mods.ini, which choice the settings amount to, and the notice when the backend set isn't used this session; and
// that TGRCode, hidden (DECISIONS.md "TGRCode hidden"), is none of the page's choices yet stays what a player has;
// and the setup screen's card (what it opens with, what it writes).
// `make test-online-setup`.
// Usage: test_online_setup [case...]   (no case: all of them)
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../games/smm2/mods/hybrid.h"
#include "../games/smm2/mods/online_rules.h"

static int failures;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) { printf("  %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; }     \
    } while (0)

// The writes as one "k=v k=v" line, to compare with a want line
static const char *joined(const OsWrite *w, int n) {
    static char buf[256];
    buf[0] = 0;
    for (int i = 0; i < n; i++)
        snprintf(buf + strlen(buf), sizeof buf - strlen(buf), "%s%s=%s", i ? " " : "", w[i].key, w[i].val);
    return buf;
}

// courses= unset is this device's own courses, never TGRCode (#131); set, as it was
static void courses_default(void) {
    static const struct { const char *v; bool set; const char *want; } rows[] = {
        {NULL, false, "local"},     {"", false, "local"},          {"tgrcode", false, "local"},  // (not set: ignored)
        {"tgrcode", true, "tgrcode"}, {"server", true, "server"}, {"local", true, "local"},
        {"", true, "local"},        {"bogus", true, "server"},     // (anything else meant our server before)
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        const char *got = os_courses(rows[i].v, rows[i].set);
        CHECK(!strcmp(got, rows[i].want), "os_courses(\"%s\", %d) = %s, want %s", rows[i].v ? rows[i].v : "(null)",
              rows[i].set, got, rows[i].want);
    }
}

// When the page shows: until a choice (or "don't ask again"); not in scripted runs or with the service in the
// environment; RECOMP_ONLINE_SETUP forces it either way, or "ask" asks the ini alone
static void page_due(void) {
    static const struct { const char *setup; bool scripted, env; const char *force; bool want; } rows[] = {
        {NULL, false, false, NULL, true},           // a new player: no smm2mods.ini
        {"", false, false, NULL, true},             // a player from before the page
        {"later", false, false, NULL, true},        // "Later": again at the next start
        {"never", false, false, NULL, false},       // "Don't ask again"
        {"nextendo", false, false, NULL, false},    // chosen
        {"ocw", false, false, NULL, false},
        {"tgrcode", false, false, NULL, false},
        {"server", false, false, NULL, false},
        {"kept", false, false, NULL, false},
        {NULL, true, false, NULL, false},           // a test's input / a replay: never over it
        {NULL, false, true, NULL, false},           // RECOMP_NET_BACKEND / RECOMP_MOD_COURSES chose already
        {"never", false, false, "1", true},         // forced on
        {NULL, false, false, "0", false},           // forced off
        {NULL, true, true, "ask", true},            // a test of the page itself: the ini decides
        {"kept", true, false, "ask", false},
        {"later", true, false, "bogus", false},     // (an unknown force is no force)
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        bool got = os_page_due(rows[i].setup, rows[i].scripted, rows[i].env, rows[i].force);
        CHECK(got == rows[i].want, "os_page_due(\"%s\", %d, %d, \"%s\") = %d, want %d",
              rows[i].setup ? rows[i].setup : "(null)", rows[i].scripted, rows[i].env,
              rows[i].force ? rows[i].force : "(null)", got, rows[i].want);
    }
}

// "Keep what I have" is for players from before the page only
static void existing_player(void) {
    CHECK(!os_existing_player(false, NULL), "no smm2mods.ini: a new player");
    CHECK(os_existing_player(true, NULL), "an smm2mods.ini without online_setup=: from before the page");
    CHECK(os_existing_player(true, ""), "online_setup= empty: from before the page");
    CHECK(!os_existing_player(true, "later"), "online_setup=later: a new player who chose Later");
    CHECK(!os_existing_player(true, "kept"), "online_setup=kept: answered");
}

static void choice_writes(void) {
    static const struct { OsChoice c; const char *want; } rows[] = {
        {OS_NEXTENDO, "backend=nextendo course_world=backend online_setup=nextendo"},
        {OS_OCW, "backend=ocw online_setup=ocw"},
        {OS_TGRCODE, "backend=ours hundred=1 courses=tgrcode online_setup=tgrcode"},
        {OS_SERVER, "backend=ours hundred=1 courses=server online_setup=server"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        OsWrite w[OS_MAX_WRITES];
        int n = os_choice_writes(rows[i].c, w);
        CHECK(!strcmp(joined(w, n), rows[i].want), "choice %d writes \"%s\", want \"%s\"", rows[i].c, joined(w, n),
              rows[i].want);
        CHECK(n > 0 && !strcmp(w[n - 1].key, "online_setup"), "choice %d: online_setup= last", rows[i].c);
    }
    OsWrite w[OS_MAX_WRITES];
    CHECK(os_choice_writes(OS_COUNT, w) == 0, "no such choice: nothing written");
}

// "Keep what I have" keeps the old meaning of the player's settings
static void keep_writes(void) {
    static const struct { int backend; bool courses_set; const char *cw; const char *want; } rows[] = {
        {0, false, "", "courses=tgrcode online_setup=kept"},        // our backend, the old default source
        {0, true, "", "online_setup=kept"},                         // courses= chosen: kept as it is
        {2, false, "", "course_world=mod courses=tgrcode online_setup=kept"},  // the old hybrid from TGRCode
        {2, false, NULL, "course_world=mod courses=tgrcode online_setup=kept"},
        {2, true, "", "online_setup=kept"},                         // hybrid already (courses= set)
        {2, false, "backend", "courses=tgrcode online_setup=kept"}, // Course World was Nextendo's: stays so
        {2, false, "mod", "courses=tgrcode online_setup=kept"},
        {3, false, "", "courses=tgrcode online_setup=kept"},        // ocw (courses= unused there; harmless)
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        OsWrite w[OS_MAX_WRITES];
        int n = os_keep_writes(rows[i].backend, rows[i].courses_set, rows[i].cw, w);
        CHECK(!strcmp(joined(w, n), rows[i].want), "keep(%d, %d, \"%s\") writes \"%s\", want \"%s\"", rows[i].backend,
              rows[i].courses_set, rows[i].cw ? rows[i].cw : "(null)", joined(w, n), rows[i].want);
    }
    // what is kept is what the player ran with before 2026-12-08: the old hybrid rule (nextendo, courses= unset ->
    // hybrid) and the old default source (TGRCode)
    OsWrite w[OS_MAX_WRITES];
    int n = os_keep_writes(2, false, "", w);
    const char *cw = "";
    bool cs = false;
    for (int i = 0; i < n; i++) {
        if (!strcmp(w[i].key, "course_world")) cw = w[i].val;
        if (!strcmp(w[i].key, "courses")) cs = true;
    }
    HyMode m = hy_mode(2, true, cw, cs);
    CHECK(m.world && m.hybrid, "kept nextendo: hybrid as before (got world %d hybrid %d)", m.world, m.hybrid);
}

static void later_writes(void) {
    // (backend, courses_set, course_world: the settings as read; they matter only to "Don't ask again" from a player
    // from before the page)
    static const struct { const char *setup; bool ini, never; int backend; bool cs; const char *cw; const char *want; } rows[] = {
        {NULL, true, false, 0, false, "", ""},                        // Later, a player from before the page: nothing
        {NULL, true, false, 2, false, "", ""},                        //  written (the page comes back)
        {NULL, false, false, 0, false, "", "online_setup=later"},     // Later, a new player (no smm2mods.ini yet)
        {"later", true, false, 0, false, "", "online_setup=later"},   // ... again (the same line, rewritten)
        // Don't ask again, a player from before the page: what they have, kept ("Keep what I have"'s writes)
        {NULL, true, true, 0, false, "", "courses=tgrcode online_setup=never"},
        {NULL, true, true, 2, false, "", "course_world=mod courses=tgrcode online_setup=never"},
        {NULL, true, true, 2, false, NULL, "course_world=mod courses=tgrcode online_setup=never"},
        {NULL, true, true, 0, true, "", "online_setup=never"},       // (courses= set already: as it is)
        {"", true, true, 2, true, "", "online_setup=never"},
        {NULL, true, true, 3, false, "", "courses=tgrcode online_setup=never"},
        // Don't ask again, a new player (or after Later): the new defaults, nothing else
        {NULL, false, true, 0, false, "", "online_setup=never"},
        {NULL, false, true, 2, false, "", "online_setup=never"},
        {"later", true, true, 2, false, "", "online_setup=never"},
        {"nextendo", true, false, 2, false, "backend", ""},           // the page opened again from the Online tab and
        {"kept", true, true, 0, false, "", ""},                       // left: the choice stays
        {"never", true, false, 0, false, "", ""},
        {"never", true, true, 0, false, "", ""},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        OsWrite w[OS_MAX_WRITES];
        int n = os_later_writes(rows[i].setup, rows[i].ini, rows[i].never, rows[i].backend, rows[i].cs, rows[i].cw, w);
        CHECK(!strcmp(joined(w, n), rows[i].want), "later(\"%s\", %d, %d, %d, %d, \"%s\") writes \"%s\", want \"%s\"",
              rows[i].setup ? rows[i].setup : "(null)", rows[i].ini, rows[i].never, rows[i].backend, rows[i].cs,
              rows[i].cw ? rows[i].cw : "(null)", joined(w, n), rows[i].want);
    }
    // Don't ask again from the old hybrid player (backend=nextendo, nothing else): still hybrid from TGRCode, as
    // before - not Nextendo's own Course World for good
    OsWrite w[OS_MAX_WRITES];
    int n = os_later_writes(NULL, true, true, 2, false, "", w);
    const char *cw = "", *courses = NULL;
    for (int i = 0; i < n; i++) {
        if (!strcmp(w[i].key, "course_world")) cw = w[i].val;
        if (!strcmp(w[i].key, "courses")) courses = w[i].val;
    }
    HyMode m = hy_mode(2, true, cw, courses != NULL);
    CHECK(m.world && m.hybrid && courses && !strcmp(os_courses(courses, true), "tgrcode"),
          "don't ask again, old hybrid: hybrid from TGRCode as before (world %d hybrid %d)", m.world, m.hybrid);
    CHECK(!os_page_due(w[n - 1].val, false, false, NULL), "don't ask again, old hybrid: not shown again");
    // and the page's rule reads them back as meant
    CHECK(os_page_due("later", false, false, NULL), "after Later: shown again");
    CHECK(!os_page_due("never", false, false, NULL), "after Don't ask again: not shown");
    CHECK(!os_existing_player(true, "later"), "after Later: not taken for a player from before the page");
}

// Which choice the settings amount to (the page marks it); each choice's own writes amount to that choice
static void current(void) {
    static const struct { int backend; const char *courses; bool set; const char *cw; int want; } rows[] = {
        {0, NULL, false, "", -1},             // before any choice: this device's own courses
        {0, "tgrcode", true, "", OS_TGRCODE},
        {0, "server", true, "", OS_SERVER},
        {0, "local", true, "", -1},
        {2, NULL, false, "", OS_NEXTENDO},    // Course World from Nextendo
        {2, NULL, false, "backend", OS_NEXTENDO},
        {2, "tgrcode", true, "backend", OS_NEXTENDO},
        {2, "tgrcode", true, "", -1},         // hybrid: none of the page's choices
        {2, NULL, false, "mod", -1},
        {3, NULL, false, "", OS_OCW},
        {1, NULL, false, "", -1},             // local-nex: a developer's
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        int got = os_current(rows[i].backend, rows[i].courses, rows[i].set, rows[i].cw);
        CHECK(got == rows[i].want, "os_current(%d, \"%s\", %d, \"%s\") = %d, want %d", rows[i].backend,
              rows[i].courses ? rows[i].courses : "(null)", rows[i].set, rows[i].cw, got, rows[i].want);
    }
    for (int c = 0; c < OS_COUNT; c++) {
        OsWrite w[OS_MAX_WRITES];
        int n = os_choice_writes((OsChoice)c, w), backend = 0;
        const char *courses = NULL, *cw = "";
        for (int i = 0; i < n; i++) {
            if (!strcmp(w[i].key, "backend"))
                backend = !strcmp(w[i].val, "nextendo") ? 2 : !strcmp(w[i].val, "ocw") ? 3 : 0;
            if (!strcmp(w[i].key, "courses")) courses = w[i].val;
            if (!strcmp(w[i].key, "course_world")) cw = w[i].val;
        }
        int got = os_current(backend, courses, courses != NULL, cw);
        CHECK(got == c, "choice %d's own writes amount to %d", c, got);
        // even over a player's courses=tgrcode from before: Nextendo's Course World stays Nextendo's
        if (c == OS_NEXTENDO) CHECK(os_current(backend, "tgrcode", true, cw) == OS_NEXTENDO, "nextendo over courses=");
    }
}

// The notice when the backend set isn't used this session: it says what Course World has then - never "as usual"
// when that is this device's own courses (Nextendo chosen on the page leaves courses= unset)
static void fallback_notice(void) {
    char t[500];
    strcpy(t, "untouched");
    CHECK(!os_fallback_notice("", false, "local", "HINT", t, sizeof t) && !strcmp(t, "untouched"),
          "nothing to say: no notice");
    CHECK(!os_fallback_notice(NULL, false, "tgrcode", "HINT", t, sizeof t), "no reason: no notice");
    static const struct { const char *why; bool unsigned_nx; const char *courses; const char *has, *hasnt; } rows[] = {
        {"Nextendo Network refuses this account online (e-mail not verified)", false, "local",
         "only this device's own courses", "as usual"},
        {"", true, "local", "You aren't signed in to Nextendo Network", "as usual"},
        {"", true, NULL, "only this device's own courses", "as usual"},
        {"its login failed", false, "local", "HINT", "as usual"},
        {"its login failed", false, "tgrcode", "TGRCode's archive, as before", "as usual"},  // (hidden: where to
        {"its login failed", false, "tgrcode", "To choose another service, HINT", "only this device"},  // choose)
        {"", true, "server", "your course server's courses as usual", "only this device"},
        {"its login failed", true, "tgrcode", "its login failed", "signed in"},  // (a reason given wins)
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        bool got = os_fallback_notice(rows[i].why, rows[i].unsigned_nx, rows[i].courses, "HINT", t, sizeof t);
        CHECK(got && strstr(t, rows[i].has) && !strstr(t, rows[i].hasnt), "notice(\"%s\", %d, %s) = \"%s\": want "
              "\"%s\", not \"%s\"", rows[i].why, rows[i].unsigned_nx, rows[i].courses ? rows[i].courses : "(null)",
              got ? t : "(none)", rows[i].has, rows[i].hasnt);
    }
}

// TGRCode is hidden: none of the page's choices writes it, the page marks none when it is what is used, and nothing
// checks it unless it is the course source in use - but a player who has it keeps it ("Keep what I have")
static void tgrcode_hidden(void) {
    CHECK(OS_PAGE_COUNT == 3 && OS_TGRCODE >= OS_PAGE_COUNT && OS_TGRCODE < OS_COUNT,
          "the page: OCW, Nextendo, own server (%d choices); TGRCode (%d) after them", OS_PAGE_COUNT, OS_TGRCODE);
    for (int c = 0; c < OS_PAGE_COUNT; c++) {
        OsWrite w[OS_MAX_WRITES];
        int n = os_choice_writes((OsChoice)c, w);
        CHECK(n > 0 && !strstr(joined(w, n), "tgrcode"), "page choice %d writes \"%s\": nothing of TGRCode's", c,
              joined(w, n));
    }
    // the page's mark: a choice it shows, else none (the Online tab names TGRCode itself)
    CHECK(os_page_current(OS_TGRCODE) == -1, "TGRCode in use: no page choice marked");
    CHECK(os_page_current(os_current(0, "tgrcode", true, "")) == -1, "courses=tgrcode: no page choice marked");
    CHECK(os_page_current(OS_SERVER) == OS_SERVER && os_page_current(OS_NEXTENDO) == OS_NEXTENDO &&
          os_page_current(-1) == -1, "the page's own choices marked as they are");
    // "Keep what I have": a player from before the page, and one who has TGRCode (chosen on the page earlier that day,
    // or courses=tgrcode written by hand / by the old Mods tab switch)
    CHECK(os_keep_offered(true, NULL, -1), "from before the page: keep");
    CHECK(os_keep_offered(true, "tgrcode", OS_TGRCODE), "online_setup=tgrcode, TGRCode in use: keep");
    CHECK(os_keep_offered(true, "kept", OS_TGRCODE), "kept TGRCode: keep (again)");
    CHECK(!os_keep_offered(true, "nextendo", OS_NEXTENDO), "chose Nextendo: no keep");
    CHECK(!os_keep_offered(true, "later", -1), "a new player after Later: no keep");
    CHECK(!os_keep_offered(false, NULL, -1), "a new player: no keep");
    // Keep for a TGRCode player still writes courses=tgrcode (the old default, courses= unset) or leaves the
    // courses=tgrcode they have; either way TGRCode is what they use after it
    static const struct { int backend; const char *courses; bool set; const char *want; } keep[] = {
        {0, NULL, false, "courses=tgrcode online_setup=kept"},  // the old implicit default
        {0, "tgrcode", true, "online_setup=kept"},              // explicit courses=tgrcode: as it is
    };
    for (size_t i = 0; i < sizeof keep / sizeof *keep; i++) {
        OsWrite w[OS_MAX_WRITES];
        int n = os_keep_writes(keep[i].backend, keep[i].set, "", w);
        CHECK(!strcmp(joined(w, n), keep[i].want), "keep TGRCode (%s): \"%s\", want \"%s\"",
              keep[i].courses ? keep[i].courses : "unset", joined(w, n), keep[i].want);
        const char *courses = keep[i].courses;
        bool set = keep[i].set;
        for (int k = 0; k < n; k++)
            if (!strcmp(w[k].key, "courses")) courses = w[k].val, set = true;
        CHECK(os_current(keep[i].backend, courses, set, "") == OS_TGRCODE &&
                  !strcmp(os_courses(courses, set), "tgrcode"), "keep TGRCode (%s): TGRCode after it",
              keep[i].courses ? keep[i].courses : "unset");
    }
    // the check on TGRCode's archive: only while it is the course source in use
    CHECK(os_probe_tgrcode("tgrcode"), "courses=tgrcode: checked");
    CHECK(!os_probe_tgrcode(os_courses(NULL, false)), "courses= unset (the old default): not checked");
    CHECK(!os_probe_tgrcode("local") && !os_probe_tgrcode("server") && !os_probe_tgrcode(NULL) &&
          !os_probe_tgrcode(""), "other sources: not checked");
}

// OpenCourse World first and pre-selected for a new player (0.7.20, owner 2026-12-08); Nextendo still offered; a
// player with a choice sees theirs picked, one from before the page "Keep what I have"
static void ocw_first(void) {
    CHECK(OS_OCW == 0 && OS_NEXTENDO == 1 && OS_SERVER == 2, "the page's order: OCW %d, Nextendo %d, own server %d",
          OS_OCW, OS_NEXTENDO, OS_SERVER);
    CHECK(os_preselect(false, -1) == OS_OCW, "a new player: OCW pre-selected (got %d)", os_preselect(false, -1));
    CHECK(os_preselect(false, OS_NEXTENDO) == OS_NEXTENDO, "Nextendo in use: Nextendo picked");
    CHECK(os_preselect(false, OS_SERVER) == OS_SERVER, "own server in use: it is picked");
    CHECK(os_preselect(true, -1) == -1 && os_preselect(true, OS_TGRCODE) == -1, "keep offered: Keep picked");
    CHECK(os_preselect(false, OS_TGRCODE) == OS_OCW, "a hidden choice is never picked");
    // the page's own writes for OCW and Nextendo are unchanged by the order (only names reach the ini)
    OsWrite w[OS_MAX_WRITES];
    int n = os_choice_writes(OS_OCW, w);
    CHECK(!strcmp(joined(w, n), "backend=ocw online_setup=ocw"), "OCW writes \"%s\"", joined(w, n));
    n = os_choice_writes(OS_NEXTENDO, w);
    CHECK(!strcmp(joined(w, n), "backend=nextendo course_world=backend online_setup=nextendo"),
          "Nextendo writes \"%s\"", joined(w, n));
}

// The setup screen's card: the choice it opens with is the player's own (a new player: OpenCourse World)
static void card_pick(void) {
    static const struct { bool ini; const char *setup; int current; int want; } rows[] = {
        {false, NULL, -1, OS_OCW},                      // a new player: the recommended one
        {true, "ocw", OS_OCW, OS_OCW},                  // answered: what is in use
        {true, "nextendo", OS_NEXTENDO, OS_NEXTENDO},
        {true, "server", OS_SERVER, OS_SERVER},
        {true, "tgrcode", OS_TGRCODE, OS_CARD_KEEP},    // TGRCode (hidden): none of the choices, kept
        {true, "kept", -1, OS_CARD_KEEP},
        {true, "never", -1, OS_CARD_KEEP},
        {true, "never", OS_OCW, OS_OCW},
        {true, "later", -1, OS_CARD_LATER},             // "Later" on the page: still to decide
        {true, "later", OS_NEXTENDO, OS_CARD_LATER},    // (Nextendo chosen here before its sign-in)
        {true, NULL, -1, OS_CARD_KEEP},                 // a player from before the page: "Keep what I have"
        {true, "", OS_OCW, OS_CARD_KEEP},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        int got = os_card_pick(rows[i].ini, rows[i].setup, rows[i].current);
        CHECK(got == rows[i].want, "os_card_pick(%d, \"%s\", %d) = %d, want %d", rows[i].ini,
              rows[i].setup ? rows[i].setup : "(null)", rows[i].current, got, rows[i].want);
    }
}

// ... and what it writes: what the page would, nothing a returning player didn't change, and never a smm2mods.ini
// that would make a new player look like one from before the page
static void card_writes(void) {
    static const struct {
        int pick, initial;
        bool ini;
        const char *setup;
        bool ready, nx, other;
        const char *want;
    } rows[] = {
        // a new player (no smm2mods.ini), OpenCourse World pre-selected
        {OS_OCW, OS_OCW, false, NULL, true, false, false, "backend=ocw online_setup=ocw"},
        {OS_OCW, OS_OCW, false, NULL, false, false, false, ""},  // no domain / token: the page asks at the start
        {OS_OCW, OS_OCW, false, NULL, false, false, true, "online_setup=later"},  // ... with other settings written
        {OS_NEXTENDO, OS_OCW, false, NULL, true, false, false, "backend=nextendo course_world=backend online_setup=later"},
        {OS_NEXTENDO, OS_OCW, false, NULL, true, true, false,
         "backend=nextendo course_world=backend online_setup=nextendo"},  // (signed in already: nothing to ask)
        {OS_SERVER, OS_OCW, false, NULL, true, false, false, "backend=ours hundred=1 courses=server online_setup=server"},
        {OS_CARD_LATER, OS_OCW, false, NULL, true, false, false, ""},
        {OS_CARD_LATER, OS_OCW, false, NULL, true, false, true, "online_setup=later"},
        // a returning player: unchanged is nothing, whatever it is
        {OS_OCW, OS_OCW, true, "ocw", true, false, true, ""},
        {OS_OCW, OS_OCW, true, "ocw", false, false, true, ""},
        {OS_NEXTENDO, OS_NEXTENDO, true, "nextendo", true, false, true, ""},
        {OS_CARD_LATER, OS_CARD_LATER, true, "later", true, false, true, ""},
        {OS_CARD_KEEP, OS_CARD_KEEP, true, "kept", true, false, true, ""},
        {OS_CARD_KEEP, OS_CARD_KEEP, true, NULL, true, false, true, ""},  // from before the page: nothing, as before
        // ... changed: what the page writes
        {OS_OCW, OS_NEXTENDO, true, "nextendo", true, false, false, "backend=ocw online_setup=ocw"},
        {OS_NEXTENDO, OS_OCW, true, "ocw", true, false, false, "backend=nextendo course_world=backend online_setup=later"},
        {OS_OCW, OS_CARD_LATER, true, "later", true, false, false, "backend=ocw online_setup=ocw"},
        {OS_OCW, OS_CARD_KEEP, true, NULL, true, false, false, "backend=ocw online_setup=ocw"},
        {OS_CARD_LATER, OS_OCW, true, "ocw", true, false, false, "online_setup=later"},  // the page shows again
        {OS_OCW, OS_NEXTENDO, true, "nextendo", false, false, false, "online_setup=later"},  // OCW without its token
        {OS_CARD_LATER, OS_CARD_KEEP, true, NULL, true, false, true, ""},  // from before the page: keeps "Keep"
        {OS_OCW, OS_CARD_KEEP, true, NULL, false, false, true, ""},
        {OS_OCW, OS_CARD_LATER, true, "later", false, false, true, ""},   // still "later"
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        OsWrite w[OS_MAX_WRITES];
        int n = os_card_writes(rows[i].pick, rows[i].initial, rows[i].ini, rows[i].setup, rows[i].ready, rows[i].nx,
                               rows[i].other, w);
        CHECK(!strcmp(joined(w, n), rows[i].want), "row %zu: os_card_writes(%d, %d, ini %d, \"%s\", ready %d, nx %d, "
              "other %d) writes \"%s\", want \"%s\"", i, rows[i].pick, rows[i].initial, rows[i].ini,
              rows[i].setup ? rows[i].setup : "(null)", rows[i].ready, rows[i].nx, rows[i].other, joined(w, n),
              rows[i].want);
        // what is written never shows the page to a player who answered on the card, and never shows "Keep what I
        // have" to a new one
        const char *setup = rows[i].setup;
        for (int k = 0; k < n; k++)
            if (!strcmp(w[k].key, "online_setup")) setup = w[k].val;
        bool ini = rows[i].ini || n > 0 || rows[i].other;
        if (!rows[i].ini) CHECK(!os_existing_player(ini, setup), "row %zu: a new player taken for an old one", i);
        bool chose = rows[i].pick >= 0 && n > 0 && rows[i].pick != OS_NEXTENDO && (rows[i].pick != OS_OCW || rows[i].ready);
        if (chose) CHECK(!os_page_due(setup, false, false, NULL), "row %zu: the page shows after a choice", i);
    }
}

static const struct { const char *name; void (*fn)(void); } cases[] = {
    {"courses_default", courses_default}, {"page_due", page_due},         {"existing_player", existing_player},
    {"choice_writes", choice_writes},     {"keep_writes", keep_writes},   {"later_writes", later_writes},
    {"current", current},                 {"fallback_notice", fallback_notice}, {"tgrcode_hidden", tgrcode_hidden},
    {"ocw_first", ocw_first},          {"card_pick", card_pick},       {"card_writes", card_writes},
};

int main(int argc, char **argv) {
    int bad = 0;
    for (size_t k = 0; k < sizeof cases / sizeof *cases; k++) {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; i++) wanted |= !strcmp(argv[i], cases[k].name);
        if (!wanted) continue;
        int before = failures;
        cases[k].fn();
        printf("%s %s\n", failures == before ? "ok  " : "FAIL", cases[k].name);
        bad += failures != before;
    }
    if (bad) { printf("FAILURES\n"); return 1; }
    printf("ALL PASS\n");
    return 0;
}
