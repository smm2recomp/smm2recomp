// The course supply in split mode (0.7.20; recomp/docs/course-supply.md, mod.h): which Challenge Modes the settings
// give, and the courses the player's own native play brings in for the hub (harvest: no request of its own to the
// backend). WP0 skeleton: nothing is harvested and the answers are as before 0.7.20; WP1 fills these in.
#include "mod.h"
#include "supply_rules.h"

int mod_challenge(void) { return mod_hundred() ? 1 : 0; }  // (TODO WP1: 2 in split mode)

bool mod_endless_ours_now(void) { return false; }  // (the entry fallback is not in 0.7.20)

void supply_harvest_file(uint64_t data_id, const void *file, size_t len) {
    (void)data_id, (void)file, (void)len;  // (TODO WP1)
}

void supply_harvest_list(uint64_t list_addr, int count) { (void)list_addr, (void)count; }  // (TODO WP1)

void supply_note_service_pid(int backend, uint64_t pid) { (void)backend, (void)pid; }  // (TODO WP1)
