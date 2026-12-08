// Unit tests for the game code build's compiler count (runtime/build_jobs.h): one per core as the memory free now
// allows (1 GB each, 6 GB aside), the machine's total when the free memory isn't known, RECOMP_BUILD_JOBS winning when
// it is a number, half as many after a compiler dies, and which failures count as a compiler dying (#117) rather than
// an error in the code.
// usage: make test-build-jobs
#include <stdio.h>
#include <string.h>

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

static void test_fewer(void) {
    CHECK("12 -> 6", build_jobs_fewer(12) == 6);
    CHECK("6 -> 3", build_jobs_fewer(6) == 3);
    CHECK("3 -> 1", build_jobs_fewer(3) == 1);
    CHECK("2 -> 1", build_jobs_fewer(2) == 1);
    CHECK("1 stays 1", build_jobs_fewer(1) == 1);
    CHECK("0 is 1", build_jobs_fewer(0) == 1);
    int n = 64, steps = 0;
    while (n > 1) n = build_jobs_fewer(n), steps++;
    CHECK("64 down to 1 in 6 halvings", steps == 6);
}

static void test_crashed(void) {
    // #117's two logs (Windows, the bundled zig's clang): the C++ exception code, then the crash report's last line
    CHECK("#117: exit code 0x20474343",
          build_compile_crashed(1, "zig: error: clang frontend command failed with exit code 541541187 (use -v to see "
                                   "invocation)"));
    CHECK("#117: the crash report's stars", build_compile_crashed(1, "Preprocessed source(s) and associated run "
                                                                     "script(s) are located at:\n********************"));
    CHECK("a signal (macOS / Linux)", build_compile_crashed(1, "clang: error: clang frontend command failed due to "
                                                               "signal (use -v to see invocation)"));
    CHECK("killed outright (plat_proc_wait 255)", build_compile_crashed(255, ""));
    CHECK("LLVM out of memory", build_compile_crashed(1, "LLVM ERROR: out of memory\nAllocation failed"));
    CHECK("zig's own allocation", build_compile_crashed(1, "error: OutOfMemory"));
    CHECK("std::bad_alloc", build_compile_crashed(1, "terminate called after throwing an instance of 'std::bad_alloc'"));
    CHECK("Windows commit limit", build_compile_crashed(1, "The paging file is too small for this operation to complete."));
    CHECK("Linux OOM killer through a shell", build_compile_crashed(137, "Killed"));
    CHECK("zig's child gone", build_compile_crashed(1, "error: clang terminated unexpectedly"));
    CHECK("a stack dump", build_compile_crashed(1, "Stack dump:\n0.\tProgram arguments: zig clang -cc1"));
    // errors in the code: not retried
    CHECK("a syntax error", !build_compile_crashed(1, "main_001.c:12:5: error: expected ';' after expression\n1 error "
                                                      "generated."));
    CHECK("an unknown register", !build_compile_crashed(1, "main_545.c:16:141: error: unknown register name 'v8' in "
                                                          "asm\n20 errors generated."));
    CHECK("a missing header", !build_compile_crashed(1, "fatal error: 'cpu.h' file not found"));
    CHECK("no output", !build_compile_crashed(1, ""));
    CHECK("no log", !build_compile_crashed(1, NULL));
    CHECK("success is not a crash", !build_compile_crashed(0, ""));
}

int main(void) {
    test_default();
    test_env();
    test_fewer();
    test_crashed();
    if (failures) {
        printf("%d failed\n", failures);
        return 1;
    }
    printf("build jobs: all passed\n");
    return 0;
}
