// Linux host layer (runtime/platform.h). x86-64 and aarch64; Android (arm64) too, where noted (__ANDROID__).
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include "../game.h"
#include <dlfcn.h>
#include <errno.h>
#ifdef __ANDROID__
#include <android/log.h>
#include <unwind.h>
#else
#include <execinfo.h>
#endif
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/ucontext.h>
#include <time.h>
#include <unistd.h>

#include "../platform.h"

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

// ---- guest address space
// Everything readable/writable from the start, like macOS: the guest maps at 4K granularity, and untouched pages
// cost nothing (MAP_NORESERVE: the 12 GB window doesn't count against overcommit).
bool plat_reserve_guest(uint64_t lo, uint64_t hi) {
    void *p = mmap((void *)(uintptr_t)lo, hi - lo, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED) return false;
    if (p != (void *)(uintptr_t)lo) { munmap(p, hi - lo); return false; }  // (kernels before 4.17: just a hint)
    return true;
}

#ifdef __ANDROID__
// When the window can't be had (runtime/main.c): what is mapped inside it, and the top of the address space (a 39-bit
// kernel's user space ends at 0x8000000000), into the log.
void plat_guest_report(uint64_t lo, uint64_t hi) {
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return;
    char line[512];
    unsigned long long top = 0, in_default = 0;
    int n_default = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long long a, b;
        if (sscanf(line, "%llx-%llx", &a, &b) != 2) continue;
        if (b > top && b < 0xffff000000000000ull) top = b;
        if (a < hi && b > lo) fprintf(stderr, "[guest] in the window: %s", line);
        if (a < 0x7320000000ull && b > 0x7000000000ull) n_default++, in_default += b - a;  // (the desktop window's place)
    }
    fclose(f);
    fprintf(stderr, "[guest] window %#llx-%#llx; highest mapping ends at %#llx; %d mappings (%llu MB) in 0x7000000000-"
            "0x7320000000\n", (unsigned long long)lo, (unsigned long long)hi, top, n_default, in_default >> 20);
}
#endif

// Fresh zero pages over the whole window (the old ones are released at once).
bool plat_reset_guest(uint64_t lo, uint64_t hi) {
    return mmap((void *)(uintptr_t)lo, hi - lo, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED,
                -1, 0) == (void *)(uintptr_t)lo;
}

void plat_commit(uint64_t addr, uint64_t size) { (void)addr; (void)size; }

int plat_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, int max, uint64_t *page) {  // (no write tracking)
    (void)addr; (void)size; (void)pages; (void)max; (void)page;
    return -1;
}

int plat_protect(uint64_t addr, uint64_t size, int prot) {
    int p = prot == PLAT_PROT_NONE ? PROT_NONE : prot == PLAT_PROT_READ ? PROT_READ : PROT_READ | PROT_WRITE;
    return mprotect((void *)(uintptr_t)addr, size, p);
}

// ---- time
uint64_t plat_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

void plat_sleep_until_ns(uint64_t t) {
    struct timespec ts = {.tv_sec = (time_t)(t / 1000000000u), .tv_nsec = (long)(t % 1000000000u)};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {}
}

// Real-time scheduling where the user may have it (rtkit / limits.conf), else just a higher priority: keeps the
// vsync thread on time while the guest threads load every core.
void plat_thread_realtime(uint64_t period_ns) {
    (void)period_ns;
    struct sched_param sp = {.sched_priority = 1};
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0) return;
    setpriority(PRIO_PROCESS, (id_t)gettid(), -10);  // (per thread on Linux; fails quietly without CAP_SYS_NICE)
}

// ---- process
// Started from a desktop (the AppImage) there is no terminal: stdout / stderr go to lasrecomp.log in the data folder
// (runtime/paths.h; rt_paths_init runs later, so the same rule is applied here). Processes started by this one (the
// start screen re-executing itself for the game) append to the same log.
static char g_log_path[1024];

#ifdef __ANDROID__
// An app's stdout / stderr go nowhere: they go to <data folder: plat_android_data_dir>/smm2recomp.log (written directly, so nothing is
// lost when the process ends on an error), and a thread copies each new line to logcat (tag smm2recomp).
static void *logcat_pump(void *arg) {
    int fd = (int)(intptr_t)arg;
    char buf[4097];
    size_t have = 0;
    for (;;) {
        ssize_t n = read(fd, buf + have, sizeof buf - 1 - have);
        if (n <= 0) { SDL_Delay(50); continue; }
        have += (size_t)n;
        buf[have] = 0;
        char *line = buf, *nl;
        while ((nl = memchr(line, '\n', (size_t)(buf + have - line)))) {
            *nl = 0;
            __android_log_write(ANDROID_LOG_INFO, GAME_EXE, line);
            line = nl + 1;
        }
        have -= (size_t)(line - buf);
        memmove(buf, line, have);
        if (have == sizeof buf - 1) { buf[have] = 0; __android_log_write(ANDROID_LOG_INFO, GAME_EXE, buf); have = 0; }
    }
    return NULL;
}

const char *plat_android_data_dir(void) {
    static char dir[1024];
    if (dir[0]) return dir;
    const char *ext = SDL_GetAndroidExternalStoragePath(), *in = SDL_GetAndroidInternalStoragePath();
    char probe[1100];
    snprintf(probe, sizeof probe, "%s/extracted/exefs/main", in ? in : "");
    snprintf(dir, sizeof dir, "%s", in && access(probe, R_OK) == 0 ? in : ext ? ext : in ? in : "");
    return dir[0] ? dir : NULL;
}

static void log_to_file_without_terminal(void) {
    const char *dir = plat_android_data_dir();  // (with the game files: the log and recomp.env go where they are)
    if (!dir) return;
    mkdir(dir, 0755);
    snprintf(g_log_path, sizeof g_log_path, "%s/" GAME_EXE ".log", dir);
    {  // (the last session's log is kept beside it)
        char prev[sizeof g_log_path + 16];
        snprintf(prev, sizeof prev, "%s/" GAME_EXE ".previous.log", dir);
        plat_keep_logs(prev);
        rename(g_log_path, prev);
    }
    if (!freopen(g_log_path, "w", stderr)) { g_log_path[0] = 0; return; }
    dup2(STDERR_FILENO, STDOUT_FILENO);
    int rd = open(g_log_path, O_RDONLY | O_CLOEXEC);
    pthread_t t;
    if (rd >= 0 && pthread_create(&t, NULL, logcat_pump, (void *)(intptr_t)rd) == 0) pthread_detach(t);
    // An app gets no environment from its launcher: <data folder>/recomp.env, one NAME=value per line ('#'
    // comments), sets the runtime's environment variables (README "Running": SMM2_SEED, LARECOMP_WINDOW_SHOT, ...)
    char env_path[1100], line[1024];
    snprintf(env_path, sizeof env_path, "%s/recomp.env", dir);
    FILE *f = fopen(env_path, "r");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq) continue;
        *eq = 0;
        setenv(line, eq + 1, 1);
        fprintf(stderr, "[env] %s=%s (recomp.env)\n", line, eq + 1);
    }
    if (f) fclose(f);
}
#else
static void log_to_file_without_terminal(void) {
    if (isatty(STDERR_FILENO)) return;
    char dir[900];
    const char *env = getenv("LARECOMP_DATA_ROOT"), *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    struct stat st;
    if (env && *env) snprintf(dir, sizeof dir, "%s", env);
    else if (stat("extracted", &st) == 0 && S_ISDIR(st.st_mode)) return;  // dev mode: wherever stderr goes already
    else if (xdg && *xdg == '/') snprintf(dir, sizeof dir, "%s/" GAME_EXE, xdg);
    else snprintf(dir, sizeof dir, "%s/.local/share/" GAME_EXE, home && *home ? home : "/tmp");
    for (char *c = dir + 1; *c; c++)
        if (*c == '/') { *c = 0; mkdir(dir, 0755); *c = '/'; }
    mkdir(dir, 0755);
    snprintf(g_log_path, sizeof g_log_path, "%s/" GAME_EXE ".log", dir);
    bool append = getenv("LASRECOMP_LOG_APPEND") != NULL;
    if (!append) {  // (the last session's log is kept beside it: a crash's is gone otherwise at the next start)
        char prev[sizeof g_log_path + 16];
        snprintf(prev, sizeof prev, "%s/" GAME_EXE ".previous.log", dir);
        plat_keep_logs(prev);
        rename(g_log_path, prev);
    }
    if (!freopen(g_log_path, append ? "a" : "w", stderr)) { g_log_path[0] = 0; return; }
    dup2(STDERR_FILENO, STDOUT_FILENO);
    setenv("LASRECOMP_LOG_APPEND", "1", 1);
}
#endif

#if defined(__x86_64__)
#include "x86_cpu.h"
// The recompiled game code is built for x86-64-v2 at least (Makefile GENARCH baseline; gamebuild.c upgrades to
// x86-64-v3 where the CPU has AVX2/FMA/BMI2): say so instead of crashing with an illegal instruction on an older CPU.
static void require_cpu(void) {
    if (x86_cpu_has_v2()) return;
    fprintf(stderr, "FATAL: " GAME_TITLE " needs a CPU with x86-64-v2 (Intel Nehalem / 2008 or newer, AMD Bulldozer or "
                    "newer). AVX2 (Haswell / Zen or newer) is used when available, but not required.\n");
    exit(1);
}
#else
static void require_cpu(void) {}
#endif

// The RomFS is served from the player's own extracted files and an open host file is kept per RomFS file read
// (services/fs.c rix_read: opened once, kept for the next read), so a long session holds hundreds of them, on top of
// the game's sockets. A terminal process on macOS starts with a soft limit of 256, which SMM2's Course World can
// pass in a few minutes: every open and every socket then fails with EMFILE, the game is handed nothing where it
// expects a file or a connection, and it dies on the null ("cannot open ...: Too many open files", then a crash in
// the game's own code). Raise the soft limit to the hard one, as far as that goes.
static void raise_file_limit(void) {
    struct rlimit r;
    if (getrlimit(RLIMIT_NOFILE, &r)) return;
    rlim_t want = 8192;
    if (r.rlim_max != RLIM_INFINITY && want > r.rlim_max) want = r.rlim_max;
    if (r.rlim_cur != RLIM_INFINITY && r.rlim_cur < want) {
        rlim_t had = r.rlim_cur;
        r.rlim_cur = want;
        if (setrlimit(RLIMIT_NOFILE, &r)) {  // (macOS also caps at kern.maxfilesperproc: try the hard limit alone)
            fprintf(stderr, "[platform] open files: %llu, could not raise it to %llu\n", (unsigned long long)had,
                (unsigned long long)want);
            return;
        }
        fprintf(stderr, "[platform] open files: %llu -> %llu\n", (unsigned long long)had, (unsigned long long)want);
    }
}

// How many CPUs this process may run on, of how many online: a launcher or a tuning daemon that pins a game to a few
// cores leaves the game's own threads (four emulated cores, the renderer, audio) fighting over them - a steady low
// frame rate with an idle GPU (issue #25). Said once, so a log shows it.
static void log_cpus(void) {
#ifndef __ANDROID__
    cpu_set_t set;
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    if (sched_getaffinity(0, sizeof set, &set) == 0) {
        int n = CPU_COUNT(&set);
        fprintf(stderr, "[platform] %d of %ld CPUs available to this process%s\n", n, online,
                n < online && n < 6 ? " (limited: the game wants 6 or more)" : "");
    }
#endif
}

void plat_init(void) {
    raise_file_limit();
    log_to_file_without_terminal();
    log_cpus();
    require_cpu();
}

// (inside an AppImage: the binary in its mount, which stays mounted while this process lives - re-exec included)
// Android: the process is the system's app_process; this is libmain.so in the app's library folder (or in the APK).
bool plat_exe_path(char *buf, size_t size) {
#ifdef __ANDROID__
    Dl_info di = {0};
    if (!dladdr((void *)plat_exe_path, &di) || !di.dli_fname) return false;
    snprintf(buf, size, "%s", di.dli_fname);
    return true;
#endif
    ssize_t n = readlink("/proc/self/exe", buf, size - 1);
    if (n <= 0) return false;
    buf[n] = 0;
    return true;
}

// Our own command line, from /proc/self/cmdline (NUL-separated).
static char **self_argv(void) {
    static char buf[32768];
    static char *argv[256];
    int fd = open("/proc/self/cmdline", O_RDONLY);
    if (fd < 0) return NULL;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return NULL;
    buf[n] = 0;
    int k = 0;
    for (char *p = buf; p < buf + n && k < 255; p += strlen(p) + 1) argv[k++] = p;
    argv[k] = NULL;
    return argv;
}

void plat_exec(char *const argv[]) {
#ifdef __ANDROID__
    (void)argv, (void)self_argv;  // (an app can't replace its process)
    return;
#endif
    if (argv) { execv(argv[0], argv); return; }
    char path[4096];
    char **av = self_argv();
    if (av && plat_exe_path(path, sizeof path)) execv(path, av);
}

// ---- diagnostics
// Exported symbols only (the Makefile links with -rdynamic); frames in the generated code are left to the caller,
// which maps them to guest functions (runtime/dispatch.c). Static runtime functions come out as the nearest guest
// function, so backtrace lines also give the offset in the executable (addr2line -fe lasrecomp <offset>).
const char *plat_symbol(uint64_t pc, uint64_t *offset) {
    Dl_info di = {0};
    if (!dladdr((void *)(uintptr_t)pc, &di) || !di.dli_sname) return NULL;
    if (offset) *offset = pc - (uint64_t)(uintptr_t)di.dli_saddr;
    return di.dli_sname;
}

// Fatal error without a terminal: say so in a message box rather than vanishing (the details are in the log).
void plat_fatal_notice(void) {
    if (!g_log_path[0]) return;
    fflush(stderr);
    char text[1200];
    extern char g_fatal_hint[400];  // runtime/services/fs.c
    snprintf(text, sizeof text, GAME_TITLE " stopped because of an error.%s%s\n\nDetails: %s", g_fatal_hint[0] ? "\n\n" : "",
             g_fatal_hint, g_log_path);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, GAME_TITLE, text, NULL);
}

const char *rt_host_fn_name(uint64_t pc, uint64_t *offset);  // runtime/dispatch.c

#ifdef __ANDROID__
// (bionic's backtrace() is API 33+) the same through the unwinder
typedef struct { void **cur, **end; } BtState;
static _Unwind_Reason_Code bt_frame(struct _Unwind_Context *ctx, void *arg) {
    BtState *s = arg;
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (!pc) return _URC_NO_REASON;
    if (s->cur == s->end) return _URC_END_OF_STACK;
    *s->cur++ = (void *)pc;
    return _URC_NO_REASON;
}
static int backtrace(void **buf, int max) {
    BtState s = {buf, buf + max};
    _Unwind_Backtrace(bt_frame, &s);
    return (int)(s.cur - buf);
}
#endif

void plat_print_backtrace(void) {
    void *bt[64];
    int n = backtrace(bt, 64);
    Dl_info self = {0};
    dladdr((void *)plat_print_backtrace, &self);
    for (int i = 0; i < n; i++) {
        uint64_t pc = (uint64_t)(uintptr_t)bt[i], off = 0;
        Dl_info di = {0};
        if (!dladdr(bt[i], &di)) di.dli_fname = NULL;
        bool ours = di.dli_fbase && di.dli_fbase == self.dli_fbase;
        const char *s = plat_symbol(pc, &off);
        if (!s && ours) s = rt_host_fn_name(pc, &off);
        const char *mod = di.dli_fname ? (strrchr(di.dli_fname, '/') ? strrchr(di.dli_fname, '/') + 1 : di.dli_fname) : "?";
        uint64_t moff = pc - (uint64_t)(uintptr_t)di.dli_fbase;
        if (s && ours) fprintf(stderr, "  #%-2d %016llx %s+%llx (" GAME_EXE "+%llx)\n", i, (unsigned long long)pc, s,
                               (unsigned long long)off, (unsigned long long)moff);
        else if (s) fprintf(stderr, "  #%-2d %016llx %s+%llx (%s)\n", i, (unsigned long long)pc, s, (unsigned long long)off, mod);
        else fprintf(stderr, "  #%-2d %016llx %s+%llx\n", i, (unsigned long long)pc, mod, (unsigned long long)moff);
    }
}

static void crash_handler(int sig, siginfo_t *si, void *ctx) {
    ucontext_t *uc = ctx;
    static volatile int depth;
    if (sig == SIGABRT && depth++ > 0) { signal(SIGABRT, SIG_DFL); abort(); }  // (nested: just die)
    uint64_t fa = (uint64_t)(uintptr_t)si->si_addr;
#if defined(__aarch64__)
    uint64_t pc = uc->uc_mcontext.pc, lr = uc->uc_mcontext.regs[30];
#else
    // x86-64 has no link register: report the return address on top of the stack (valid at function entry)
    uint64_t pc = (uint64_t)uc->uc_mcontext.gregs[REG_RIP], sp = (uint64_t)uc->uc_mcontext.gregs[REG_RSP], lr = 0;
    if (sig != SIGSEGV || (fa & ~0xFFFull) != (sp & ~0xFFFull)) lr = *(uint64_t *)(uintptr_t)sp;
#endif
    if (rt_fault_watch(fa, pc)) return;
    char what[32];
    snprintf(what, sizeof what, "signal %d", sig);
    rt_fault_report(what, fa, pc, lr);
}

void plat_crash_handler_install(void) {
    stack_t ss = {.ss_sp = malloc(1 << 20), .ss_size = 1 << 20};
    sigaltstack(&ss, NULL);
    struct sigaction sa = {0};
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGFPE, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
}

// ---- child processes
#include <ftw.h>
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;

PlatProc plat_spawn(const char *const argv[], const char *log_path, bool append_log) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, log_path ? log_path : "/dev/null",
                                     O_WRONLY | O_CREAT | (append_log ? O_APPEND : O_TRUNC), 0644);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    posix_spawnattr_t at;  // (its own process group: plat_proc_kill ends what it starts, e.g. a compiler's own child)
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&at, 0);
    pid_t pid;
    int rc = posix_spawn(&pid, argv[0], &fa, &at, (char *const *)argv, environ);
    posix_spawnattr_destroy(&at);
    posix_spawn_file_actions_destroy(&fa);
    return rc ? 0 : (PlatProc)pid;
}

void plat_proc_kill(PlatProc p) {
    kill(-(pid_t)p, SIGKILL);
    waitpid((pid_t)p, NULL, 0);
}

int plat_proc_wait(PlatProc p, bool block) {
    int st = 0;
    pid_t r = waitpid((pid_t)p, &st, block ? 0 : WNOHANG);
    if (r == 0) return -1;
    if (r < 0) return 255;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 255;
}

static int rm_entry(const char *path, const struct stat *sb, int flag, struct FTW *ftw) {
    (void)sb, (void)flag, (void)ftw;
    return remove(path);
}
bool plat_remove_tree(const char *dir) { return nftw(dir, rm_entry, 16, FTW_DEPTH | FTW_PHYS) == 0; }

// End the process at once, skipping the library teardown: as on Windows, the GPU driver's threads crashed in exit()
// while the game's threads still submitted work.
void plat_terminate(void) { _exit(0); }

uint64_t plat_memory_used(uint64_t *left) {
    *left = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    unsigned long long size = 0, resident = 0;
    bool ok = f && fscanf(f, "%llu %llu", &size, &resident) == 2;
    if (f) fclose(f);
    return ok ? resident * (uint64_t)sysconf(_SC_PAGESIZE) : 0;
}

uint64_t plat_memory_available(void) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[256];
    unsigned long long kb, avail = 0, free_kb = 0, cached = 0;
    bool have = false;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1) avail = kb, have = true;
        else if (sscanf(line, "MemFree: %llu kB", &kb) == 1) free_kb = kb;
        else if (sscanf(line, "Cached: %llu kB", &kb) == 1) cached = kb;
    }
    fclose(f);
    return (have ? avail : free_kb + cached) * 1024ull;  // (MemAvailable: Linux 3.14 and later)
}

// ---- free space and backups (platform.h; the course pack, 0.7.20)
#include <sys/statvfs.h>
uint64_t plat_free_bytes(const char *path) {
    struct statvfs s;
    if (!path || statvfs(path, &s) != 0) return 0;
    return (uint64_t)s.f_bavail * (uint64_t)s.f_frsize;
}
bool plat_exclude_from_backup(const char *path) { (void)path; return true; }  // (nothing to do)
