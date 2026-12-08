// How many compilers the game code build (runtime/gamebuild.c) runs at once, and what it does when one of them dies.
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
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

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

// After a compiler died for want of memory: half as many (at least 1).
static inline int build_jobs_fewer(int jobs) { return jobs > 1 ? jobs / 2 : 1; }

// Did the compiler die (most likely out of memory) rather than find an error in the code? exit_code: as
// plat_proc_wait gives it (255: killed by a signal, or a Windows exception code); log_tail: the end of its output.
// zig's clang runs the compiler in-process and reports a crash itself, so zig exits 1 and only its output says so
// ("clang frontend command failed with exit code 541541187" in #117: the driver says that only for codes other than
// 1, the code for errors in the code; then "PLEASE submit a bug report", or the "PLEASE ATTACH THE FOLLOWING FILES"
// block that ends in a row of *).
static inline bool build_compile_crashed(int exit_code, const char *log_tail) {
    if (exit_code == 255) return true;
    static const char *const signs[] = {
        "command failed with exit code", "command failed due to signal",           // clang's driver: cc1 crashed
        "PLEASE submit a bug report", "PLEASE ATTACH THE FOLLOWING FILES", "Stack dump:", "********************",
        "clang terminated unexpectedly", "clang terminated with signal", "clang stopped with signal",  // zig: its child
        "out of memory", "Out of memory", "OutOfMemory", "bad_alloc", "Cannot allocate memory",
        "Not enough memory", "not enough memory", "paging file is too small",  // (Windows: ERROR_COMMITMENT_LIMIT)
        "Killed",                                                              // (a shell's word for SIGKILL: Linux OOM)
    };
    if (!log_tail) return false;
    for (size_t i = 0; i < sizeof signs / sizeof *signs; i++)
        if (strstr(log_tail, signs[i])) return true;
    return false;
}
