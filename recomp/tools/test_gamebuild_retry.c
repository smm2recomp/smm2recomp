// gamebuild_compile (runtime/gamebuild.c) when compilers die (#117), with a stand-in generator and compiler (shell
// scripts written here, no game files): the stand-in compiler "runs out of memory" when more than 3 run at once, as
// zig's clang did in #117 ("clang frontend command failed with exit code 541541187"). Checks that the build goes on with
// half as many compilers each time one dies (12 -> 6 -> 3), compiles each file the compiler died on again, keeps what
// was compiled, says so in the progress text, and still stops at an error in the code, or at a compiler that dies
// even when it runs alone. macOS / Linux (posix_spawn).
// usage: make test-gamebuild-retry
#include <fcntl.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include "gamebuild.h"
#include "platform.h"

extern char **environ;
static char g_dir[512];  // the test's folder (tools, generator output, objects)
static bool g_quiet = true;

// ------------------------------------------------------------------ what gamebuild.c needs from the runtime
void rt_log(const char *fmt, ...) {
    if (g_quiet && !strstr(fmt, "crashed") && !strstr(fmt, "failed")) return;
    va_list ap;
    va_start(ap, fmt);
    printf("    log: ");
    vprintf(fmt, ap);
    va_end(ap);
}
bool rt_dev_mode(void) { return false; }
bool rt_resource(const char *name, const char *dev_rel, char *out, size_t n) {  // gamelib-src/<file>: in the test folder
    (void)dev_rel;
    const char *b = strrchr(name, '/');
    b = b ? b + 1 : name;
    if (strcmp(b, "cpu.h") && strcmp(b, "gamelib_entry.c") && strcmp(b, "hle_symbols.txt")) return false;
    snprintf(out, n, "%s/%s", g_dir, b);
    return true;
}
bool rt_remove_game_file(const char *game_dir, const char *name) { (void)game_dir, (void)name; return true; }
int SDL_GetNumLogicalCPUCores(void) { return 12; }
int SDL_GetSystemRAM(void) { return 32768; }
uint64_t plat_memory_available(void) { return 0; }
uint64_t plat_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
void plat_sleep_until_ns(uint64_t t) {
    uint64_t now = plat_now_ns();
    if (t <= now) return;
    struct timespec ts = {(time_t)((t - now) / 1000000000ull), (long)((t - now) % 1000000000ull)};
    nanosleep(&ts, NULL);
}
PlatProc plat_spawn(const char *const argv[], const char *log_path, bool append_log) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, log_path ? log_path : "/dev/null",
                                     O_WRONLY | O_CREAT | (append_log ? O_APPEND : O_TRUNC), 0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    pid_t pid;
    int rc = posix_spawn(&pid, argv[0], &fa, NULL, (char *const *)argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    return rc ? 0 : (PlatProc)pid;
}
int plat_proc_wait(PlatProc p, bool block) {
    int st = 0;
    pid_t r = waitpid((pid_t)p, &st, block ? 0 : WNOHANG);
    if (r == 0) return -1;
    if (r < 0) return 255;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 255;
}
void plat_proc_kill(PlatProc p) {
    kill((pid_t)p, SIGKILL);
    waitpid((pid_t)p, NULL, 0);
}

// ------------------------------------------------------------------ the stand-ins
static void write_file(const char *name, const char *text, bool exec) {
    char p[700];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "wb");
    if (!f) { perror(p); exit(2); }
    fputs(text, f);
    fclose(f);
    if (exec) chmod(p, 0755);
}

// The generator: <name> <nso> <base> <out> [...]: FILES chunk files, one at a time, with the real one's progress line;
// a chunk whose number is in BAD / CRASH gets the word the compiler acts on.
static const char *GEN =
    "#!/bin/sh\n"
    "name=$1 out=$4 n=${FILES:-24}\n"
    "mkdir -p \"$out\"\n"
    "i=0\n"
    "while [ $i -lt $n ]; do\n"
    "  f=$(printf '%s/%s_%03d.c' \"$out\" \"$name\" $i)\n"
    "  echo \"int f_${name}_$i;\" > \"$f.part\"\n"
    "  [ \"$name:$i\" = \"$BAD\" ] && echo SYNTAXERROR >> \"$f.part\"\n"
    "  [ \"$name:$i\" = \"$CRASH\" ] && echo ALWAYSCRASH >> \"$f.part\"\n"
    "  mv \"$f.part\" \"$f\"\n"
    "  i=$((i + 1))\n"
    "  echo \"gen $name: progress $i/$n files $i\"\n"
    "  sleep 0.02\n"
    "done\n"
    "echo \"int ${name}_table;\" > \"$out/${name}_table.c\"\n";

// The compiler: -c <src> -o <obj>. More than LIMIT at once (slots taken with mkdir): it dies as zig's clang did in #117.
static const char *CC =
    "#!/bin/sh\n"
    "src=$2 obj=$4 slots=\"$SLOTS\"\n"
    "if grep -q SYNTAXERROR \"$src\"; then echo \"$src:2:1: error: unknown type name 'SYNTAXERROR'\"; exit 1; fi\n"
    "crash() { echo 'zig: error: clang frontend command failed with exit code 541541187 (use -v to see invocation)';"
    " exit 1; }\n"
    "grep -q ALWAYSCRASH \"$src\" && crash\n"
    "i=0\n"
    "while [ $i -lt ${LIMIT:-3} ]; do\n"
    "  if mkdir \"$slots/$i\" 2>/dev/null; then\n"
    "    echo \"$src\" >> \"$slots/../compiled.txt\"\n"
    "    sleep 0.1; cp \"$src\" \"$obj\"; rmdir \"$slots/$i\"; exit 0\n"
    "  fi\n"
    "  i=$((i + 1))\n"
    "done\n"
    "crash\n";

static char g_step[200];
static int g_fewer_texts;
static void progress(double f, const char *what) {
    (void)f;
    if (strcmp(g_step, what)) {
        snprintf(g_step, sizeof g_step, "%s", what);
        if (!strncmp(what, GAMEBUILD_FEWER, strlen(GAMEBUILD_FEWER))) g_fewer_texts++, printf("    step: %s\n", what);
    }
}

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; } } while (0)

static bool exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}

// One build in a fresh work folder; returns gamebuild_compile's result, objs and why filled in
static bool build(const char *label, char ***objs, char *why, size_t n) {
    char work[700], cmd[1600], slots[700];
    printf("  %s\n", label);
    snprintf(work, sizeof work, "%s/work", g_dir);
    snprintf(slots, sizeof slots, "%s/slots", work);
    snprintf(cmd, sizeof cmd, "rm -rf '%s' && mkdir -p '%s'", work, slots);
    if (system(cmd) != 0) exit(2);
    setenv("SLOTS", slots, 1);
    g_step[0] = 0, g_fewer_texts = 0;
    const char *cc[] = {NULL, NULL};
    char ccp[700];
    snprintf(ccp, sizeof ccp, "%s/cc.sh", g_dir);
    cc[0] = ccp;
    GameBuildOpts o = {progress, 12};
    why[0] = 0;
    return gamebuild_compile(g_dir, work, cc, NULL, &o, objs, why, n);
}

static int count_lines(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int n = 0, c;
    while ((c = fgetc(f)) != EOF) n += c == '\n';
    fclose(f);
    return n;
}

int main(void) {
    snprintf(g_dir, sizeof g_dir, "%s/gamebuild_retry_test", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    char cmd[700];
    snprintf(cmd, sizeof cmd, "rm -rf '%s' && mkdir -p '%s'", g_dir, g_dir);
    if (system(cmd) != 0) return 2;
    write_file("gen.sh", GEN, true);
    write_file("cc.sh", CC, true);
    write_file("cpu.h", "", false);
    write_file("hle_symbols.txt", "", false);
    write_file("gamelib_entry.c", "int entry;\n", false);
    char p[700];
    snprintf(p, sizeof p, "%s/gen.sh", g_dir);
    setenv("LARECOMP_GEN", p, 1);
    setenv("FILES", "24", 1);
    setenv("LIMIT", "3", 1);
    char why[512], **objs;

    // 1. too many at once: dies, goes on with fewer, everything compiled once in the end
    unsetenv("BAD"), unsetenv("CRASH");
    bool ok = build("12 compilers, memory for 3", &objs, why, sizeof why);
    CHECK("the build went on", ok);
    int n = 0, missing = 0, dup = 0;
    for (char **o = objs; o && *o; o++, n++) {
        if (!exists(*o)) missing++;
        for (char **q = objs; q < o; q++) dup += !strcmp(*q, *o);
    }
    CHECK("every file's object: entry + 2 x (24 + table)", n == 1 + 2 * 25);
    CHECK("no object missing", missing == 0);
    CHECK("no object twice (a file compiled again is linked once)", dup == 0);
    CHECK("the progress text said fewer, twice (6, then 3)", g_fewer_texts == 2);
    CHECK("ended at 3 at a time", strstr(g_step, "3 files at a time") != NULL);
    snprintf(p, sizeof p, "%s/work/compiled.txt", g_dir);
    CHECK("each file compiled to the end once", count_lines(p) == n);
    snprintf(p, sizeof p, "%s/work/main/main_005.c", g_dir);
    CHECK("the C is deleted once compiled", !exists(p));
    gamebuild_free_objs(objs);

    // 2. an error in the code: not retried, the build stops
    setenv("BAD", "main:7", 1);
    ok = build("an error in the code", &objs, why, sizeof why);
    CHECK("stops", !ok);
    CHECK("says it didn't compile", strstr(why, "didn't compile") != NULL);
    unsetenv("BAD");

    // 3. a compiler that dies even alone: down to 1, then an error that says memory
    setenv("CRASH", "main:3", 1);
    ok = build("a compiler that dies even alone", &objs, why, sizeof why);
    CHECK("stops", !ok);
    CHECK("says it crashed even one at a time", strstr(why, "even with one file at a time") != NULL);
    CHECK("went down to 1", strstr(g_step, "1 file at a time") != NULL);
    unsetenv("CRASH");

    // 4. memory enough: no retries, no "Memory ran low"
    setenv("LIMIT", "64", 1);
    ok = build("memory for all 12", &objs, why, sizeof why);
    CHECK("built", ok);
    CHECK("never said fewer", g_fewer_texts == 0);
    gamebuild_free_objs(objs);

    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
    if (system(cmd) != 0) return 2;
    if (failures) {
        printf("%d failed\n", failures);
        return 1;
    }
    printf("gamebuild retry: all passed\n");
    return 0;
}
