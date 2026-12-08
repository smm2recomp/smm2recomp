// A log line that can come every frame, kept to a few (GitHub #130: "[vk] acquire failed" about 40 times a second
// through a 40-minute first-launch compile on Windows, 100 000 lines of a 100 000-line log). The first LOG_LIMIT_FIRST
// as they come, then at most one every LOG_LIMIT_EVERY_NS with how many there were since the last; when the condition
// ends (log_limit_end), how many there were in all. Nothing is lost but the repeats.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define LOG_LIMIT_FIRST 5
#define LOG_LIMIT_EVERY_NS 10000000000ull  // (10 s)

typedef struct {
    uint32_t total;    // occurrences since the condition began (log_limit_end resets)
    uint32_t held;     // occurrences not logged since the last line that was
    uint64_t next_ns;  // the next line no sooner than this
} LogLimit;

// An occurrence at now_ns: whether to log it. *since: occurrences since the last line logged, this one included
// (1 for the first few, which are all logged).
static inline bool log_limit_hit(LogLimit *l, uint64_t now_ns, uint32_t *since) {
    l->total++;
    l->held++;
    if (l->total <= LOG_LIMIT_FIRST || now_ns >= l->next_ns) {
        *since = l->held;
        l->held = 0;
        l->next_ns = now_ns + LOG_LIMIT_EVERY_NS;
        return true;
    }
    return false;
}

// The condition has ended (the call works again): returns how many occurrences there were in all when they were more
// than the first few (for one closing line), else 0; the next occurrence starts a new count.
static inline uint32_t log_limit_end(LogLimit *l) {
    uint32_t n = l->total > LOG_LIMIT_FIRST ? l->total : 0;
    l->total = l->held = 0;
    l->next_ns = 0;
    return n;
}
