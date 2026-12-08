// Tests for games/smm2/mods/hybrid.c: which parts of Course World the mod answers for each online backend. Run by
// tools/test_hybrid.sh.
// Usage: test_hybrid [--todo] [case...]   (no case: all of them but the "todo" ones, which --todo adds; none now)
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../games/smm2/mods/hybrid.h"

static int failures;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) { printf("  %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; }     \
    } while (0)

// (backend, hundred, course_world, courses_set) -> {world, login, hybrid}
static void mode_table(void) {
    static const struct { int backend; bool hundred; const char *cw; bool set; HyMode want; } rows[] = {
        {0, false, "", false, {0, 0, 0}},
        {0, true, "", false, {1, 1, 0}},
        {0, true, "backend", false, {1, 1, 0}},
        {0, true, "", true, {1, 1, 0}},
        {1, true, "", false, {0, 0, 0}},
        {1, true, "", true, {0, 0, 0}},        // local-nex: courses= alone doesn't make it hybrid (tests ask for it)
        {1, false, "mod", false, {1, 0, 1}},
        // nextendo (2026-12-08): Course World is Nextendo's unless a course source of the mod's is set
        {2, false, "", false, {0, 0, 0}},      // a new player's Nextendo: Course World from Nextendo, not TGRCode
        {2, true, "", false, {0, 0, 0}},       // ... whatever hundred= says
        {2, false, "", true, {1, 0, 1}},       // courses= set (#124's courses=tgrcode): hybrid, as before
        {2, true, "mod", false, {1, 0, 1}},
        {2, true, "mod", true, {1, 0, 1}},
        {2, true, "backend", false, {0, 0, 0}},
        {2, true, "backend", true, {0, 0, 0}},  // course_world=backend wins over courses=
        {2, true, "bogus", false, {0, 0, 0}},  // (an unknown value counts as unset)
        {2, true, "bogus", true, {1, 0, 1}},
        {3, false, "", false, {0, 0, 0}},      // ocw: OCW answers all of Course World, the mod none
        {3, true, "", true, {0, 0, 0}},        // ... whatever hundred= and courses= say
        {3, true, "mod", true, {0, 0, 0}},     // ... and course_world= cannot ask the mod back in
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        HyMode m = hy_mode(rows[i].backend, rows[i].hundred, rows[i].cw, rows[i].set);
        CHECK(m.world == rows[i].want.world && m.login == rows[i].want.login && m.hybrid == rows[i].want.hybrid,
              "hy_mode(%d, %d, \"%s\", %d) = {%d,%d,%d}, want {%d,%d,%d}", rows[i].backend, rows[i].hundred,
              rows[i].cw, rows[i].set, m.world, m.login, m.hybrid, rows[i].want.world, rows[i].want.login,
              rows[i].want.hybrid);
    }
}

// a NULL course_world counts as unset; an unknown backend number answers nothing
static void mode_edges(void) {
    HyMode m = hy_mode(2, false, NULL, false);
    CHECK(!m.world && !m.login && !m.hybrid, "hy_mode(2, 0, NULL, 0) = {%d,%d,%d}, want {0,0,0}", m.world, m.login,
          m.hybrid);
    m = hy_mode(2, false, NULL, true);
    CHECK(m.world && !m.login && m.hybrid, "hy_mode(2, 0, NULL, 1) = {%d,%d,%d}, want {1,0,1}", m.world, m.login,
          m.hybrid);
    m = hy_mode(0, true, NULL, false);
    CHECK(m.world && m.login && !m.hybrid, "hy_mode(0, 1, NULL, 0) = {%d,%d,%d}, want {1,1,0}", m.world, m.login,
          m.hybrid);
    m = hy_mode(1, true, "MOD", false);
    CHECK(!m.world && !m.login && !m.hybrid, "hy_mode(1, 1, \"MOD\", 0) = {%d,%d,%d}, want {0,0,0}", m.world,
          m.login, m.hybrid);
    m = hy_mode(7, true, "mod", true);
    CHECK(!m.world && !m.login && !m.hybrid, "hy_mode(7, 1, \"mod\", 1) = {%d,%d,%d}, want {0,0,0}", m.world,
          m.login, m.hybrid);
}

// ---- split routing (0.7.20, recomp/docs/course-supply.md "I1")

// (backend, hundred, course_world, courses_set, challenge=service) -> {world, login, hybrid, part}
static void split_table(void) {
    static const struct { int backend; bool hundred; const char *cw; bool set, svc; HyMode want; } rows[] = {
        {0, true, "", false, false, {1, 1, 0, 0}},       // ours: as before (the mod's whole path)
        {0, false, "", false, false, {0, 0, 0, 0}},
        {2, true, "backend", false, false, {0, 0, 0, 1}},  // Nextendo's Course World: split, 100 Mario the mod's
        {2, false, "", false, false, {0, 0, 0, 1}},      // ... whatever hundred= says, course_world= unset too
        {2, true, "", true, false, {1, 0, 1, 0}},        // courses= set: hybrid as before, no split
        {2, true, "mod", false, false, {1, 0, 1, 0}},
        {2, true, "backend", true, false, {0, 0, 0, 1}},  // course_world=backend wins over courses=
        {2, true, "backend", false, true, {0, 0, 0, 0}},  // challenge=service: Challenge Modes all Nextendo's
        {3, true, "", false, false, {0, 0, 0, 1}},       // ocw: split
        {3, true, "mod", true, false, {0, 0, 0, 1}},     // ... course_world= / courses= can't ask the mod back in
        {3, true, "", false, true, {0, 0, 0, 0}},        // ... challenge=service: all OCW's, as before 0.7.20
        {1, true, "backend", false, false, {0, 0, 0, 1}},  // local-nex + course_world=backend: split (the leak test)
        {1, true, "", false, false, {0, 0, 0, 0}},       // local-nex unset: as before
        {1, true, "mod", false, false, {1, 0, 1, 0}},
        {7, true, "backend", false, false, {0, 0, 0, 0}},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        HyMode m = hy_mode_split(rows[i].backend, rows[i].hundred, rows[i].cw, rows[i].set, rows[i].svc);
        HyMode w = rows[i].want;
        CHECK(m.world == w.world && m.login == w.login && m.hybrid == w.hybrid && m.part == w.part,
              "hy_mode_split(%d, %d, \"%s\", %d, %d) = {%d,%d,%d,%d}, want {%d,%d,%d,%d}", rows[i].backend,
              rows[i].hundred, rows[i].cw, rows[i].set, rows[i].svc, m.world, m.login, m.hybrid, m.part, w.world,
              w.login, w.hybrid, w.part);
    }
}

// who answers each kind of request (the leak list)
static void mod_answers(void) {
    HyMode world = {1, 0, 1, 0}, part = {0, 0, 0, 1}, none = {0, 0, 0, 0};
    static const struct { int mode; HyKind k; bool hp, mc, want; } rows[] = {
        {0, HY_RUN, false, false, true},  {0, HY_COURSE, false, false, true}, {0, HY_WORLD, false, false, true},
        {1, HY_RUN, true, false, true},   // in 100 Mario: every run request is the mod's (no 109-116 to the service)
        {1, HY_RUN, false, false, false},  // in SMM2's Endless: the service's own
        {1, HY_COURSE, true, true, true},  // a hub course in 100 Mario: the mod's (no 70, 142, rating, play result)
        {1, HY_COURSE, true, false, false},  // a course the hub didn't deal: the service's
        {1, HY_COURSE, false, true, false},  // SMM2's Endless with an id the hub also dealt: the service's
        {1, HY_WORLD, true, true, false},  // Course World, app config, own record: the service's, unmerged
        {2, HY_RUN, true, true, false},   {2, HY_COURSE, true, true, false}, {2, HY_WORLD, true, true, false},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        HyMode m = rows[i].mode == 0 ? world : rows[i].mode == 1 ? part : none;
        bool got = hy_mod_answers(m, rows[i].k, rows[i].hp, rows[i].mc);
        CHECK(got == rows[i].want, "hy_mod_answers(mode %d, kind %d, hundred_part %d, mod_course %d) = %d, want %d",
              rows[i].mode, rows[i].k, rows[i].hp, rows[i].mc, got, rows[i].want);
    }
}

// the built-in server's feed per setting
static void feeds(void) {
    char out[96];
    static const struct { int backend; HyMode m; const char *courses, *ocw, *want; } rows[] = {
        {0, {1, 1, 0, 0}, "tgrcode", "", "tgrcode"},
        {0, {1, 1, 0, 0}, "local", "", ""},
        {0, {1, 1, 0, 0}, "server", "", NULL},             // the player's own server: no hub
        {2, {0, 0, 0, 1}, "local", "", "nextendo"},        // split on Nextendo: push only
        {2, {1, 0, 1, 0}, "tgrcode", "", "tgrcode"},       // hybrid: its courses= as before
        {2, {1, 0, 1, 0}, "server", "", NULL},
        {3, {0, 0, 0, 1}, "local", "https://opencourse.world", "ocw:https://opencourse.world"},
        {3, {0, 0, 0, 1}, "local", "https://opencourse.world@203.0.113.7", "ocw:https://opencourse.world@203.0.113.7"},
        {3, {0, 0, 0, 1}, "local", "", ""},                // no OCW domain known: the hub with the pack only
        {3, {0, 0, 0, 0}, "local", "https://opencourse.world", NULL},  // challenge=service: no hub
        {1, {0, 0, 0, 1}, "local", "", ""},                // local-nex split (tests): no feed
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        memset(out, 'x', sizeof out);
        const char *got = hy_feed(rows[i].backend, rows[i].m, rows[i].courses, rows[i].ocw, out, sizeof out);
        bool ok = rows[i].want ? got && !strcmp(got, rows[i].want) : !got;
        CHECK(ok, "hy_feed(%d, part %d, \"%s\", \"%s\") = %s, want %s", rows[i].backend, rows[i].m.part,
              rows[i].courses, rows[i].ocw, got ? got : "NULL", rows[i].want ? rows[i].want : "NULL");
    }
}

// every combination: part never comes with world, login or hybrid (the service logs in, the mod answers no Course
// World), challenge=service never gives part, and without part hy_mode_split is hy_mode
static void split_exclusive(void) {
    static const char *const cws[] = {"", "mod", "backend", "bogus", NULL};
    for (int b = -1; b <= 4; b++)
        for (int h = 0; h < 2; h++)
            for (int k = 0; k < 5; k++)
                for (int set = 0; set < 2; set++)
                    for (int svc = 0; svc < 2; svc++) {
                        HyMode m = hy_mode_split(b, h, cws[k], set, svc), o = hy_mode(b, h, cws[k], set);
                        CHECK(!m.part || (!m.world && !m.login && !m.hybrid), "part with world/login/hybrid: %d %d %s %d %d",
                              b, h, cws[k] ? cws[k] : "NULL", set, svc);
                        CHECK(!(svc && m.part), "challenge=service gave part: %d %d %s %d", b, h, cws[k] ? cws[k] : "NULL",
                              set);
                        CHECK(m.world == o.world && m.login == o.login && m.hybrid == o.hybrid,
                              "hy_mode_split differs from hy_mode: %d %d %s %d %d", b, h, cws[k] ? cws[k] : "NULL", set,
                              svc);
                    }
}

// NULL strings count as unset / unknown: courses NULL is "", an OCW base NULL is none known
static void feed_edges(void) {
    char out[8];
    const char *got = hy_feed(3, (HyMode){0, 0, 0, 1}, NULL, NULL, out, sizeof out);
    CHECK(got && !strcmp(got, ""), "hy_feed(3, part, NULL, NULL) = %s, want \"\"", got ? got : "NULL");
    got = hy_feed(0, (HyMode){1, 1, 0, 0}, NULL, NULL, out, sizeof out);
    CHECK(!got, "hy_feed(0, world, NULL courses) = %s, want NULL (no courses= resolved: no hub)", got ? got : "NULL");
    got = hy_feed(3, (HyMode){0, 0, 0, 1}, NULL, "https://a-very-long-domain.example", out, sizeof out);
    CHECK(got && strlen(got) < sizeof out, "hy_feed: a feed longer than out must be cut, got %s", got ? got : "NULL");
}

// ruleset=smm2 (100 Mario off on the Mods tab): no part, so the mod answers nothing in split mode (no status of its
// own, no hub, no harvest); the rest of the mode is untouched
static void ruleset(void) {
    for (int b = 0; b <= 3; b++)
        for (int svc = 0; svc < 2; svc++) {
            HyMode m = hy_mode_split(b, true, b == 1 ? "backend" : "", false, svc);
            HyMode off = hy_mode_ruleset(m, false), on = hy_mode_ruleset(m, true);
            CHECK(!off.part, "ruleset smm2 kept part (backend %d, challenge=service %d)", b, svc);
            CHECK(on.part == m.part, "ruleset hundred changed part (backend %d)", b);
            CHECK(off.world == m.world && off.login == m.login && off.hybrid == m.hybrid,
                  "ruleset smm2 changed world/login/hybrid (backend %d)", b);
            // (with no part, no request is the mod's in split mode)
            CHECK(!hy_mod_answers(off, HY_RUN, true, true) || off.world, "ruleset smm2: a run request is the mod's");
        }
    // (ours: the mod's whole path, as before - the ruleset is 100 Mario's rules there, not routing)
    HyMode ours = hy_mode_ruleset(hy_mode(0, true, "", false), false);
    CHECK(ours.world && ours.login, "ruleset smm2 changed ours' world path");
}

// the 100 Mario part needs both its mode and the player inside Challenge Modes: in Course World after a 100 Mario
// visit (mode still 100 Mario) a course the hub dealt is the service's (no Course World play result, like, comments
// or download from the hub)
static void hundred_part(void) {
    HyMode part = {0, 0, 0, 1};
    CHECK(hy_hundred_part(true, true), "100 Mario mode inside Challenge Modes: not the part");
    CHECK(!hy_hundred_part(true, false), "100 Mario mode in Course World: the part");
    CHECK(!hy_hundred_part(false, true), "SMM2's Endless: the part");
    CHECK(!hy_hundred_part(false, false), "SMM2's mode in Course World: the part");
    CHECK(!hy_mod_answers(part, HY_COURSE, hy_hundred_part(true, false), true),
          "a hub course opened from Course World after a 100 Mario visit is the mod's");
    CHECK(hy_mod_answers(part, HY_COURSE, hy_hundred_part(true, true), true), "a hub course in a 100 Mario run isn't");
}

// a failed read of the service's own Endless (108, 115) in split mode: passed through in SMM2's part (else "no run"
// offers New Game, whose Init resets the real run on the service); ignored in 100 Mario, and then a New Game in SMM2's
// part is refused until a read succeeds
static void native_reads(void) {
    HyMode part = {0, 0, 0, 1}, world = {1, 1, 0, 0}, none = {0, 0, 0, 0};
    CHECK(hy_native_read_fails(part, false), "split, SMM2's part: a failed read was ignored");
    CHECK(!hy_native_read_fails(part, true), "split, 100 Mario: a failed read failed the request");
    CHECK(!hy_native_read_fails(world, false) && !hy_native_read_fails(none, false), "not split: the rule applied");
    CHECK(hy_init_blocked(part, false, true), "SMM2's part, runs unknown: New Game went to the service");
    CHECK(!hy_init_blocked(part, false, false), "SMM2's part, runs read: New Game refused");
    CHECK(!hy_init_blocked(part, true, true), "100 Mario: New Game (the hub's) refused");
    CHECK(!hy_init_blocked(world, false, true) && !hy_init_blocked(none, false, true), "not split: New Game refused");
}

static const struct { const char *name; void (*fn)(void); bool todo; } cases[] = {
    {"mode_table", mode_table, false},
    {"mode_edges", mode_edges, false},
    {"split_table", split_table, false},
    {"mod_answers", mod_answers, false},
    {"feeds", feeds, false},
    {"split_exclusive", split_exclusive, false},
    {"feed_edges", feed_edges, false},
    {"ruleset", ruleset, false},
    {"hundred_part", hundred_part, false},
    {"native_reads", native_reads, false},
};

int main(int argc, char **argv) {
    int bad = 0;
    bool todo = false, named = false;
    for (int i = 1; i < argc; i++) todo |= !strcmp(argv[i], "--todo"), named |= strcmp(argv[i], "--todo") != 0;
    for (size_t k = 0; k < sizeof cases / sizeof *cases; k++) {
        bool wanted = !named && (!cases[k].todo || todo);
        for (int i = 1; i < argc; i++) wanted |= !strcmp(argv[i], cases[k].name);
        if (!wanted) {
            if (cases[k].todo && !named) printf("todo %s (--todo runs it)\n", cases[k].name);
            continue;
        }
        int before = failures;
        cases[k].fn();
        printf("%s %s\n", failures == before ? "ok  " : "FAIL", cases[k].name);
        bad += failures != before;
    }
    if (bad) { printf("FAILURES\n"); return 1; }
    printf("ALL PASS\n");
    return 0;
}
