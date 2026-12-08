// Tests for games/smm2/mods/hybrid.c: which parts of Course World the mod answers for each online backend. Run by
// tools/test_hybrid.sh.
// Usage: test_hybrid [case...]   (no case: all of them)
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

static const struct { const char *name; void (*fn)(void); } cases[] = {
    {"mode_table", mode_table},
    {"mode_edges", mode_edges},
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
