// Unit tests for where the Mystery Mushroom costumes apply (games/smm2/mods/costume_rules.h): Story Mode's jobs (both
// play subs) keep the Big Mushroom whatever the setting (#160); Course World, My Courses, test play, Endless / 100
// Mario, Super Worlds and events still get the Mystery Mushroom.
// usage: make test-costume-rules
#include <stdio.h>

#include "../games/smm2/mods/costume_rules.h"

static int failures;
#define CHECK(cond)                                                                                                   \
    do { if (!(cond)) { printf("FAIL: %s (line %d)\n", #cond, __LINE__); failures++; } } while (0)

// a Big Mushroom (form 6, the default item) taken by small Mario in an SMB1 course of this play info, the mod on
static bool big_dresses(uint32_t mode, uint32_t sub) {
    return costume_pickup_dresses(true, true, true, costume_story_play(mode, sub), 0, 6, 6);
}

int main(void) {
    // Story Mode: a job, and a job retried more than twice (the assist parts)
    CHECK(costume_story_play(2, 0x10));
    CHECK(costume_story_play(2, 0x11));
    CHECK(!big_dresses(2, 0x10));
    CHECK(!big_dresses(2, 0x11));
    // ... with costume_item=super too: the Super Mushroom stays the Super Mushroom
    CHECK(!costume_pickup_dresses(true, true, true, costume_story_play(2, 0x10), 0, 1, 1));

    // everything else is as before
    CHECK(big_dresses(2, 0x7));   // My Courses
    CHECK(big_dresses(2, 0x8));   // a downloaded course
    CHECK(big_dresses(2, 0x9));   // Course World
    CHECK(big_dresses(2, 0xa));   // clear checks
    CHECK(big_dresses(2, 0xb));
    CHECK(big_dresses(2, 0xf));   // Endless / 100 Mario
    CHECK(big_dresses(2, 0x14));  // event courses
    for (uint32_t sub = 0x15; sub <= 0x19; sub++) CHECK(big_dresses(2, sub));  // Super Worlds
    CHECK(big_dresses(1, 0x5));   // the Course Maker's test play
    CHECK(big_dresses(1, 0x6));   // the title's course
    CHECK(!costume_story_play(1, 0x10));  // (sub 0x10 outside course play is not Story Mode)
    CHECK(!costume_story_play(0, 0x11));

    // the rest of the pickup rule, unchanged
    CHECK(costume_pickup_dresses(true, true, true, false, 1, 6, 6));   // Super Mario
    CHECK(costume_pickup_dresses(true, true, true, false, 2, 6, 6));   // Fire Mario
    CHECK(!costume_pickup_dresses(true, true, true, false, 3, 6, 6));  // another power-up form
    CHECK(!costume_pickup_dresses(true, true, true, false, 0, 1, 6));  // a Super Mushroom with the Big as the item
    CHECK(!costume_pickup_dresses(false, true, true, false, 0, 6, 6)); // the mod off
    CHECK(!costume_pickup_dresses(true, false, true, false, 0, 6, 6)); // no costume model loaded
    CHECK(!costume_pickup_dresses(true, true, false, false, 0, 6, 6)); // not SMB1

    if (failures) {
        printf("test_costume_rules: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_costume_rules: all passed\n");
    return 0;
}
