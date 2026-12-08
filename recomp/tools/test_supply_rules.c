// Tests for games/smm2/mods/supply_rules.c: the course supply's pure rules on the mod's side (0.7.20,
// recomp/docs/course-supply.md). `make test-supply-rules`.
// Usage: test_supply_rules [--todo] [case...]   (no case: all of them but the "todo" ones, which --todo adds: WP7's
// until supply_rules.c does them: WP1's harvest)
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "../games/smm2/mods/supply_rules.h"

static int failures;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) { printf("  %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; }     \
    } while (0)
#define CHECK_STR(got, want, what) CHECK(!strcmp((got), (want)), "%s = \"%s\", want \"%s\"", (what), (got), (want))

// the sizes offered (OWNER_DECISIONS 2: by number of courses; 10,000 suggested)
static void size_table(void) {
    static const unsigned want[SR_PACK_SIZES] = {0, 1000, 5000, 10000, 25000, 50000};
    for (int i = 0; i < SR_PACK_SIZES; i++)
        CHECK(sr_pack_sizes[i] == want[i], "sr_pack_sizes[%d] = %u, want %u", i, sr_pack_sizes[i], want[i]);
    CHECK(sr_pack_sizes[SR_PACK_SUGGESTED] == 10000, "suggested %u, want 10000", sr_pack_sizes[SR_PACK_SUGGESTED]);
}

// course_pack= <-> the ring
static void size_ini(void) {
    static const struct { const char *ini; int want; } rows[] = {
        {NULL, 0}, {"", 0}, {"none", 0}, {"0", 0}, {"bogus", 0}, {"1000", 1}, {"500", 1}, {"5000", 2},
        {"10000", 3}, {"12000", 3}, {"25000", 4}, {"50000", 5}, {"99999", 5},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        int got = sr_pack_size_index(rows[i].ini);
        CHECK(got == rows[i].want, "sr_pack_size_index(\"%s\") = %d, want %d", rows[i].ini ? rows[i].ini : "NULL", got,
              rows[i].want);
    }
    CHECK_STR(sr_pack_size_value(0), "none", "sr_pack_size_value(0)");
    CHECK_STR(sr_pack_size_value(3), "10000", "sr_pack_size_value(3)");
    CHECK_STR(sr_pack_size_value(5), "50000", "sr_pack_size_value(5)");
    CHECK_STR(sr_pack_size_value(-1), "none", "sr_pack_size_value(-1)");
    CHECK_STR(sr_pack_size_value(9), "none", "sr_pack_size_value(9)");
}

// the ring's names: courses and the approximate MB (decimal MB, rounded, at least 1)
static void size_labels(void) {
    char out[64];
    static const struct { int index; unsigned bpc; const char *want; } rows[] = {
        {0, 0, "None"},
        {1, 0, "1,000 courses (about 5 MB)"},
        {3, 0, "10,000 courses (about 51 MB)"},     // the estimate, 5,100 bytes a course
        {3, 3100, "10,000 courses (about 31 MB)"},  // measured
        {5, 3100, "50,000 courses (about 155 MB)"},
        {1, 400, "1,000 courses (about 1 MB)"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        sr_pack_size_label(rows[i].index, rows[i].bpc, out, sizeof out);
        CHECK(!strcmp(out, rows[i].want), "sr_pack_size_label(%d, %u) = \"%s\", want \"%s\"", rows[i].index,
              rows[i].bpc, out, rows[i].want);
    }
}

// course_pack_use=: When needed / Never only
static void use_ini(void) {
    CHECK(sr_pack_use(NULL) == 0, "sr_pack_use(NULL) != 0");
    CHECK(sr_pack_use("fallback") == 0, "sr_pack_use(fallback) != 0");
    CHECK(sr_pack_use("never") == 1, "sr_pack_use(never) != 1");
    CHECK(sr_pack_use("always") == 0, "sr_pack_use(always) != 0 (there is no Always)");
    CHECK_STR(sr_pack_use_value(0), "fallback", "sr_pack_use_value(0)");
    CHECK_STR(sr_pack_use_value(1), "never", "sr_pack_use_value(1)");
}

// the COURSE PACK row
static void status_texts(void) {
    char out[96];
    static const struct { int state; unsigned have, want; uint64_t bytes; const char *error, *want_text; } rows[] = {
        {EMBED_PACK_NONE, 0, 0, 0, "", "None"},
        {EMBED_PACK_PLANNED, 0, 10000, 0, "", "Not downloaded yet"},
        {EMBED_PACK_DOWNLOADING, 4200, 10000, 12000000, "", "Downloading 42%"},
        {EMBED_PACK_PAUSED, 4200, 10000, 12000000, "", "Paused at 42%"},
        {EMBED_PACK_READY, 10000, 10000, 29400000, "", "Ready, 10,000 courses, 29 MB"},
        {EMBED_PACK_ERROR, 4200, 10000, 0, "Not enough free space.", "Stopped: Not enough free space."},
        {EMBED_PACK_MISSING, 0, 10000, 0, "", "Not there any more"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        sr_pack_status_text(rows[i].state, rows[i].have, rows[i].want, rows[i].bytes, rows[i].error, out, sizeof out);
        CHECK(!strcmp(out, rows[i].want_text), "sr_pack_status_text(state %d) = \"%s\", want \"%s\"", rows[i].state,
              out, rows[i].want_text);
    }
    CHECK(sr_pack_percent(0, 0) == 0, "percent(0, 0)");
    CHECK(sr_pack_percent(4200, 10000) == 42, "percent(4200, 10000) = %d", sr_pack_percent(4200, 10000));
    CHECK(sr_pack_percent(10000, 10000) == 100, "percent(10000, 10000)");
    CHECK(sr_pack_percent(12000, 10000) == 100, "percent(12000, 10000) (a shrink under way)");
}

// free space before a download: the rest of the pack plus 50 MB
static void space(void) {
    uint64_t need = 1;
    CHECK(sr_pack_space_ok(10000, 0, 0, 150000000, &need), "10,000 with 150 MB free: want ok");
    CHECK(need == 101000000, "need = %llu, want 101000000 (51 MB + 50 MB)", (unsigned long long)need);
    CHECK(!sr_pack_space_ok(10000, 0, 0, 50000000, &need), "10,000 with 50 MB free: want not ok");
    CHECK(sr_pack_space_ok(10000, 0, 0, 0, &need), "free not known: ok");
    CHECK(sr_pack_space_ok(10000, 10000, 0, 1, &need) && need == 0, "nothing to fetch: ok, need 0");
    CHECK(sr_pack_space_ok(5000, 10000, 0, 1, &need) && need == 0, "a shrink: ok, need 0");
    char out[160];
    sr_refused_status("Ready, 10,000 courses, 29 MB", 25000, out, sizeof out);
    CHECK(!strcmp(out, "Ready, 10,000 courses, 29 MB. No room for 25,000"), "refused: \"%s\"", out);
}

// the CHALLENGE COURSES row
static void supply_texts(void) {
    char out[96];
    static const struct { const char *feed; int st; unsigned ready, pack; const char *want; } rows[] = {
        {"ocw:https://opencourse.world", EMBED_FEED_OK, 37, 120, "OpenCourse World: 37 ready"},
        {"nextendo", EMBED_FEED_PUSH, 12, 0, "Nextendo: 12 ready"},
        {"", EMBED_FEED_NONE, 5, 0, "This device: 5 ready"},
        {"", EMBED_FEED_NONE, 0, 300, "Course pack: 300 ready"},
        {"", EMBED_FEED_NONE, 0, 0, "No courses yet"},
        {"ocw:https://opencourse.world", EMBED_FEED_DOWN, 0, 120, "Not answering: course pack"},
        {"ocw:https://opencourse.world", EMBED_FEED_DOWN, 0, 0, "Not answering"},
        {"tgrcode", EMBED_FEED_SLOW, 3, 0, "TGRCode (slow): 3 ready"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        sr_supply_text(rows[i].feed, rows[i].st, rows[i].ready, rows[i].pack, out, sizeof out);
        CHECK(!strcmp(out, rows[i].want), "sr_supply_text(\"%s\", %d, %u, %u) = \"%s\", want \"%s\"", rows[i].feed,
              rows[i].st, rows[i].ready, rows[i].pack, out, rows[i].want);
    }
}

// a notice at most once every 5 minutes
static void notices(void) {
    uint64_t last = 0;
    CHECK(sr_notice_due(1000, &last) && last == 1000, "first: due");
    CHECK(!sr_notice_due(1100, &last) && last == 1000, "100 s later: not due");
    CHECK(sr_notice_due(1300, &last) && last == 1300, "300 s later: due");
}

// the notices' words, and the space sentence
static void notice_texts(void) {
    char out[200];
    sr_down_notice("ocw:https://opencourse.world", true, out, sizeof out);
    CHECK_STR(out, "OpenCourse World isn't answering, so 100 Mario plays courses from your course pack.", "down, pack");
    sr_down_notice("nextendo", false, out, sizeof out);
    CHECK_STR(out, "Nextendo isn't answering, so 100 Mario plays the courses already on this device.", "down, no pack");
    sr_ready_notice(10000, 29400000, out, sizeof out);
    CHECK_STR(out, "Course pack ready: 10,000 courses (29 MB).", "ready");
    sr_space_text(79000000, 50400000, out, sizeof out);
    CHECK_STR(out, "Not enough free space (needs 79 MB, 50 MB free).", "space");
    CHECK_STR(sr_feed_name(NULL), "This device", "feed NULL");
    CHECK_STR(sr_feed_name("ocw:https://a.b@1.2.3.4"), "OpenCourse World", "feed ocw with ip");
    CHECK_STR(sr_feed_name("tgrcode"), "TGRCode", "feed tgrcode");
    // (the ring's names keep the commas past 10,000)
    sr_pack_size_label(4, 0, out, sizeof out);
    CHECK_STR(out, "25,000 courses (about 128 MB)", "label 25,000");
}

// "Challenge Modes now has SMM1's 100 Mario Challenge too.": once, in split mode, never for ruleset=smm2 (the
// migration: players who turned 100 Mario off keep it off and hear nothing of it)
static void split_notice(void) {
    CHECK(sr_split_notice_due(2, "hundred", NULL), "split, 100 Mario on, not shown: due");
    CHECK(sr_split_notice_due(2, "hundred", ""), "split, split_notice= empty: due");
    CHECK(!sr_split_notice_due(2, "hundred", "shown"), "shown once: not again");
    CHECK(!sr_split_notice_due(2, "smm2", NULL), "ruleset=smm2: never");
    CHECK(!sr_split_notice_due(1, "hundred", NULL), "the mod's whole path (ours, hybrid): 100 Mario was there");
    CHECK(!sr_split_notice_due(0, "hundred", NULL), "challenge=service: no 100 Mario");
}

// harvest only in split mode on Nextendo / OCW
static void harvest(void) {
    HyMode part = {0, 0, 0, 1}, hybrid = {1, 0, 1, 0}, ours = {1, 1, 0, 0}, none = {0, 0, 0, 0};
    CHECK(sr_harvest(2, part), "nextendo split: harvest");
    CHECK(sr_harvest(3, part), "ocw split: harvest");
    CHECK(!sr_harvest(2, hybrid), "nextendo hybrid: no (the hub dealt them)");
    CHECK(!sr_harvest(0, ours), "ours: no");
    CHECK(!sr_harvest(3, none), "ocw with challenge=service: no");
    CHECK(!sr_harvest(1, part), "local-nex split (tests): no");
    CHECK(!sr_harvest(7, part), "an unknown backend: no");
    CHECK(!sr_harvest(3, (HyMode){1, 0, 0, 1}), "part with world (never made by hy_mode_split): no");
}

static const struct { const char *name; void (*fn)(void); bool todo; } cases[] = {
    {"size_table", size_table, false},
    {"size_ini", size_ini, false},
    {"size_labels", size_labels, false},
    {"use_ini", use_ini, false},
    {"status_texts", status_texts, false},
    {"space", space, false},
    {"supply_texts", supply_texts, false},
    {"notices", notices, false},
    {"notice_texts", notice_texts, false},
    {"split_notice", split_notice, false},
    {"harvest", harvest, false},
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
