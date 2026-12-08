// Which 100 Mario difficulties are open (games/smm2/mods/endless.c). Plain C, no guest headers
// (tools/test_hundred_unlocks.c tests it on its own: make test-hundred-unlocks).
//
// SMM1's unlock rule: Expert opens after a completed Normal run, Super Expert after a completed Expert run. A
// completed run of a harder difficulty opens the ones under it too, so the open difficulties are always the first
// two, three or four (SMM1's select shows that many tabs; the run side's way to a tab may pass the one under it).
// The rule applies only where the player can see it: with SMM1's screens, whose select shows the open tabs alone, as
// SMM1's did. With the SMM1 screens off (no SMM1 dump) the player is on SMM2's own Endless menu, which has all four
// tabs and nothing to show a lock with: a locked tab there looked like a frozen menu (#77), so every difficulty is
// open (DECISIONS.md 2026-12-08). SMM2's rules have no locks.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// d: 0 Easy .. 3 Super Expert; won[d]: the completed 100 Mario runs of that difficulty (the server's hundred_<d>
// boards); locks: SMM1's rule applies (SMM1's rules and screens, RECOMP_MOD_UNLOCK_ALL not set)
static inline bool hundred_difficulty_open(int d, const uint32_t won[4], bool locks) {
    if (d < 0 || d > 3) return false;
    if (!locks || d < 2) return true;
    for (int h = d - 1; h < 4; h++)
        if (won[h]) return true;
    return false;
}
