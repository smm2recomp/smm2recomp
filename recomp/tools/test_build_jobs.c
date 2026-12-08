// Unit tests for the game code build's compiler count (runtime/build_jobs.h): one per core as the memory free now
// allows (1 GB each, 6 GB aside), the machine's total when the free memory isn't known, and RECOMP_BUILD_JOBS winning
// when it is a number (#117).
// usage: make test-build-jobs
#include <stdio.h>

#include "../runtime/build_jobs.h"

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; } } while (0)

#define GB 1024LL

static void test_default(void) {
    CHECK("plenty of memory: one per core", build_jobs_for(12, 64 * GB, 48 * GB, NULL) == 12);
    // #117's kind of machine: 12 cores, 32 GB, a browser and the rest open (the old rule, total - 6: 12)
    CHECK("12 cores, 32 GB, 12 GB free: 6", build_jobs_for(12, 32 * GB, 12 * GB, NULL) == 6);
    CHECK("this Mac (M4 Pro, 24 GB, 45 % free): 4", build_jobs_for(12, 24 * GB, 24 * GB * 45 / 100, NULL) == 4);
    CHECK("a Steam Deck with most of it free: 8", build_jobs_for(8, 16 * GB, 14 * GB, NULL) == 8);
    CHECK("16 GB, 9 GB free: 3", build_jobs_for(16, 16 * GB, 9 * GB, NULL) == 3);
    CHECK("free memory under the reserve: still 1", build_jobs_for(8, 16 * GB, 5 * GB, NULL) == 1);
    CHECK("an 8 GB machine: 1", build_jobs_for(4, 8 * GB, 6 * GB, NULL) == 1);
    CHECK("free memory not known: the total decides", build_jobs_for(12, 16 * GB, 0, NULL) == 10);
    CHECK("total not known either: one per core", build_jobs_for(6, 0, 0, NULL) == 6);
    CHECK("the total caps it when free reads high", build_jobs_for(32, 12 * GB, 40 * GB, NULL) == 6);
    CHECK("cores not known: 1", build_jobs_for(0, 64 * GB, 64 * GB, NULL) == 1);
    CHECK("never more than gamebuild runs", build_jobs_for(256, 1024 * GB, 1024 * GB, NULL) == BUILD_JOBS_MAX);
    CHECK("short of a whole job past the reserve: 1", build_jobs_for(16, 64 * GB, 7 * GB - 1, NULL) == 1);
    CHECK("exactly the reserve + 3 jobs: 3", build_jobs_for(16, 64 * GB, 9 * GB, NULL) == 3);
}

static void test_env(void) {
    CHECK("RECOMP_BUILD_JOBS wins over memory", build_jobs_for(12, 16 * GB, 2 * GB, "12") == 12);
    CHECK("RECOMP_BUILD_JOBS wins over cores", build_jobs_for(4, 64 * GB, 64 * GB, "6") == 6);
    CHECK("RECOMP_BUILD_JOBS=1", build_jobs_for(12, 64 * GB, 64 * GB, "1") == 1);
    CHECK("RECOMP_BUILD_JOBS=0: the default", build_jobs_for(12, 32 * GB, 12 * GB, "0") == 6);
    CHECK("RECOMP_BUILD_JOBS empty: the default", build_jobs_for(12, 32 * GB, 12 * GB, "") == 6);
    CHECK("RECOMP_BUILD_JOBS not a number: the default", build_jobs_for(12, 32 * GB, 12 * GB, "lots") == 6);
    CHECK("RECOMP_BUILD_JOBS negative: the default", build_jobs_for(12, 32 * GB, 12 * GB, "-3") == 6);
    CHECK("RECOMP_BUILD_JOBS past the most: the most", build_jobs_for(12, 32 * GB, 12 * GB, "500") == BUILD_JOBS_MAX);
}

int main(void) {
    test_default();
    test_env();
    if (failures) {
        printf("%d failed\n", failures);
        return 1;
    }
    printf("build jobs: all passed\n");
    return 0;
}
