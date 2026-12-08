// The course supply's pure rules on the mod's side (0.7.20; the contract is recomp/docs/course-supply.md): the
// offline course pack's sizes, settings and texts, the Online tab's CHALLENGE COURSES line, the notices' pace, and
// which native downloads are kept for the hub (harvest). Plain C11, no guest headers (tools/test_supply_rules.c tests
// it on its own). The states are the built-in server's (runtime/net/embed_server.h EMBED_FEED_* / EMBED_PACK_*).
//
// WP0 skeleton: the size table is real; every function below it is a stub (0, "" or false) that WP7 (texts,
// settings) and WP1 (harvest) fill in, and tools/test_supply_rules.c's "todo" cases say what each must do.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../../runtime/net/embed_server.h"
#include "hybrid.h"

// ---- the pack's size (course_pack= in smm2mods.ini): a number of courses, or none. The ring offers these; the
// player sees the courses and the approximate MB (OWNER_DECISIONS 2: by number of courses, with the MB; 10,000
// suggested). The MB come from the pack's measured bytes per course once there is one, else SR_PACK_BYTES_EST.
#define SR_PACK_SIZES 6
extern const unsigned sr_pack_sizes[SR_PACK_SIZES];  // 0 (None), 1000, 5000, 10000, 25000, 50000
#define SR_PACK_SUGGESTED 3                          // 10,000
#define SR_PACK_BYTES_EST 2900                       // bytes on disk per course, estimated (course-supply.md I3)

// course_pack= -> the ring's index: absent, "", "none" or "0" -> 0; a number -> the largest size not above it (at
// least 1,000: index 1); anything else -> 0.
int sr_pack_size_index(const char *ini);
// The value course_pack= is written with for an index ("none", "1000", ...); out of range: "none".
const char *sr_pack_size_value(int index);
// The ring's name for an index: "None", or "10,000 courses (about 29 MB)" (bytes_per_course: measured, 0 the estimate;
// MB rounded to whole MB, at least 1).
void sr_pack_size_label(int index, unsigned bytes_per_course, char *out, size_t cap);

// course_pack_use=: "never" -> 1; anything else (absent, "fallback") -> 0, "When needed" (OWNER_DECISIONS 2: no
// "Always").
int sr_pack_use(const char *ini);
const char *sr_pack_use_value(int use);  // 0 "fallback", 1 "never"

// The COURSE PACK row's value (EMBED_PACK_*): "None", "Not downloaded yet", "Downloading 42%", "Paused at 42%",
// "Ready, 10,000 courses, 29 MB", "Stopped: <error>", "Not there any more".
void sr_pack_status_text(int state, unsigned have, unsigned want, uint64_t bytes, const char *error, char *out,
                         size_t cap);
// The download's percent (0-100) from courses held / chosen.
int sr_pack_percent(unsigned have, unsigned want);

// Enough room for a pack of want courses: free must hold the rest of it (want - have courses at bytes_per_course,
// 0: the estimate) plus 50 MB. need_out: what that is (for "needs 23 MB, 12 MB free"). free 0 (not known): true.
bool sr_pack_space_ok(unsigned want, unsigned have, unsigned bytes_per_course, uint64_t free_bytes,
                      uint64_t *need_out);

// The CHALLENGE COURSES row's value (feed: hy_feed's answer; feed_state: EMBED_FEED_*; ready: held unplayed courses of
// the service for the difficulty shown, pack: the pack's): "OpenCourse World: 37 ready", "Nextendo: 12 ready",
// "This device: 5 ready", "Not answering: course pack", "No courses yet".
void sr_supply_text(const char *feed, int feed_state, unsigned ready, unsigned pack, char *out, size_t cap);

// A notice of this kind may show now (at most one every 5 minutes, as course_notice): updates *last_s when it says yes.
bool sr_notice_due(uint64_t now_s, uint64_t *last_s);

// A native course download (GetObject) or a native list's courses are kept for the hub (harvest): only in split mode
// (m.part) with nextendo or ocw - never in hybrid / ours (the hub dealt those itself) and never with challenge=service.
bool sr_harvest(int backend, HyMode m);
