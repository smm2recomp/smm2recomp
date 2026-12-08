// The course supply's pure rules on the mod's side (supply_rules.h). WP0 skeleton: the stubs below are WP7's and WP1's.
#include <stdio.h>
#include <string.h>

#include "supply_rules.h"

const unsigned sr_pack_sizes[SR_PACK_SIZES] = {0, 1000, 5000, 10000, 25000, 50000};

int sr_pack_size_index(const char *ini) { (void)ini; return 0; }  // (TODO WP7)

const char *sr_pack_size_value(int index) { (void)index; return "none"; }  // (TODO WP7)

void sr_pack_size_label(int index, unsigned bytes_per_course, char *out, size_t cap) {
    (void)index, (void)bytes_per_course;
    if (cap) out[0] = 0;  // (TODO WP7)
}

int sr_pack_use(const char *ini) { (void)ini; return 0; }  // (TODO WP7)

const char *sr_pack_use_value(int use) { (void)use; return "fallback"; }  // (TODO WP7)

void sr_pack_status_text(int state, unsigned have, unsigned want, uint64_t bytes, const char *error, char *out,
                         size_t cap) {
    (void)state, (void)have, (void)want, (void)bytes, (void)error;
    if (cap) out[0] = 0;  // (TODO WP7)
}

int sr_pack_percent(unsigned have, unsigned want) { (void)have, (void)want; return 0; }  // (TODO WP7)

bool sr_pack_space_ok(unsigned want, unsigned have, unsigned bytes_per_course, uint64_t free_bytes,
                      uint64_t *need_out) {
    (void)want, (void)have, (void)bytes_per_course, (void)free_bytes;
    if (need_out) *need_out = 0;
    return false;  // (TODO WP7)
}

void sr_supply_text(const char *feed, int feed_state, unsigned ready, unsigned pack, char *out, size_t cap) {
    (void)feed, (void)feed_state, (void)ready, (void)pack;
    if (cap) out[0] = 0;  // (TODO WP7)
}

bool sr_notice_due(uint64_t now_s, uint64_t *last_s) { (void)now_s, (void)last_s; return false; }  // (TODO WP7)

// (WP1) Only the services' own play: on ours or in hybrid every course came from the hub already, and local-nex is
// the test server, whose courses are no one's.
bool sr_harvest(int backend, HyMode m) { return m.part && !m.world && (backend == 2 || backend == 3); }
