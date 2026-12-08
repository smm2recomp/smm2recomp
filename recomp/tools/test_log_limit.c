// Unit tests for a log line kept to a few (runtime/log_limit.h, #130): the first ones as they come, then one every
// 10 s with the count since the last, the closing count, and a new burst after it.
// usage: make test-log-limit
#include <stdio.h>

#include "../runtime/log_limit.h"

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; return; } } while (0)
#define MS 1000000ull

static void test_burst(void) {
    LogLimit l = {0};
    uint64_t t = 5000 * MS;
    uint32_t since = 0;
    int logged = 0, n = 0;
    for (; n < LOG_LIMIT_FIRST; n++, t += 25 * MS) logged += log_limit_hit(&l, t, &since) && since == 1;
    CHECK("the first five, each on its own", logged == LOG_LIMIT_FIRST);
    CHECK("the sixth soon after: held", !log_limit_hit(&l, t, &since));
    t += 25 * MS;
    // 40 a second for a minute (the #130 log): six lines, each with its count
    logged = 0;
    uint32_t counted = 0;
    for (int i = 0; i < 40 * 60; i++, t += 25 * MS)
        if (log_limit_hit(&l, t, &since)) { logged++; counted += since; }
    CHECK("about one line in 10 s", logged == 6);
    CHECK("all but the held tail counted in the lines", counted + l.held == 40 * 60 + 1);
    CHECK("total", l.total == LOG_LIMIT_FIRST + 1 + 40 * 60);
    uint32_t all = log_limit_end(&l);
    CHECK("the closing count is the total", all == LOG_LIMIT_FIRST + 1 + 40 * 60);
    CHECK("reset", l.total == 0 && l.held == 0);
    CHECK("a new burst logs at once", log_limit_hit(&l, t, &since) && since == 1);
}

static void test_few(void) {
    LogLimit l = {0};
    uint32_t since;
    for (int i = 0; i < 3; i++) CHECK("logged", log_limit_hit(&l, 0, &since));
    CHECK("three, all logged: no closing line", log_limit_end(&l) == 0);
    CHECK("nothing happened: nothing to close", log_limit_end(&l) == 0);
}

static void test_slow(void) {  // (one failure every 20 s: each is logged, alone)
    LogLimit l = {0};
    uint32_t since;
    uint64_t t = 0;
    for (int i = 0; i < 20; i++, t += 20000 * MS) CHECK("every one logged", log_limit_hit(&l, t, &since) && since == 1);
}

int main(void) {
    test_burst();
    test_few();
    test_slow();
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("log limit: all passed\n");
    return 0;
}
