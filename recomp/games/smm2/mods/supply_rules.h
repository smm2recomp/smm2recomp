// The course supply's pure rules on the mod's side (0.7.20; the contract is recomp/docs/course-supply.md): the
// offline course pack's sizes, settings and texts, the Online tab's CHALLENGE COURSES line, the notices' pace, and
// which native downloads are kept for the hub (harvest). Plain C11, no guest headers (tools/test_supply_rules.c tests
// it on its own). The states are the built-in server's (runtime/net/embed_server.h EMBED_FEED_* / EMBED_PACK_*).
//
// The pack's rows and notices are games/smm2/mods/course_pack.c's (WP7); harvest is WP1's.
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
#define SR_PACK_BYTES_EST 5100                       // bytes on disk per course, estimated (course-supply.md I3)
#define SR_PACK_SPARE 50000000ull                    // free space kept beyond the pack (50 MB): a download never
                                                     // fills the device
#define SR_NOTICE_EVERY_S 300                        // the course notices' pace: at most one every 5 minutes

// The attribution (core/crates/server/src/pack.rs ATTRIBUTION, the same words): ABOUT THESE COURSES, the size row's
// description on the first-start page, recomp/docs/mods.md and the README
#define SR_PACK_LICENSE "CC BY-NC-SA 4.0"
#define SR_PACK_CREDIT                                                                                                \
    "Courses made by Super Mario Maker 2 players, archived from Nintendo's Course World up to February 2022 by "     \
    "TheGreatRambler (huggingface.co/datasets/TheGreatRambler/mm2_level, with maker names from "                     \
    "TheGreatRambler/mm2_user), licensed CC BY-NC-SA 4.0 (creativecommons.org/licenses/by-nc-sa/4.0). This app "     \
    "downloads a selection to your device and repacks it; not for sale."

// course_pack= -> the ring's index: absent, "", "none" or "0" -> 0; a number -> the largest size not above it (at
// least 1,000: index 1); anything else -> 0.
int sr_pack_size_index(const char *ini);
// The value course_pack= is written with for an index ("none", "1000", ...); out of range: "none".
const char *sr_pack_size_value(int index);
// The ring's name for an index: "None", or "10,000 courses (about 51 MB)" (bytes_per_course: measured, 0 the estimate;
// MB rounded to whole MB, at least 1).
void sr_pack_size_label(int index, unsigned bytes_per_course, char *out, size_t cap);

// course_pack_use=: "never" -> 1; anything else (absent, "fallback") -> 0, "When needed" (OWNER_DECISIONS 2: no
// "Always").
int sr_pack_use(const char *ini);

// ---- The SMM1 archive as 100 Mario's course source (smm1_courses=; off by default). The archive is Archive Team's
// 2021 grab of SMM1's Course World, read through HerobrineTV's community API (api.bobac-analytics.com/smm1), which
// publishes no terms: read only, a few requests a minute, nothing sent back (core/crates/server/src/smm1_archive.rs).
// smm1_courses= -> 0 "off", 1 "archive", 2 "mix" (anything else: off), and back
int sr_smm1_use(const char *ini);
const char *sr_smm1_use_value(int use);
// The hub's feed string with the archive's use in front ("smm1=archive;<feed>", "smm1=mix;<feed>"; off: the feed as it
// is), into out
const char *sr_smm1_feed(int use, const char *feed, char *out, size_t cap);
// The row's words: its choices, and the hint that says where the courses come from and that the archive has no terms
#define SR_SMM1_CHOICES {"SMM2 courses", "SMM1 archive", "Mix"}
#define SR_SMM1_HINT "Experimental. SMM1 archive: courses from a community archive of SMM1's Course World, which has no published terms."
#define SR_SMM1_DESC                                                                                                   \
    "Where 100 Mario's courses come from. SMM2 courses: as before (your service, the course pack). SMM1 archive: "     \
    "SMM1 courses from Archive Team's 2021 archive of SMM1's Course World, picked by their clear rates in SMM1 and "   \
    "converted to SMM2 courses on this device; SMM2 courses only when the archive isn't answering. Mix: about half "   \
    "each.\n\nThe archive is read through HerobrineTV's community API (api.bobac-analytics.com), which has no "      \
    "published terms: the game asks it for a few courses a minute at most, reads only, and never sends anything "     \
    "back (no clears, no stats). SMM1 courses play on SMM2's engine, so a few play differently; ones that can't "     \
    "convert are skipped. The course converter is from SMCraft. SMM2's Endless Challenge always keeps your "          \
    "service's courses."
const char *sr_pack_use_value(int use);  // 0 "fallback", 1 "never"

// The COURSE PACK row's value (EMBED_PACK_*): "None", "Not downloaded yet", "Downloading 42%", "Paused at 42%",
// "Ready, 10,000 courses, 51 MB", "Stopped: <error>", "Not there any more".
void sr_pack_status_text(int state, unsigned have, unsigned want, uint64_t bytes, const char *error, char *out,
                         size_t cap);
// The download's percent (0-100) from courses held / chosen.
int sr_pack_percent(unsigned have, unsigned want);

// Enough room for a pack of want courses: free must hold the rest of it (want - have courses at bytes_per_course,
// 0: the estimate) plus 50 MB. need_out: what that is (for "needs 23 MB, 12 MB free"). free 0 (not known): true.
bool sr_pack_space_ok(unsigned want, unsigned have, unsigned bytes_per_course, uint64_t free_bytes,
                      uint64_t *need_out);
// ... and the sentence when it isn't: "Not enough free space (needs 79 MB, 50 MB free)."
void sr_space_text(uint64_t need, uint64_t free_bytes, char *out, size_t cap);
// The pack's status with a bigger size refused for space while a pack is there (downloading, paused, ready: the row
// keeps saying what it does, and that the size didn't change): "Ready, 10,000 courses, 51 MB. No room for 25,000".
void sr_refused_status(const char *status, unsigned refused, char *out, size_t cap);

// A feed's name as the player knows it (hy_feed's answer): "OpenCourse World", "TGRCode", "This device"
// (no feed)
const char *sr_feed_name(const char *feed);

// The CHALLENGE COURSES row's value (feed: hy_feed's answer; feed_state: EMBED_FEED_*; ready: held unplayed courses of
// the service for the difficulty shown, pack: the pack's): "OpenCourse World: 37 ready", "This device: 5 ready",
// "Course pack: 300 ready", "Not answering: course pack", "No courses yet"; a slow or silent service with courses
// held: "TGRCode (slow): 3 ready", "OpenCourse World (not answering): 4 ready".
void sr_supply_text(const char *feed, int feed_state, unsigned ready, unsigned pack, char *out, size_t cap);

// A notice of this kind may show now (at most one every 5 minutes, as course_notice): updates *last_s when it says yes.
bool sr_notice_due(uint64_t now_s, uint64_t *last_s);

// The notices' words. The feed has stopped answering (EMBED_FEED_DOWN): "OpenCourse World isn't answering, so 100
// Mario plays courses from your course pack." (pack: the pack has courses for it), else "... the courses already on
// this device."
void sr_down_notice(const char *feed, bool pack, char *out, size_t cap);
// The download is done: "Course pack ready: 10,000 courses (51 MB)."
void sr_ready_notice(unsigned have, uint64_t bytes, char *out, size_t cap);
// "Challenge Modes now has SMM1's 100 Mario Challenge too." is due (once, split_notice=shown after it): in split
// mode (challenge: mod_challenge(), 2) for a player who has 100 Mario on (ruleset=hundred; ruleset=smm2 players turned
// it off and keep it off) and hasn't seen it (shown: split_notice= as read).
bool sr_split_notice_due(int challenge, const char *ruleset, const char *shown);

// A native course download (GetObject) or a native list's courses are kept for the hub (harvest): only in split mode
// (m.part) with ocw - never in hybrid / ours (the hub dealt those itself) and never with challenge=service.
bool sr_harvest(int backend, HyMode m);
