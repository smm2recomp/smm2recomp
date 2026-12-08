// How many compilers the game code build (runtime/gamebuild.c) runs at once.
// Header-only and pure (no system calls): gamebuild.c asks the system and calls these; tools/test_build_jobs.c tests
// them.
//
// Measured (2026-12-08, an M4 Pro, the bundled zig 0.17 `zig cc -O1` on chunks the generator wrote): an ordinary
// chunk takes 30-310 MB, the biggest 1.5-2.7 MB ones up to ~630 MB, and one chunk, a single ~47,000-line function
// (main_573 / main_583, depending on the generation), ~6 GB for about a minute. The generators take ~4 GB together
// (PROGRESS.md, #5 / #12) while they read the code, before there is much to compile: they write all their chunk files
// in their last ~15 s. So each compiler gets 1 GB (room for the x86-64 backend and Windows, not measured) and 6 GB stay
// aside: the generators before the compiles, that one chunk past its own 1 GB during them.
//
// The memory that counts is what is free now (the browser and the rest stay open during a half-hour build), not what
// the machine has: #117 ran 12 compilers on a machine with at least 18 GB and zig's clang died (exit code 0x20474343,
// a C++ exception: std::bad_alloc) at 98 %, twice.
#pragma once
#include <stdlib.h>

#define BUILD_JOB_MB 1024      // a compiler's share
#define BUILD_RESERVE_MB 6144  // the generators, or the one big chunk past its share
#define BUILD_JOBS_MAX 64      // (gamebuild_compile runs at most this many)

// Compilers at once: one per core, as memory allows. total_mb: the machine's memory, avail_mb: what is free for new
// programs now (0: not known, then the total alone decides). env: RECOMP_BUILD_JOBS, which wins when it is a number
// above 0. Always 1 to BUILD_JOBS_MAX.
static inline int build_jobs_for(int cores, long long total_mb, long long avail_mb, const char *env) {
    int jobs = cores > 0 ? cores : 1;
    if (env && atoi(env) > 0) jobs = atoi(env);
    else {
        long long by_total = (total_mb - BUILD_RESERVE_MB) / BUILD_JOB_MB;
        long long by_avail = (avail_mb - BUILD_RESERVE_MB) / BUILD_JOB_MB;
        if (total_mb > 0 && by_total < jobs) jobs = (int)(by_total > 0 ? by_total : 1);
        if (avail_mb > 0 && by_avail < jobs) jobs = (int)(by_avail > 0 ? by_avail : 1);
    }
    return jobs < 1 ? 1 : jobs > BUILD_JOBS_MAX ? BUILD_JOBS_MAX : jobs;
}
