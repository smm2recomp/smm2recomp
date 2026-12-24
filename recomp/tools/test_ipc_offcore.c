// Tests for runtime/kernel.c's "file system requests off the core": a guest thread pinned to an emulated core gives
// the core up while a file system object answers its SendSyncRequest, keeps it with RECOMP_IPC_KEEPS_CORE=1 and for
// any other service, and the [ipcstat] line (RECOMP_IPC_STATS=1) counts them. kernel.c on its own, with stubs for the
// rest of the runtime; the services are a stub that sleeps SERVICE_MS, as runtime/ipc.c calls a handler (handle 0: a
// file system object, 1: another service). Run by tools/test_ipc_offcore.sh, once per setting (the switch is read
// once a run).
// Usage: test_ipc_offcore free|held [busy ms]   (free|held: what the environment's switch is expected to give)
// With busy ms the core's other thread has a worse priority than the asker and computes that long between two kernel
// calls: there is no preemption inside guest code, so the asker then waits for the other thread's next kernel call to
// have its core again after each request ("ms to get the core back" in the [ipcstat] line).
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../runtime/kernel.h"

#define SERVICE_MS 50
#define REQUESTS 26  // (1.3 s of them: past one [ipcstat] line)
#define OTHER_REQUESTS 4  // to the service that is not the file system, after them

static _Atomic int failures;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) { printf("  %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; }     \
    } while (0)

// ---- what kernel.c needs from the rest of the runtime
static char g_boot_line[512], g_stat_line[2048];
static _Atomic int n_stat_lines;
void rt_log(const char *fmt, ...) {
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (!strncmp(line, "[kernel] file system requests", 29)) snprintf(g_boot_line, sizeof g_boot_line, "%s", line);
    if (!strncmp(line, "[ipcstat] t=", 12) && !n_stat_lines++) snprintf(g_stat_line, sizeof g_stat_line, "%s", line);
    if (getenv("TEST_KERNEL_LOG")) fputs(line, stderr);
}
void rt_fatal_trace(void) { abort(); }
void crash_handler_install(void) {}
void guest_call(Cpu *c, uint64_t addr) { ((void (*)(Cpu *))(uintptr_t)addr)(c); }  // (entries are host functions)
uint64_t plat_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
void plat_commit(uint64_t addr, uint64_t size) { (void)addr; (void)size; }
void plat_print_backtrace(void) {}
const char *plat_symbol(uint64_t pc, uint64_t *offset) { (void)pc; (void)offset; return NULL; }
bool plat_alarm_set(uint64_t at_ns) { (void)at_ns; return false; }  // (no alarm: timed waits use pthread_cond_timedwait)
bool plat_alarm_wait(void) { return false; }
void plat_thread_realtime(uint64_t period_ns) { (void)period_ns; }
void plat_sleep_until_ns(uint64_t t) { while (plat_now_ns() < t) usleep(200); }
uint32_t ipc_connect_named_port(const char *name) { (void)name; return 0; }
uint32_t vi_vsync_handle(void) { return 0; }
Module g_modules[4];
int g_nmodules;

// The services: SERVICE_MS of host work per request. They note whether the core's other thread ran meanwhile.
static _Atomic int g_other_runs, g_ran_during, g_ran_during_other;
int ipc_handle_request(Cpu *c, uint32_t handle) {
    (void)c;
    bool fs = handle == 0;
    int before = g_other_runs;
    kernel_ipc_note(fs ? "IFile" : "quick");
    bool away = fs && kernel_ipc_core_away();
    usleep(SERVICE_MS * 1000);
    if (g_other_runs != before) { if (fs) g_ran_during++; else g_ran_during_other++; }
    kernel_ipc_core_back(away);
    return 0;
}

// ---- the guest side
static uint64_t svc(Cpu *c, uint32_t imm, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2; c->x[3] = a3;
    rt_svc(c, imm, 0);
    return c->x[0];
}

static Cpu g_host;  // svc calls from the test's own (non-guest) thread
static _Atomic int g_done, g_go, g_asker_ready, g_asker_done;
static _Atomic uint64_t g_requests_ns;
static int g_busy_ms;

static void start(void (*fn)(Cpu *), int prio, int core) {
    g_host.x[4] = (uint64_t)prio;
    g_host.x[5] = (uint64_t)(int64_t)core;
    CHECK(svc(&g_host, 0x08, 0, (uint64_t)(uintptr_t)fn, 0, 0) == 0, "CreateThread");
    CHECK(svc(&g_host, 0x09, (uint32_t)g_host.x[1], 0, 0, 0) == 0, "StartThread");
}

// The thread that asks the service, pinned to core 0: REQUESTS requests one after another, no other kernel call
static void asker(Cpu *c) {
    g_asker_ready = 1;
    while (!g_go) usleep(1000);  // (holding core 0: the other thread is created meanwhile and waits for it)
    uint64_t t0 = plat_now_ns();
    for (int i = 0; i < REQUESTS; i++) svc(c, 0x21, 0, 0, 0, 0);
    g_requests_ns = plat_now_ns() - t0;
    for (int i = 0; i < OTHER_REQUESTS; i++) svc(c, 0x21, 1, 0, 0, 0);
    g_asker_done = 1;
    g_done++;
}

// The core's other thread: counts every time it gets to run, a kernel call (a yield) between
static void other(Cpu *c) {
    while (!g_asker_done) {
        g_other_runs++;
        svc(c, 0x0B, 0, 0, 0, 0);  // SleepThread(0): yield
        if (!g_busy_ms) usleep(500);
        else for (uint64_t end = plat_now_ns() + g_busy_ms * 1000000ull; plat_now_ns() < end;) {}
    }
    g_done++;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 2 || (strcmp(argv[1], "free") && strcmp(argv[1], "held"))) { printf("usage: test_ipc_offcore free|held [busy ms]\n"); return 2; }
    bool on = !strcmp(argv[1], "free");
    g_busy_ms = argc > 2 ? atoi(argv[2]) : 0;
    kernel_init();
    printf("  %s", g_boot_line);
    CHECK(strstr(g_boot_line, on ? "file system requests give up the" : "file system requests keep the"), "the boot line doesn't say %s", argv[1]);

    start(asker, g_busy_ms ? 30 : 44, 0);
    while (!g_asker_ready) usleep(1000);
    start(other, g_busy_ms ? 50 : 44, 0);
    usleep(20000);
    CHECK(g_other_runs == 0, "the other thread ran while the asker held core 0 (%d times)", (int)g_other_runs);
    g_go = 1;
    for (uint64_t end = plat_now_ns() + 10000000000ull; g_done < 2;) {
        if (plat_now_ns() > end) { printf("  still running after 10 s (deadlocked)\nFAIL\n"); fflush(stdout); _exit(1); }
        usleep(1000);
    }

    printf("  %d file system requests of %d ms took %.0f ms: the core's other thread ran during %d of them (%d runs in "
           "all); during %d of the %d requests to another service\n", REQUESTS, SERVICE_MS, g_requests_ns / 1e6,
           (int)g_ran_during, (int)g_other_runs, (int)g_ran_during_other, OTHER_REQUESTS);
    printf("  %s", g_stat_line[0] ? g_stat_line : "(no [ipcstat] line)\n");
    if (on) CHECK(g_ran_during >= REQUESTS - 2, "core free: the other thread ran during only %d of %d requests", (int)g_ran_during, REQUESTS);
    else CHECK(g_ran_during == 0, "core held: the other thread ran during %d requests", (int)g_ran_during);
    CHECK(g_ran_during_other == 0, "another service: the other thread ran during %d requests", (int)g_ran_during_other);
    // the [ipcstat] line: the first second's requests, their time, the wait for the core
    unsigned long long calls = 0, fs_calls = 0, waits = 0;
    double ms = 0, fs_ms = 0, back = 0, wait_ms = 0;
    char state[16] = "";
    const char *p = strstr(g_stat_line, " file system core ");
    CHECK(p && sscanf(p, " file system core %15[a-z] | %llu requests %lf ms, file system %llu %lf ms, %lf ms", state, &calls,
                      &ms, &fs_calls, &fs_ms, &back) == 6, "no totals in the [ipcstat] line");
    CHECK(fs_calls == calls && fs_ms == ms, "[ipcstat] line: %llu file system requests %.1f ms of %llu %.1f ms", fs_calls, fs_ms, calls, ms);
    CHECK(calls >= 12 && calls <= REQUESTS, "[ipcstat] line: %llu requests in the first second", calls);
    CHECK(ms > calls * SERVICE_MS * 0.9 && ms < calls * SERVICE_MS * 1.6, "[ipcstat] line: %.1f ms for %llu requests", ms, calls);
    CHECK(!strcmp(state, argv[1]), "[ipcstat] line says core %s", state);
    CHECK(strstr(g_stat_line, "| IFile "), "[ipcstat] line doesn't name the service");
    p = strstr(g_stat_line, "| core waits ");
    CHECK(p && sscanf(p, "| core waits %llu, %lf", &waits, &wait_ms) == 2, "no core waits in the [ipcstat] line");
    CHECK(strstr(g_stat_line, "| since boot: "), "no totals since boot in the [ipcstat] line");
    if (!on) CHECK(back < 1.0, "[ipcstat] line: core held, yet %.1f ms to get the core back", back);
    printf(failures ? "FAIL (%d)\n" : "ok\n", (int)failures);
    return failures != 0;
}
