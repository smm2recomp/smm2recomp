// The Endless menu's history rings across a Challenge Modes switch (games/smm2/mods/endless.c). Plain C, no guest
// headers (tools/test_endless_history.c tests it on its own: make test-endless-history).
//
// SMM2's Endless menu draws Continue for a difficulty only with a history: the run record's lives (+0x30) and play
// part (+0x28), its state 1 or 2 (+0x04), and an entry in the difficulty's history ring [obs main+0x1a26e9c; without
// one the menu shows New Game alone, main+0x1a26f88]. The menu reads the rings of the UI cache, which the game fills
// from NetObj's only when GetEndlessModePlayInfo answers [obs main+0x1521950] and adds to after a clear [obs
// main+0x1521760]. A Challenge Modes switch rewrites the run records (endless_apply_mode) but asks for no play info,
// so the rings kept the other mode's history: switching from SMM2's Endless with a run that has a clear to a 100 Mario
// run with none left SMM2's entry in the ring, the menu showed Continue over 100 Mario's run, and New Game (which the
// bridge pressed expecting no Continue) continued that run without a start (#67). The rings now change with the mode.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define ENDLESS_HISTORY 48  // (a ring's entries [obs: 0x480 / 0x18 bytes], and the server's 48)

struct endless_entry { uint64_t id; uint32_t result, seq; uint8_t style, theme; };  // (a ring entry's fields)
struct endless_history {
    bool known;  // read from the server or from the game's ring (else: never fetched, nothing to show)
    uint32_t n;  // entries, oldest first
    struct endless_entry e[ENDLESS_HISTORY];
};

// Whether the menu draws Continue (as well as New Game) for a run record with `history` ring entries
static inline bool endless_continue_shown(uint32_t state, uint32_t lives, uint32_t play, uint32_t history) {
    return lives != 0 && play != 0 && (state == 1 || state == 2) && history != 0;
}

// A switch to mode `to` (0 SMM2's rules, 1 100 Mario's) for one difficulty. `shown`: what the menu's ring holds now,
// i.e. the mode left as the game has it (with a clear made since the last fetch); kept for that mode. Then the mode
// entered's history, none when it was never fetched.
static inline void endless_history_switch(struct endless_history kept[2], struct endless_history *shown, int to) {
    to = to ? 1 : 0;
    if (shown->known) kept[!to] = *shown;
    if (kept[to].known) *shown = kept[to];
    else shown->known = true, shown->n = 0;
}
