// Unit tests for the Endless menu's history rings across a Challenge Modes switch (games/smm2/mods/endless_history.h):
// the menu's Continue rule, and the rings following the mode, so that switching from SMM2's Endless with a run that
// has a clear to a 100 Mario run with none shows New Game alone (#67), and switching back shows SMM2's run again.
// usage: make test-endless-history
#include <stdio.h>

#include "../games/smm2/mods/endless_history.h"

static int failures;
#define CHECK(cond)                                                                                                   \
    do { if (!(cond)) { printf("FAIL: %s (line %d)\n", #cond, __LINE__); failures++; } } while (0)

static struct endless_history with(uint32_t n) {  // a known history of n clears
    struct endless_history h = {.known = true, .n = n};
    for (uint32_t i = 0; i < n; i++) h.e[i] = (struct endless_entry){.id = 1000 + i, .seq = i + 1};
    return h;
}

int main(void) {
    // the menu's rule: lives, the play part, state 1 or 2 and a history entry
    CHECK(endless_continue_shown(1, 4, 1, 1));
    CHECK(endless_continue_shown(2, 4, 1, 3));
    CHECK(!endless_continue_shown(1, 100, 1, 0));  // (a run started, no clear yet: New Game alone)
    CHECK(!endless_continue_shown(0, 0, 0, 1));    // (no run)
    CHECK(!endless_continue_shown(1, 0, 1, 1));    // (no lives)
    CHECK(!endless_continue_shown(1, 4, 0, 1));    // (no play part)
    CHECK(!endless_continue_shown(3, 4, 1, 1));

    // #67: SMM2's easy run has a clear, 100 Mario's easy run none; the menu's ring holds SMM2's entry
    struct endless_history kept[2] = {with(1), with(0)}, shown = with(1);
    endless_history_switch(kept, &shown, 1);  // to 100 Mario
    CHECK(shown.known && shown.n == 0);
    CHECK(!endless_continue_shown(1, 100, 1, shown.n));
    CHECK(kept[0].n == 1 && kept[0].e[0].id == 1000);  // (SMM2's kept)
    endless_history_switch(kept, &shown, 0);           // back to SMM2's Endless
    CHECK(shown.n == 1 && shown.e[0].id == 1000);
    CHECK(endless_continue_shown(1, 4, 1, shown.n));

    // a clear the game added to the ring since the last fetch stays with its mode
    shown.e[shown.n++] = (struct endless_entry){.id = 2000, .seq = 2};
    endless_history_switch(kept, &shown, 1);
    CHECK(shown.n == 0 && kept[0].n == 2 && kept[0].e[1].id == 2000);
    endless_history_switch(kept, &shown, 0);
    CHECK(shown.n == 2 && shown.e[1].id == 2000);

    // the mode entered never fetched: nothing shown (the other mode's entries never stay)
    struct endless_history k2[2] = {{0}, {0}}, s2 = with(3);
    endless_history_switch(k2, &s2, 0);
    CHECK(s2.known && s2.n == 0 && k2[1].n == 3);
    // the ring never read (no menu yet): the mode left keeps what it had
    struct endless_history k3[2] = {with(2), with(5)}, s3 = {0};
    endless_history_switch(k3, &s3, 1);
    CHECK(s3.n == 5 && k3[0].n == 2);

    if (failures) return 1;
    printf("test_endless_history: all passed\n");
    return 0;
}
