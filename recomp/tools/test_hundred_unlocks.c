// Unit tests for the 100 Mario difficulties that are open (games/smm2/mods/hundred_unlocks.h): Easy and Normal always,
// Expert after a completed Normal run, Super Expert after a completed Expert run, a completed harder run opening the
// ones under it, and no locks at all where SMM1's rule doesn't apply (SMM2's screens or rules, the unlock-all switch).
// usage: make test-hundred-unlocks
#include <stdio.h>

#include "../games/smm2/mods/hundred_unlocks.h"

static int failures;
#define CHECK(cond)                                                                                                   \
    do { if (!(cond)) { printf("FAIL: %s (line %d)\n", #cond, __LINE__); failures++; } } while (0)

// the open difficulties as a string, "EN.." = Easy and Normal open
static const char *open_tabs(uint32_t e, uint32_t n, uint32_t x, uint32_t s, bool locks) {
    static char out[5];
    const uint32_t won[4] = {e, n, x, s};
    for (int d = 0; d < 4; d++) out[d] = hundred_difficulty_open(d, won, locks) ? "ENXS"[d] : '.';
    out[4] = 0;
    return out;
}
static int same(const char *a, const char *b) {
    for (; *a && *a == *b; a++, b++) {}
    return *a == *b;
}

int main(void) {
    // SMM1's rule
    CHECK(same(open_tabs(0, 0, 0, 0, true), "EN.."));
    CHECK(same(open_tabs(3, 0, 0, 0, true), "EN.."));  // (Easy runs open nothing)
    CHECK(same(open_tabs(0, 1, 0, 0, true), "ENX."));
    CHECK(same(open_tabs(0, 1, 1, 0, true), "ENXS"));
    CHECK(same(open_tabs(0, 0, 2, 0, true), "ENXS"));  // (an Expert run won with everything open: Expert stays open)
    CHECK(same(open_tabs(0, 0, 0, 1, true), "ENXS"));
    // the open ones are always the first two, three or four
    for (uint32_t m = 0; m < 16; m++) {
        const char *t = open_tabs(m & 1, m >> 1 & 1, m >> 2 & 1, m >> 3 & 1, true);
        CHECK(same(t, "EN..") || same(t, "ENX.") || same(t, "ENXS"));
    }
    // no locks: SMM2's screens (no SMM1 dump), SMM2's rules or RECOMP_MOD_UNLOCK_ALL
    CHECK(same(open_tabs(0, 0, 0, 0, false), "ENXS"));
    // out of range
    const uint32_t none[4] = {0, 0, 0, 0};
    CHECK(!hundred_difficulty_open(-1, none, false));
    CHECK(!hundred_difficulty_open(4, none, false));
    if (failures) return 1;
    printf("test_hundred_unlocks: all passed\n");
    return 0;
}
