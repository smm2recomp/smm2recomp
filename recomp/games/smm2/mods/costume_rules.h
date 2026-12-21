// Where the Mystery Mushroom costumes apply (games/smm2/mods/costume.c). Plain C, no guest headers
// (tools/test_costume_rules.c tests it on its own: make test-costume-rules).
//
// Story Mode's jobs are made for SMM2's own items: job 51 needs the Big Mushroom to break hard blocks for its coins, and
// the Mystery Mushroom (the SMB1 Big Mushroom's skin) can't (#160). So in a Story course the mod leaves the course
// alone whatever the setting: the Big Mushroom stays the Big Mushroom, no costume model, none worn. Everywhere else
// (Course World, My Courses, the Course Maker's test play, Endless and 100 Mario, Super Worlds, the title) it is as
// before.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The course's play info (*(*(main+0x2c57d58) + 0x30): +0x10 mode, +0x14 sub): a Story Mode job is mode 2 (course
// play), sub 0x10, or 0x11 once a job has been retried more than twice (the assist parts) [obs 0x7101792890,
// research/specs/story-mode.md §3.1]. The other course plays: sub 7 My Courses, 8 a downloaded course, 9 Course World,
// 0xa / 0xb clear checks, 0xc..0xe and 0x13 Network Play, 0xf Endless, 0x14 events, 0x15..0x19 Super Worlds; mode 1
// sub 5 the Course Maker's test play, mode 1 sub 6 the title (games/smm2/native_view.c).
static inline bool costume_story_play(uint32_t mode, uint32_t sub) { return mode == 2 && (sub == 0x10 || sub == 0x11); }

// Whether a form change request is a Mystery Mushroom pickup that puts a costume on: the mod on, an SMB1 course with
// a costume model loaded, not Story Mode, the player small, Super or Fire (form <= 2) and the form asked for the
// item's (item: 6 the Big Mushroom, 1 the Super Mushroom with costume_item=super)
static inline bool costume_pickup_dresses(bool on, bool model, bool smb1, bool story, uint32_t form, uint32_t want,
                                          uint32_t item) {
    return on && model && smb1 && !story && form <= 2 && want == item;
}
