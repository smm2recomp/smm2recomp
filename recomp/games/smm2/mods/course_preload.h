// The next Endless courses' files, fetched while the current one is played (issue #61): a small cache keyed by the
// course's data id, filled by one host thread, read by the game's network worker when the game asks for a course.
//
// Which courses: the game plays its Endless list (10 a search) in order, so once the list is known (cp_set_list) the
// courses after the one being played are known too (cp_after). Our server's own queue can name one past the list's
// end (cp_want), and so can the warm-up as Challenge Modes opens (the run's first course, before any list: a list
// that plays it keeps it). Nothing is served that doesn't pass cp_valid; a miss of any kind leaves the game's own path.
// Plain C, no guest headers: tools/test_course_preload.c tests the rules on their own.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// What a fetch brings: our server's plain course (0x5bfc0 bytes; endless.c encrypts it as the game's file) or a
// course file as the game downloads it (0x5c000 bytes: {u32 1, u16 0x10, u16 0, u32 CRC, "SCDL"}, OCW's level_data).
enum { CP_PLAIN = 1, CP_FILE = 2 };
#define CP_PLAIN_SIZE 0x5bfc0
#define CP_FILE_SIZE 0x5c000
#define CP_DEPTH 3           // courses fetched ahead of the one played (2 until 0.7.20)
#define CP_SLOTS 5           // at most this many files held (~1.9 MB): the depth, a look past the list's end, one spare
#define CP_MAX_AGE_S (15 * 60)

// A fetch, run on the preload's own thread (never the game's): the bytes (malloc'd) or NULL.
typedef uint8_t *(*CpFetch)(uint32_t id, size_t *len);

enum { CP_MISS, CP_HIT, CP_JOINED };                                   // cp_take
enum { CP_NONE, CP_QUEUED, CP_LOADING, CP_READY, CP_FAILED };          // cp_state

// The game's Endless list, in play order (a new search). What is held and still in the list stays; a list of another
// difficulty than the last one drops everything (the first list after a clear keeps what it plays: the warm-up's).
void cp_set_list(const uint32_t *ids, int n, int difficulty);
bool cp_after(uint32_t id, int kind, CpFetch fetch);  // id is downloaded now: fetch the next CP_DEPTH (false: unlisted)
bool cp_want(uint32_t id, int kind, CpFetch fetch);   // fetch this one (our server's queue named it)
bool cp_next_known(uint32_t id);                       // the list has a course after id
int cp_state(uint32_t id, int kind);
// The file of id: CP_HIT (held), CP_JOINED (its fetch was under way and ended well within wait_ms; *waited_ms says how
// long) or CP_MISS. A hit hands the bytes over (*data, malloc'd) and forgets them: each course is downloaded once.
// The caller's core is given up while it waits (kernel_host_wait_begin).
int cp_take(uint32_t id, int kind, int wait_ms, uint8_t **data, size_t *len, int *waited_ms);
int cp_wait(uint32_t id, int kind, int wait_ms);  // waits while id is fetched (no take): ms waited
void cp_clear(const char *why);                   // all of it goes (game over, quit, backend restart ...)
bool cp_valid(int kind, const uint8_t *d, size_t n);
// A plain-HTTP request of the game's, answered from the cache (runtime/services/bsd_host.c game_http_answer): true for
// "GET /level_data/<id> HTTP/1.x" with "Host: <host>" whose file is held; *resp (malloc'd) is the whole answer.
bool cp_http_answer(const char *host, const char *req, size_t len, uint8_t **resp, size_t *rlen, uint32_t *id);

// The game's whole GetObject answered from the cache, before its own request (OCW's SMM2 Endless, ocw.c; 0.7.20): OCW's
// PrepareGetObject only names the file's URL, so a held CP_FILE is the whole answer and the request is skipped (0.6-0.9
// s a course). cp_object_take is cp_take of a CP_FILE with a safety check of its own: a course answered from here
// should be the next one the game starts (its StartEndlessModeCourse, cp_object_started). A GetObject before that (the
// same course again: the game's retry of a file it refused; or another one) counts as a file the game didn't take, and
// after CP_OBJ_STRIKES of them the cache answers no GetObject for the session (CP_MISS: the game's own request, whose
// GET cp_http_answer may still answer). The old check (off after two downloads that didn't come as the GET) can't see
// a download that never reaches the socket. cp_clear forgets the course waiting to start (a quit, a game over).
#define CP_OBJ_STRIKES 2
int cp_object_take(uint32_t id, int wait_ms, uint8_t **data, size_t *len, int *waited_ms);
void cp_object_started(uint32_t id);  // the game started a course (its own StartEndlessModeCourse)
bool cp_object_on(void);              // not stopped for the session
void cp_object_reset(void);           // a new session (backend restart): on again, no strikes

// Swap two course-list entries of n bytes (n a multiple of 8) in place: a pointer inside one that points into that
// same entry (a string object's buffer held in the entry) is rebased to the other, everything else moves as it is
// (the OCW reserve, endless.c)
bool cp_swap_entries(void *a, void *b, size_t n);  // (false: no memory, nothing moved)

extern volatile bool cp_verbose;                    // log each fetch and hit (the mod's log switch)
extern void (*cp_name)(uint32_t id, char out[12]);  // a data id as a course code, for the log (NULL: the number)
// tests: the clock the age rule reads (seconds; NULL: the monotonic clock); wait until no fetch is queued or running
void cp_test_clock(uint64_t (*now_s)(void));
void cp_idle(void);
int cp_held(void);  // entries of any state
