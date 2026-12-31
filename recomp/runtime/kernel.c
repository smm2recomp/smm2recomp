// A small Horizon kernel: handles, threads, synchronization, memory, and the SVC dispatcher.
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "hle.h"
#include "kernel.h"

// ------------------------------------------------------------------ results
#undef R_OK
#define R_OK 0
#define R_TIMEOUT 0xEA01
#define R_CANCELLED 0xEC01
#define R_INVALID_HANDLE 0xE401
#define R_INVALID_STATE 0xFA01
#define R_INVALID_ADDRESS 0xCC01
#define R_NOT_FOUND 0xF201
#define R_INVALID_ENUM 0xF001
#define R_OUT_OF_RESOURCE 0xD001

#define PSEUDO_THREAD 0xFFFF8000u
#define PSEUDO_PROCESS 0xFFFF8001u
#define WAITERS_BIT 0x40000000u

pthread_mutex_t g_klock = PTHREAD_MUTEX_INITIALIZER;
static __thread KThread *t_cur;

// ------------------------------------------------------------------ handle table
#define MAX_HANDLES 4096
static KObject *handles[MAX_HANDLES];

static uint32_t handle_alloc(KObject *o) {
    for (int i = 1; i < MAX_HANDLES; i++) {
        if (!handles[i]) {
            handles[i] = o;
            o->refs++;
            return 0x100 + i;
        }
    }
    FATAL("out of handles\n");
}

KObject *handle_get(uint32_t h) {
    if (h == PSEUDO_THREAD) return &t_cur->obj;
    if (h < 0x101 || h >= 0x100 + MAX_HANDLES) return NULL;
    return handles[h - 0x100];
}

uint32_t kernel_new_handle(KObject *o) {
    pthread_mutex_lock(&g_klock);
    uint32_t h = handle_alloc(o);
    pthread_mutex_unlock(&g_klock);
    return h;
}

static void handle_close(uint32_t h) {
    KObject *o = handle_get(h);
    if (!o || h == PSEUDO_THREAD) return;
    handles[h - 0x100] = NULL;
    o->refs--;
}

// Threads blocked in WaitSynchronization; object signals wake only these (caller holds g_klock).
static KThread *g_syncwaiters;

static void wake(KThread *t) { pthread_cond_signal(&t->cond); }

void kernel_signal(KObject *o) {
    // caller holds g_klock
    o->signaled = true;
    for (KThread *t = g_syncwaiters; t; t = t->snext) wake(t);
}

// ------------------------------------------------------------------ time

uint64_t rt_ticks(void) {
    // 19.2 MHz system tick
    uint64_t ns = plat_now_ns();
    static double scale = -1;
    if (scale < 0) scale = getenv("LARECOMP_TICK_SCALE") ? atof(getenv("LARECOMP_TICK_SCALE")) : 1.0;
    if (scale != 1.0) ns = (uint64_t)(ns * scale);
    return (uint64_t)((__uint128_t)ns * 192 / 10000);
}

static void deadline(struct timespec *ts, int64_t timeout_ns) {
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += timeout_ns / 1000000000;
    ts->tv_nsec += timeout_ns % 1000000000;
    if (ts->tv_nsec >= 1000000000) { ts->tv_sec++; ts->tv_nsec -= 1000000000; }
}

// Sleep on the current thread's condition. Returns false on timeout. Caller holds g_klock.
static pthread_cond_t g_nothread_cond = PTHREAD_COND_INITIALIZER;
// Time this thread spent blocked in the kernel (waits, sleeps): idle, not work. Frame pacing (exec.c vk_pace_frame)
// takes the presenting thread's: a frame's busy time is its period minus this.
__thread uint64_t g_blocked_ns;

// ---- cores. Horizon runs one thread per core at a time, by priority, and games pin their threads to cores
// (SetThreadCoreMask) and rely on threads of one core never running at once (SMM2's worker threads share data that
// way; run in parallel they corrupted each other's lists). Host threads all run at once, so a guest thread pinned to
// one core holds that core while it runs guest code and gives it up while it is blocked in the kernel (waits, sleeps,
// yields, exit); the core then goes to the waiting thread of the best priority. There is no preemption inside guest
// code: a thread of better priority that becomes ready takes the core at the running thread's next kernel call
// (core_check, at every svc). Threads allowed on several cores run freely (core -1). RECOMP_NO_CORES=1: off.
// All of this under g_klock.
// A request to a file system object is a wait too: kernel_ipc_core_away, below.
static KThread *g_threads;
typedef struct { KThread *owner; } Core;
static Core g_cores[4];
static int cores_off = -1;
static int ipc_stats = -1;  // RECOMP_IPC_STATS=1 (the [ipcstat] line, below)
static uint64_t g_core_waits[4], g_core_wait_ns[4];  // (g_klock; counted with the [ipcstat] line) waits for each core

static int core_of_mask(uint64_t mask) {
    return mask && !(mask & (mask - 1)) && mask < 16 ? __builtin_ctzll(mask) : -1;
}

static KThread *core_best_waiter(int core) {
    KThread *best = NULL;
    for (KThread *t = g_threads; t; t = t->anext)
        if (t->want_core && t->core == core && (!best || t->prio < best->prio)) best = t;
    return best;
}

// Give the core up; it goes to the best waiter (handed over, so nobody else slips in)
static void core_release(KThread *t) {
    if (!t || t->core < 0 || g_cores[t->core].owner != t) return;
    KThread *w = core_best_waiter(t->core);
    g_cores[t->core].owner = w;
    if (w) w->want_core = false, pthread_cond_signal(&w->cond);
}

static void core_acquire(KThread *t) {
    if (cores_off < 0) cores_off = getenv("RECOMP_NO_CORES") != NULL;
    if (!t || t->core < 0 || cores_off) return;
    Core *c = &g_cores[t->core];
    if (c->owner == t) return;
    if (!c->owner) { c->owner = t; return; }
    t->want_core = true;
    uint64_t t0 = plat_now_ns();
    // (t->core read again each time: SetThreadCoreMask can move a thread still waiting for its first core - core_move -
    // and the new core is then handed to it, or free)
    while (t->core >= 0 && (c = &g_cores[t->core])->owner != t && !g_rt_unwind) {
        if (!c->owner) { c->owner = t; break; }
        struct timespec ts;
        deadline(&ts, 250000000);
        if (pthread_cond_timedwait(&t->cond, &g_klock, &ts) != 0 && c->owner != t) {
            static int warned, warned_long;
            uint64_t waited = (plat_now_ns() - t0) / 1000000;
            // (the first ones; and from then on the long ones - a core held for seconds by a thread that makes no
            // kernel call - so a stall's log says which thread held it)
            if (c->owner && (warned++ < 10 || (waited >= 2000 && waited < 2300 && warned_long++ < 40)))
                LOG("[kernel] thread %llu waits %llums for core %d (held by thread %llu, last svc %02x)\n", (unsigned long long)t->id,
                    (unsigned long long)((plat_now_ns() - t0) / 1000000), t->core, (unsigned long long)c->owner->id,
                    c->owner->last_svc & 0xFF);
        }
    }
    t->want_core = false;
    if (t->core >= 0 && g_cores[t->core].owner != t) g_cores[t->core].owner = t;  // (reboot unwinding)
    uint64_t dt = plat_now_ns() - t0;
    g_blocked_ns += dt;
    if (ipc_stats > 0 && t->core >= 0) g_core_waits[t->core]++, g_core_wait_ns[t->core] += dt;
}

// At kernel entry: a better-priority thread waiting for this core takes it now (our stand-in for preemption)
static void ipc_stat_maybe(void);
static void core_check(KThread *t) {
    ipc_stat_maybe();
    if (!t || t->core < 0 || cores_off) return;
    KThread *w = core_best_waiter(t->core);
    if (!w || w->prio >= t->prio) return;
    core_release(t);
    core_acquire(t);
}

// A thread moved to another core (SetThreadCoreMask)
static void core_move(KThread *t, int core) {
    if (t->core == core) return;
    bool held = t->core >= 0 && g_cores[t->core].owner == t;
    if (held) core_release(t);
    t->core = core;
    if (held && t == t_cur) core_acquire(t);
}

// ---- file system requests off the core. On the console a service is another process: the thread that sends it a
// request sleeps in the kernel until the answer is there, and its core runs the core's other threads meanwhile. Here a
// service is host code called on the requesting thread, and the thread held its core through it: for the length of
// every file read no other thread of that core ran. So for a request to a file system object (IFileSystem, IFile,
// IDirectory, IStorage: runtime/services/fs.c marks them, runtime/ipc.c calls the two functions below around their
// handlers) the thread gives the core up and takes it back for the answer, as for any other wait in the kernel.
// Those handlers wait for the disk and the OS; they read the request and write the file's data in the buffers the
// request names, the memory the console's file system process writes while the caller sleeps, and run no guest code.
// The answer is written in the caller's message buffer with the core back.
// Only the file system: a thread whose request is answered has its core back at once only if it is free, else at the
// owner's next kernel call if the owner's priority is worse, or when the owner next waits (core_check, above; a thread
// inside guest code is not preempted). That is why the requests of the other
// services (audio, hid, time: short, many a second, from threads of good priority) keep the core: giving it up for
// them would hand it to a worker that computes for milliseconds without a kernel call, each time.
// RECOMP_IPC_KEEPS_CORE=1: file system requests keep the core too, as before.
static int ipc_keeps_core = -1;
static bool kernel_ipc_keeps_core(void) {
    if (ipc_keeps_core < 0) ipc_keeps_core = getenv("RECOMP_IPC_KEEPS_CORE") != NULL;
    return ipc_keeps_core;
}

// What the [ipcstat] line (below) counts of the calling thread's request, noted while it is answered
static __thread char t_ipc_name[24];  // the service object it went to; "": a control or close message
static __thread bool t_ipc_fs;        // a file system object
static __thread uint64_t t_ipc_back_ns;  // how long the thread waited to have its core again

// Before the handler of a request to a file system object: the calling thread gives its core up. Returns whether it
// did (false: no guest thread, RECOMP_IPC_KEEPS_CORE, RECOMP_NO_CORES), for kernel_ipc_core_back after the handler.
bool kernel_ipc_core_away(void) {
    t_ipc_fs = true;
    if (!t_cur || kernel_ipc_keeps_core() || cores_off) return false;
    pthread_mutex_lock(&g_klock);
    core_release(t_cur);  // (nothing for a thread not pinned to a core)
    pthread_mutex_unlock(&g_klock);
    return true;
}

void kernel_ipc_core_back(bool away) {
    if (!away) return;
    uint64_t t0 = ipc_stats > 0 ? plat_now_ns() : 0;
    pthread_mutex_lock(&g_klock);
    core_acquire(t_cur);
    pthread_mutex_unlock(&g_klock);
    if (ipc_stats > 0) t_ipc_back_ns = plat_now_ns() - t0;
}

// ---- the [ipcstat] line (RECOMP_IPC_STATS=1): once a second, at the next kernel call of a thread pinned to a core -
//   [ipcstat] t=<s> <span>s file system core free|held | <n> requests <ms> ms, file system <n> <ms> ms, <ms> ms to
//   get the core back | <service> <n>/<ms>/<ms> ... | core waits <n>, <ms> ms (core 0 <ms>, 1 <ms>, 2 <ms>, 3 <ms>) |
//   since boot: <n> requests <ms> ms, file system <n> <ms> ms, <ms> ms to get the core back, core waits <n> <ms> ms
// Requests: every service request of that second and the time their handlers took on threads pinned to a core; of
// them those to file system objects - their time is with the core free, or held with RECOMP_IPC_KEEPS_CORE=1 - and
// the time the threads then waited to have their core again. Per service (the object asked: a file is "IFile", not
// the session it was opened through) requests, handler time and that wait, the six that took longest. Core waits:
// every wait of a guest thread for its core that ended in that second, for whatever reason. Off, nothing is counted.
#define IPC_STATS 32
static struct { char name[24]; uint64_t calls, ns, back_ns; } ipc_stat[IPC_STATS];  // (g_klock)
static uint64_t ipc_fs_calls, ipc_fs_ns;  // (g_klock)

static bool kernel_ipc_stats(void) {
    if (ipc_stats < 0) ipc_stats = getenv("RECOMP_IPC_STATS") != NULL;
    return ipc_stats;
}

// From runtime/ipc.c, before a request's handler runs. A copy of the name: a request can be the one that frees its
// object.
void kernel_ipc_note(const char *name) {
    if (ipc_stats > 0) snprintf(t_ipc_name, sizeof t_ipc_name, "%s", name);
}

static void ipc_stat_add(const char *name, bool fs, bool pinned, uint64_t ns, uint64_t back_ns) {  // (g_klock)
    if (!*name) name = "(control)";
    int i = 0;
    for (; i < IPC_STATS - 1 && ipc_stat[i].name[0] && strcmp(ipc_stat[i].name, name); i++) {}
    if (!ipc_stat[i].name[0])  // (the last slot: the rest)
        snprintf(ipc_stat[i].name, sizeof ipc_stat[i].name, "%s", i == IPC_STATS - 1 ? "(others)" : name);
    ipc_stat[i].calls++;
    ipc_fs_calls += fs;
    if (!pinned) return;
    ipc_stat[i].ns += ns, ipc_stat[i].back_ns += back_ns;
    if (fs) ipc_fs_ns += ns;
}

static void ipc_stat_maybe(void) {  // (g_klock)
    static uint64_t last, all_calls, all_ns, all_fs_calls, all_fs_ns, all_back, all_waits, all_wait_ns;
    if (ipc_stats <= 0) return;
    uint64_t now = plat_now_ns();
    if (!last) { last = now; return; }
    if (now - last < 1000000000ull) return;
    double span = (now - last) / 1e9;
    last = now;
    char line[1024];
    int n = 0;
    uint64_t calls = 0, ns = 0, back = 0, waits = 0, wait_ns = 0;
    for (int i = 0; i < IPC_STATS; i++) calls += ipc_stat[i].calls, ns += ipc_stat[i].ns, back += ipc_stat[i].back_ns;
    for (int i = 0; i < 4; i++) waits += g_core_waits[i], wait_ns += g_core_wait_ns[i];
    all_calls += calls, all_ns += ns, all_back += back, all_waits += waits, all_wait_ns += wait_ns;
    all_fs_calls += ipc_fs_calls, all_fs_ns += ipc_fs_ns;
    n += snprintf(line + n, sizeof line - n, "[ipcstat] t=%.1f %.2fs file system core %s | %llu requests %.1f ms, file "
                  "system %llu %.1f ms, %.1f ms to get the core back |", now / 1e9, span,
                  kernel_ipc_keeps_core() ? "held" : "free", (unsigned long long)calls, ns / 1e6,
                  (unsigned long long)ipc_fs_calls, ipc_fs_ns / 1e6, back / 1e6);
    for (int k = 0; k < 6; k++) {  // (the longest first)
        int best = -1;
        for (int i = 0; i < IPC_STATS; i++)
            if (ipc_stat[i].calls && (best < 0 || ipc_stat[i].ns > ipc_stat[best].ns)) best = i;
        if (best < 0) break;
        n += snprintf(line + n, sizeof line - n, " %s %llu/%.1f/%.1f", ipc_stat[best].name,
                      (unsigned long long)ipc_stat[best].calls, ipc_stat[best].ns / 1e6, ipc_stat[best].back_ns / 1e6);
        ipc_stat[best].calls = 0;
    }
    for (int i = 0; i < IPC_STATS; i++) ipc_stat[i].calls = ipc_stat[i].ns = ipc_stat[i].back_ns = 0;
    ipc_fs_calls = ipc_fs_ns = 0;
    LOG("%s | core waits %llu, %.1f ms (core 0 %.1f, 1 %.1f, 2 %.1f, 3 %.1f) | since boot: %llu requests %.1f ms, file "
        "system %llu %.1f ms, %.1f ms to get the core back, core waits %llu %.1f ms\n", line, (unsigned long long)waits,
        wait_ns / 1e6, g_core_wait_ns[0] / 1e6, g_core_wait_ns[1] / 1e6, g_core_wait_ns[2] / 1e6, g_core_wait_ns[3] / 1e6,
        (unsigned long long)all_calls, all_ns / 1e6, (unsigned long long)all_fs_calls, all_fs_ns / 1e6, all_back / 1e6,
        (unsigned long long)all_waits, all_wait_ns / 1e6);
    memset(g_core_waits, 0, sizeof g_core_waits), memset(g_core_wait_ns, 0, sizeof g_core_wait_ns);
}

// SendSyncRequest(WithUserBuffer), counted for the [ipcstat] line
static uint32_t ipc_request(Cpu *c, uint32_t handle) {
    if (ipc_stats <= 0) return ipc_handle_request(c, handle);
    t_ipc_name[0] = 0, t_ipc_fs = false, t_ipc_back_ns = 0;
    uint64_t t0 = plat_now_ns();
    uint32_t r = ipc_handle_request(c, handle);
    uint64_t dt = plat_now_ns() - t0;
    pthread_mutex_lock(&g_klock);
    ipc_stat_add(t_ipc_name, t_ipc_fs, t_cur && t_cur->core >= 0, dt > t_ipc_back_ns ? dt - t_ipc_back_ns : 0, t_ipc_back_ns);
    pthread_mutex_unlock(&g_klock);
    return r;
}

#ifdef _WIN32
// winpthreads rounds a timed wait's timeout up to whole milliseconds and ends the wait only once GetTickCount64 has
// passed it, which counts in 15.6 ms steps whatever timeBeginPeriod says: SMM2's 1 ms WaitForAddress timeouts woke
// 1 to 16 ms late.
// On Windows a guest thread's timed wait waits without a timeout instead, and this thread wakes it at its deadline on
// a high resolution timer (plat_alarm_*). A waker's signal still ends the wait at once.
static uint64_t g_alarm_at = UINT64_MAX;  // when the alarm goes off next (g_klock)
static int g_alarm;  // (g_klock) 1: the alarm thread runs; -1: no alarm, timed waits use pthread_cond_timedwait

static void *alarm_thread(void *arg) {
    (void)arg;
    plat_thread_realtime(0);
    for (;;) {
        bool ok = plat_alarm_wait();
        pthread_mutex_lock(&g_klock);
        uint64_t now = plat_now_ns(), next = UINT64_MAX;
        for (KThread *t = g_threads; t; t = t->anext)
            if (t->deadline && t->deadline <= now) t->deadline = 0, pthread_cond_signal(&t->cond);  // (0: timed out)
            else if (t->deadline && t->deadline < next) next = t->deadline;
        if (!ok) g_alarm = -1;
        g_alarm_at = next != UINT64_MAX && ok && plat_alarm_set(next) ? next : UINT64_MAX;
        if (next != UINT64_MAX && g_alarm_at == UINT64_MAX)  // (no alarm for them: they wait again, set it or time out)
            for (KThread *t = g_threads; t; t = t->anext)
                if (t->deadline) pthread_cond_signal(&t->cond);
        pthread_mutex_unlock(&g_klock);
        if (!ok) return NULL;
    }
}

// Wait for a wake or ts (deadline()). Returns false on timeout. Caller holds g_klock.
static bool alarm_wait(KThread *t, const struct timespec *ts) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    int64_t s = ts->tv_sec - now.tv_sec;
    if (s > 1000000000) s = 1000000000;  // (a timeout of years, INT64_MAX: forever, not an overflow)
    int64_t left = s * 1000000000 + (ts->tv_nsec - now.tv_nsec);
    if (left <= 0) return false;
    uint64_t end = plat_now_ns() + (uint64_t)left;
    if (g_alarm >= 0 && end < g_alarm_at && plat_alarm_set(end)) g_alarm_at = end;
    if (!g_alarm) {  // (the thread starts once the timer is set; without either, never tried again)
        pthread_t th;
        g_alarm = g_alarm_at == end && pthread_create(&th, NULL, alarm_thread, NULL) == 0 ? 1 : -1;
        if (g_alarm > 0) pthread_detach(th);
    }
    if (g_alarm < 0 || g_alarm_at > end) return pthread_cond_timedwait(&t->cond, &g_klock, ts) == 0;  // (no alarm)
    t->deadline = end;
    pthread_cond_wait(&t->cond, &g_klock);
    bool fired = !t->deadline;  // (the alarm clears it; a waker's signal that came in time stands even if we run late)
    t->deadline = 0;
    return !fired;
}
#endif

static bool kwait(int64_t timeout_ns, const struct timespec *ts) {
    pthread_cond_t *cv = t_cur ? &t_cur->cond : &g_nothread_cond;
    uint64_t t0 = plat_now_ns();
    bool r = true;
    core_release(t_cur);
    if (timeout_ns < 0) pthread_cond_wait(cv, &g_klock);
#ifdef _WIN32
    else if (t_cur) r = alarm_wait(t_cur, ts);
#endif
    else r = pthread_cond_timedwait(cv, &g_klock, ts) == 0;
    g_blocked_ns += plat_now_ns() - t0;
    core_acquire(t_cur);
    return r;
}

// ------------------------------------------------------------------ memory map
typedef struct { uint64_t addr, size; uint32_t type, perm; } Region;
static Region regions[1024];
static int nregions;
static uint64_t heap_size;
static uint64_t tls_next = TLS_BASE;
uint64_t kernel_heap_size(void) { return heap_size; }  // bytes from HEAP_BASE set by SetHeapSize
// Writable guest data regions (heap, mapped/physical memory, module .data): for debug/runtime memory scans.
int kernel_data_regions(uint64_t *addr, uint64_t *size, int max) {
    int n = 0;
    for (int i = 0; i < nregions && n < max; i++)
        if ((regions[i].perm & 2) && regions[i].type != 0xB && regions[i].type != 0xC) {
            addr[n] = regions[i].addr; size[n] = regions[i].size; n++;
        }
    return n;
}

static void region_add(uint64_t addr, uint64_t size, uint32_t type, uint32_t perm) {
    if (nregions == 1024) FATAL("too many regions\n");
    plat_commit(addr, size);  // back it before the OS writes there (Windows: file reads into the heap)
    int i = nregions++;
    while (i > 0 && regions[i - 1].addr > addr) { regions[i] = regions[i - 1]; i--; }
    regions[i] = (Region){addr, size, type, perm};
}

static void region_remove(uint64_t addr) {
    for (int i = 0; i < nregions; i++) {
        if (regions[i].addr == addr) {
            memmove(&regions[i], &regions[i + 1], (nregions - i - 1) * sizeof(Region));
            nregions--;
            return;
        }
    }
}

static void query_memory(uint64_t addr, uint64_t out) {
    uint64_t prev_end = 0;
    uint64_t info[5] = {0};  // addr, size, type|attr<<32, perm|ipc<<32, device|pad<<32
    for (int i = 0; i < nregions; i++) {
        Region *r = &regions[i];
        if (addr >= r->addr && addr < r->addr + r->size) {
            info[0] = r->addr;
            info[1] = r->size;
            info[2] = r->type;
            info[3] = r->perm;
            memcpy((void *)out, info, 0x28);
            return;
        }
        if (addr < r->addr) {
            info[0] = prev_end;
            info[1] = r->addr - prev_end;
            memcpy((void *)out, info, 0x28);
            return;
        }
        prev_end = r->addr + r->size;
    }
    info[0] = prev_end;
    info[1] = (1ull << 39) - prev_end;
    memcpy((void *)out, info, 0x28);
}

// ------------------------------------------------------------------ threads
static uint64_t next_thread_id = 0x50;

// ------------------------------------------------------------------ in-place reboot
// Recompiled guest code can't be killed from outside, so a reboot (runtime/main.c) sets g_rt_unwind, wakes every
// waiting thread, and each guest thread longjmps back to thread_main at its next safe point: rt_svc (entry and
// exit), an HLE call (runtime/dispatch.c), or a kernel wait (which returns early while g_rt_unwind is set). The
// frames dropped are recompiled code (its state lives in guest memory, which is wiped next) and HLE functions;
// none of those hold a host lock across a call into the guest, so nothing stays locked. svcExitThread ends a
// thread the same way.
volatile int g_rt_unwind;
// (g_threads, above: every thread of this boot, g_klock)

void rt_unwind_point(void) {
    if (__builtin_expect(g_rt_unwind, 0) && t_cur) longjmp(t_cur->unwind, 1);
}

static void *thread_main(void *arg) {
    KThread *t = arg;
    t_cur = t;
    plat_thread_guest();
    if (t->is_main) plat_thread_perf_core(PLAT_PERF_GAME);  // (the game's frame runs here)
    crash_handler_install();
    rt_set_fpcr(0);
    pthread_mutex_lock(&g_klock);
    core_acquire(t);  // (cores, above: it runs when its core is free)
    pthread_mutex_unlock(&g_klock);
    if (!setjmp(t->unwind)) guest_call(&t->cpu, t->entry);
    pthread_mutex_lock(&g_klock);
    core_release(t);
    t->finished = true;
    kernel_signal(&t->obj);
    pthread_mutex_unlock(&g_klock);
    t_cur = NULL;
    return NULL;
}

static KThread *thread_new(uint64_t entry, uint64_t arg, uint64_t stack_top, int prio, int core) {
    KThread *t = calloc(1, sizeof *t);
    pthread_cond_init(&t->cond, NULL);
    t->obj.type = KOBJ_THREAD;
    t->entry = entry;
    t->prio = prio;
    t->core = core < 0 ? 0 : core;  // (-2: the process's default core, 0)
    t->id = next_thread_id++;
    t->cpu.x[0] = arg;
    t->cpu.sp = stack_top & ~15ull;
    t->cpu.excl_addr = ~0ull;
    t->tlr = tls_next;
    tls_next += 0x200;
    t->cpu.tpidrro = t->tlr;
    t->cpu.thread = t;
    pthread_mutex_lock(&g_klock);
    t->anext = g_threads;
    g_threads = t;
    pthread_mutex_unlock(&g_klock);
    return t;
}

// Joins the host threads of guest threads that have ended. Until then an ended thread's stack is freed but a small
// piece of it stays mapped, so the 256 MB hole it leaves is too small for the next stack and every new thread takes
// fresh address space. The game starts about 8 threads per course; on iOS, whose address space is far smaller than
// macOS's, the threads of a session's 11th course could no longer be created and the course never came (a black
// screen with the map's music, 2026-11-01).
static void threads_reap(void) {
    KThread *done[64];
    int n = 0;
    pthread_mutex_lock(&g_klock);
    for (KThread *t = g_threads; t && n < 64; t = t->anext)
        if (t->started && t->finished && !t->joined) t->joined = true, done[n++] = t;
    pthread_mutex_unlock(&g_klock);
    for (int i = 0; i < n; i++) pthread_join(done[i]->host, NULL);  // (past `finished`: only its return is left)
}

static void thread_start(KThread *t) {
    threads_reap();
    pthread_attr_t attr;
    pthread_attr_init(&attr);
#ifndef _WIN32
    pthread_attr_setstacksize(&attr, 256ull << 20);  // guest recursion runs on the host stack
#endif
    // (Windows: the exe's default stack, 256 MB reserved, committed as it grows - the Makefile's --stack. A size set
    // here is committed whole by winpthreads' _beginthreadex: 29 guest threads held 7.4 GB of commit for 1.3 MB used.)
    t->started = true;
    int err = pthread_create(&t->host, &attr, thread_main, t);
    if (err) {
        t->started = false;
        LOG("[kernel] thread %llu (entry %llx) could not be started: %s\n", (unsigned long long)t->id,
            (unsigned long long)t->entry, strerror(err));
    }
    pthread_attr_destroy(&attr);
}

KThread *kernel_create_main_thread(uint64_t entry, uint64_t stack_size, int prio) {
    uint64_t stack = STACK_BASE + STACK_SIZE - ((stack_size + 0xFFFF) & ~0xFFFFull);
    region_add(stack, stack_size, 0xB, 3);
    KThread *t = thread_new(entry, 0, stack + stack_size, prio, 0);
    t->is_main = true;
    t->handle = kernel_new_handle(&t->obj);
    return t;
}

void kernel_run_main(KThread *t, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
    t->cpu.x[0] = x0; t->cpu.x[1] = x1; t->cpu.x[2] = x2; t->cpu.x[3] = x3;
    thread_start(t);  // the host main thread goes on to run the window event loop
}

uint32_t kernel_current_thread_handle(void) { return t_cur ? t_cur->handle : 0; }
Cpu *kernel_current_cpu(void) { return t_cur ? &t_cur->cpu : NULL; }
KThread *kernel_current_thread(void) { return t_cur; }

// A service about to wait in the host (a socket or TLS wait in runtime/services/bsd.c, ssl.c; the present's pacing
// sleep and drawable wait, runtime/nvn/objects.c): the calling guest thread gives its core up meanwhile, as a wait in
// the kernel does, so the other threads of that core run. (SMM2's render thread paces itself only by presenting:
// holding its core through the present's sleep, it left that core's WorkerMgr workers of worse priority almost no
// time; one woken holding the workers' message queue lock never ran, and the sound worker waiting for that lock
// stopped the game - 100 Mario: a sound after a miss, then silence and a course that never came back.)
void kernel_host_wait_begin(void) {
    if (!t_cur) return;
    pthread_mutex_lock(&g_klock);
    core_release(t_cur);
    pthread_mutex_unlock(&g_klock);
}

void kernel_host_wait_end(void) {
    if (!t_cur) return;
    pthread_mutex_lock(&g_klock);
    core_acquire(t_cur);
    pthread_mutex_unlock(&g_klock);
}

// ------------------------------------------------------------------ mutex / condvar (Horizon semantics)
// Mutex word: owner handle | WAITERS_BIT. Waiting threads sleep on the global cond and are handed ownership.

static uint32_t *u32p(uint64_t a) { return (uint32_t *)(uintptr_t)a; }

// Try to take mutex `m` for `tag`, or mark it contended. Returns true if acquired. Uses CAS so a
// concurrent user-space unlock (owner storing 0) is never overwritten.
static bool mutex_acquire_or_mark(uint64_t m, uint32_t tag) {
    for (;;) {
        uint32_t v = __atomic_load_n(u32p(m), __ATOMIC_SEQ_CST);
        if (v == 0) {
            if (__atomic_compare_exchange_n(u32p(m), &v, tag, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return true;
        } else {
            if ((v & WAITERS_BIT) ||
                __atomic_compare_exchange_n(u32p(m), &v, v | WAITERS_BIT, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                return false;
        }
    }
}

// Pick a thread waiting on mutex `addr` and give it ownership. Caller holds g_klock.
static void mutex_release(uint64_t addr) {
    KThread *next = NULL;
    int count = 0;
    for (KThread *t = g_waitlist; t; t = t->wnext) {
        if (t->wait_kind == WAIT_MUTEX && t->wait_addr == addr) {
            if (!next || t->prio < next->prio) next = t;
            count++;
        }
    }
    if (!next) {
        __atomic_store_n(u32p(addr), 0, __ATOMIC_SEQ_CST);
        return;
    }
    __atomic_store_n(u32p(addr), next->handle | (count > 1 ? WAITERS_BIT : 0), __ATOMIC_SEQ_CST);
    next->wait_kind = WAIT_NONE;
    next->wait_result = R_OK;
    wake(next);
}

KThread *g_waitlist;

static void waitlist_add(KThread *t) { t->wnext = g_waitlist; g_waitlist = t; }
static void waitlist_remove(KThread *t) {
    for (KThread **p = &g_waitlist; *p; p = &(*p)->wnext)
        if (*p == t) { *p = t->wnext; return; }
}

// Block until wait_kind is cleared by a waker, timeout, or cancel. Caller holds g_klock.
static uint32_t block_current(int64_t timeout_ns) {
    KThread *t = t_cur;
    struct timespec ts;
    if (timeout_ns >= 0) deadline(&ts, timeout_ns);
    waitlist_add(t);
    while (t->wait_kind != WAIT_NONE) {
        if (g_rt_unwind) {  // reboot: give up the wait (the thread unwinds when its svc returns)
            t->wait_kind = WAIT_NONE;
            t->wait_result = R_CANCELLED;
            break;
        }
        if (t->cancel) {
            t->cancel = false;
            t->wait_kind = WAIT_NONE;
            t->wait_result = R_CANCELLED;
            break;
        }
        bool ok = kwait(timeout_ns, &ts);
        if (t->wait_kind == WAIT_NONE) break;  // (woken as the deadline passed: the waker's result, and mutex, stand)
        if (!ok) {
            t->wait_kind = WAIT_NONE;
            t->wait_result = R_TIMEOUT;
            break;
        }
    }
    waitlist_remove(t);
    return t->wait_result;
}

static uint32_t svc_arbitrate_lock(uint32_t owner, uint64_t addr, uint32_t tag) {
    pthread_mutex_lock(&g_klock);
    if (owner == t_cur->handle) {  // (it waits on itself, as on Horizon: name the self-deadlock, once per mutex)
        static uint64_t logged[16];
        static int nlogged;
        bool seen = false;
        for (int i = 0; i < nlogged; i++) seen |= logged[i] == addr;
        if (!seen && nlogged < 16) {
            logged[nlogged++] = addr;
            LOG("[kernel] guest locks a mutex it already owns (addr %llx lr %llx)\n", (unsigned long long)addr,
                (unsigned long long)t_cur->cpu.x[30]);
        }
    }
    uint32_t v = __atomic_load_n(u32p(addr), __ATOMIC_SEQ_CST);
    if (v != (owner | WAITERS_BIT)) {
        pthread_mutex_unlock(&g_klock);
        return R_OK;
    }
    KThread *t = t_cur;
    t->wait_kind = WAIT_MUTEX;
    t->wait_addr = addr;
    t->wait_tag = tag;
    uint32_t r = block_current(-1);
    pthread_mutex_unlock(&g_klock);
    return r == R_CANCELLED ? R_OK : r;
}

static uint32_t svc_arbitrate_unlock(uint64_t addr) {
    pthread_mutex_lock(&g_klock);
    mutex_release(addr);
    pthread_mutex_unlock(&g_klock);
    return R_OK;
}

static uint32_t svc_wait_process_wide_key(uint64_t mutex, uint64_t key, uint32_t tag, int64_t timeout) {
    pthread_mutex_lock(&g_klock);
    KThread *t = t_cur;
    mutex_release(mutex);
    t->wait_kind = WAIT_CONDVAR;
    t->wait_addr = key;
    t->wait_mutex = mutex;
    t->wait_tag = tag;
    __atomic_store_n(u32p(key), 1, __ATOMIC_SEQ_CST);
    uint32_t r = block_current(timeout);
    // Only a signalled wait (R_OK) returns holding the mutex. Timed out or cancelled, it returns without it, as on
    // Horizon: the SDK locks it again itself on 0xEA01 (nn::os TimedWait), so taking it here made that lock wait on
    // its own thread (the Co-op search freeze). The thread is off the waiters of the condition variable and of the
    // mutex (block_current); a waiters bit it leaves on the mutex word only sends the owner's unlock through
    // ArbitrateUnlock.
    pthread_mutex_unlock(&g_klock);
    return r;
}

static void svc_signal_process_wide_key(uint64_t key, int32_t count) {
    pthread_mutex_lock(&g_klock);
    int woken = 0;
    bool any_left = false;
    for (;;) {
        if (count > 0 && woken >= count) break;
        KThread *best = NULL;
        for (KThread *t = g_waitlist; t; t = t->wnext)
            if (t->wait_kind == WAIT_CONDVAR && t->wait_addr == key && (!best || t->prio < best->prio)) best = t;
        if (!best) break;
        woken++;
        // the woken thread must reacquire its mutex
        uint64_t m = best->wait_mutex;
        best->wait_result = R_OK;
        if (mutex_acquire_or_mark(m, best->wait_tag)) {
            best->wait_kind = WAIT_NONE;
            wake(best);
        } else {
            best->wait_kind = WAIT_MUTEX;
            best->wait_addr = m;
        }
    }
    for (KThread *t = g_waitlist; t; t = t->wnext)
        if (t->wait_kind == WAIT_CONDVAR && t->wait_addr == key) any_left = true;
    if (!any_left) __atomic_store_n(u32p(key), 0, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(&g_klock);
}

// ------------------------------------------------------------------ address arbiter
enum { ARB_WAIT_LESS = 0, ARB_DEC_WAIT_LESS = 1, ARB_WAIT_EQ = 2 };
enum { ARB_SIGNAL = 0, ARB_SIGNAL_INC_EQ = 1, ARB_SIGNAL_MOD_EQ = 2 };

static uint32_t svc_wait_for_address(uint64_t addr, uint32_t type, int32_t value, int64_t timeout) {
    pthread_mutex_lock(&g_klock);
    int32_t cur = (int32_t)__atomic_load_n(u32p(addr), __ATOMIC_SEQ_CST);
    bool wait;
    if (type == ARB_WAIT_LESS) wait = cur < value;
    else if (type == ARB_DEC_WAIT_LESS) {
        wait = cur < value;
        if (wait) __atomic_store_n(u32p(addr), (uint32_t)(cur - 1), __ATOMIC_SEQ_CST);
    } else if (type == ARB_WAIT_EQ) wait = cur == value;
    else { pthread_mutex_unlock(&g_klock); return R_INVALID_ENUM; }
    if (!wait) { pthread_mutex_unlock(&g_klock); return R_INVALID_STATE; }
    if (timeout == 0) { pthread_mutex_unlock(&g_klock); return R_TIMEOUT; }
    t_cur->wait_kind = WAIT_ARBITER;
    t_cur->wait_addr = addr;
    uint32_t r = block_current(timeout);
    pthread_mutex_unlock(&g_klock);
    return r;
}

static int arbiter_wake(uint64_t addr, int32_t count) {
    int woken = 0;
    for (KThread *t = g_waitlist; t; t = t->wnext) {
        if (count > 0 && woken >= count) break;
        if (t->wait_kind == WAIT_ARBITER && t->wait_addr == addr) {
            t->wait_kind = WAIT_NONE;
            t->wait_result = R_OK;
            wake(t);
            woken++;
        }
    }
    return woken;
}

static uint32_t svc_signal_to_address(uint64_t addr, uint32_t type, int32_t value, int32_t count) {
    pthread_mutex_lock(&g_klock);
    uint32_t r = R_OK;
    int32_t cur = (int32_t)__atomic_load_n(u32p(addr), __ATOMIC_SEQ_CST);
    if (type == ARB_SIGNAL) {
        arbiter_wake(addr, count);
    } else if (type == ARB_SIGNAL_INC_EQ) {
        if (cur != value) r = R_INVALID_STATE;
        else { __atomic_store_n(u32p(addr), (uint32_t)(cur + 1), __ATOMIC_SEQ_CST); arbiter_wake(addr, count); }
    } else if (type == ARB_SIGNAL_MOD_EQ) {
        int waiting = 0;
        for (KThread *t = g_waitlist; t; t = t->wnext)
            if (t->wait_kind == WAIT_ARBITER && t->wait_addr == addr) waiting++;
        int32_t nv;
        if (count <= 0) nv = waiting > 0 ? value - 2 : value + 1;
        else nv = waiting == 0 ? value + 1 : (waiting <= count ? value - 1 : value);
        if (cur != value) r = R_INVALID_STATE;
        else { __atomic_store_n(u32p(addr), (uint32_t)nv, __ATOMIC_SEQ_CST); arbiter_wake(addr, count); }
    } else {
        r = R_INVALID_ENUM;
    }
    pthread_mutex_unlock(&g_klock);
    return r;
}

// ------------------------------------------------------------------ wait synchronization

static uint32_t svc_wait_synchronization(uint64_t handles_ptr, int32_t count, int64_t timeout, int32_t *index) {
    pthread_mutex_lock(&g_klock);
    struct timespec ts;
    if (timeout > 0) deadline(&ts, timeout);
    KThread *t = t_cur;
    uint32_t *hs = (uint32_t *)(uintptr_t)handles_ptr;
    uint32_t r;
    if (ENV("LARECOMP_VSYNC_BT")) {  // (debug) who waits for the display's vsync event: the game's frame loop
        extern uint32_t vi_vsync_handle(void);
        static int shown;
        for (int i = 0; i < count && shown < 2; i++)
            if (hs[i] && hs[i] == vi_vsync_handle()) {
                shown++;
                LOG("[vsync-bt] wait on vsync (%d handles, timeout %lld) lr %llx:\n", count, (long long)timeout,
                    (unsigned long long)(t ? t->cpu.x[30] : 0));
                plat_print_backtrace();
            }
    }
    for (;;) {
        for (int i = 0; i < count; i++) {
            KObject *o = handle_get(hs[i]);
            if (!o) { r = R_INVALID_HANDLE; goto out; }
            if (o->signaled) { *index = i; r = R_OK; goto out; }
        }
        if (t->cancel) { t->cancel = false; r = R_CANCELLED; goto out; }
        if (g_rt_unwind) { r = R_CANCELLED; goto out; }
        if (timeout == 0) { r = R_TIMEOUT; goto out; }
        t->in_sync_wait = true;
        t->snext = g_syncwaiters;
        g_syncwaiters = t;
        bool ok = kwait(timeout < 0 ? -1 : timeout, &ts);
        for (KThread **p = &g_syncwaiters; *p; p = &(*p)->snext)
            if (*p == t) { *p = t->snext; break; }
        t->in_sync_wait = false;
        if (!ok) { r = R_TIMEOUT; goto out; }
    }
out:
    pthread_mutex_unlock(&g_klock);
    return r;
}

// ------------------------------------------------------------------ debug output
static void debug_string(uint64_t p, uint64_t len) {
    fprintf(stderr, "[guest] %.*s", (int)len, (const char *)(uintptr_t)p);
    if (len && ((const char *)(uintptr_t)p)[len - 1] != '\n') fputc('\n', stderr);
}

// ------------------------------------------------------------------ SVC dispatch
static int trace_svc = -1;

static void svc_impl(Cpu *c, uint32_t imm, uint64_t pc);

static _Atomic uint64_t svc_wait_ns[32][0x80], svc_calls[32][0x80];
static int prof_svc = -1;

static void svc_entry(Cpu *c, uint32_t imm, uint64_t pc);
void rt_svc(Cpu *c, uint32_t imm, uint64_t pc) {
    rt_unwind_point();
    if (t_cur) {
        t_cur->last_svc = imm | 0x100;  // (0x100: inside it)
        if (!cores_off && t_cur->core >= 0) {  // (a better-priority thread waiting for this core: it goes first)
            pthread_mutex_lock(&g_klock);
            core_check(t_cur);
            pthread_mutex_unlock(&g_klock);
        }
    }
    svc_entry(c, imm, pc);
    if (t_cur) t_cur->last_svc &= 0xFF;
    rt_unwind_point();
}

// Every guest thread: where it is and what it waits for (a hang: SIGUSR1, or the SIGTERM that ends a stuck run).
// Best effort: no lock is taken (it may be called from a signal handler while a thread holds g_klock).
void kernel_dump_threads(void) {
    LOG("[threads] guest threads:\n");
    for (KThread *t = g_threads; t; t = t->anext) {
        if (!t->started || t->finished) continue;
        LOG("[threads] %llu h%x prio %d core %d: %s svc %02x wait %d addr %llx sync %d | lr %llx frames", (unsigned long long)t->id,
            t->handle, t->prio, t->core, (t->last_svc & 0x100) ? "in" : "after", t->last_svc & 0xFF, t->wait_kind,
            (unsigned long long)t->wait_addr, t->in_sync_wait, (unsigned long long)t->cpu.x[30]);
        uint64_t fp = t->cpu.x[29];
        for (int i = 0; i < 12 && fp >= GUEST_LO && fp < GUEST_HI && !(fp & 7); i++) {
            uint64_t next = *(uint64_t *)(uintptr_t)fp;
            LOG(" %llx", (unsigned long long)*(uint64_t *)(uintptr_t)(fp + 8));
            if (next <= fp) break;
            fp = next;
        }
        LOG("\n");
    }
}

static void svc_entry(Cpu *c, uint32_t imm, uint64_t pc) {
    if (prof_svc < 0) prof_svc = ENV("LARECOMP_PROF_SVC") != NULL;
    if (prof_svc && imm < 0x80) {
        uint64_t a0 = c->x[0], a1 = c->x[1], a2 = c->x[2], a3 = c->x[3], lr = c->x[30];
        uint32_t h0 = imm == 0x18 && a2 ? *(uint32_t *)(uintptr_t)a1 : 0;
        uint64_t t0 = plat_now_ns();
        svc_impl(c, imm, pc);
        uint64_t dt = plat_now_ns() - t0;
        static _Atomic int nslow;
        if (((t_cur && t_cur->id == 80 && (imm == 0x18 || imm == 0x34)) || (dt > 10000000 && imm != 0x0b && imm != 0x1c)) && nslow < 20000) {
            nslow++;
            LOG("[slow] t%llu svc%02x %llums a=%llx,%llx,%llx,%llx h0=%x lr=%llx\n", (unsigned long long)(t_cur ? t_cur->id : 0), imm,
                (unsigned long long)(dt / 1000000), (unsigned long long)a0, (unsigned long long)a1, (unsigned long long)a2, (unsigned long long)a3, h0, (unsigned long long)lr);
        }
        unsigned tid = t_cur ? (unsigned)(t_cur->id & 31) : 31;
        svc_wait_ns[tid][imm] += dt;
        svc_calls[tid][imm]++;
        static _Atomic uint64_t last;
        uint64_t now = plat_now_ns();
        if (now - last > 2000000000ull) {
            last = now;
            for (int t = 0; t < 32; t++) {
                int any = 0;
                for (int i = 0; i < 0x80; i++)
                    if (svc_calls[t][i]) {
                        if (!any) { LOG("[svcprof] t%d", t); any = 1; }
                        LOG(" %02x:%llu/%llums", i, (unsigned long long)svc_calls[t][i], (unsigned long long)(svc_wait_ns[t][i] / 1000000));
                        svc_calls[t][i] = 0; svc_wait_ns[t][i] = 0;
                    }
                if (any) LOG("\n");
            }
        }
        return;
    }
    if (trace_svc < 0) trace_svc = getenv("LARECOMP_TRACE_SVC") != NULL;
    if (!trace_svc) return svc_impl(c, imm, pc);
    uint64_t in[4] = {c->x[0], c->x[1], c->x[2], c->x[3]};
    svc_impl(c, imm, pc);
    LOG("[svc] %02x(%llx, %llx, %llx, %llx) -> %llx %llx %llx  @%llx\n", imm, in[0], in[1], in[2], in[3], c->x[0],
        c->x[1], c->x[2], pc);
}

static void svc_impl(Cpu *c, uint32_t imm, uint64_t pc) {
    uint64_t *x = c->x;
    switch (imm) {
    case 0x01: {  // SetHeapSize
        uint64_t size = x[1];
        if (size > HEAP_MAX) { x[0] = R_OUT_OF_RESOURCE; break; }
        heap_size = size;
        region_remove(HEAP_BASE);
        if (size) region_add(HEAP_BASE, size, 5, 3);
        x[0] = R_OK;
        x[1] = HEAP_BASE;
        break;
    }
    case 0x02: case 0x03: x[0] = R_OK; break;  // SetMemoryPermission / SetMemoryAttribute
    case 0x04:  // MapMemory(dst, src, size): src is inaccessible while mapped, so copying is equivalent
        memcpy((void *)x[0], (void *)x[1], x[2]);
        region_add(x[0], x[2], 0xB, 3);
        x[0] = R_OK;
        break;
    case 0x05:  // UnmapMemory(dst, src, size): copy back
        memcpy((void *)x[1], (void *)x[0], x[2]);
        region_remove(x[0]);
        x[0] = R_OK;
        break;
    case 0x06:  // QueryMemory(out_info, _, addr)
        query_memory(x[2], x[0]);
        x[0] = R_OK;
        x[1] = 0;
        break;
    case 0x07: LOG("ExitProcess\n"); exit(0);
    case 0x08: {  // CreateThread(_, entry, arg, stack_top, prio, core)
        KThread *t = thread_new(x[1], x[2], x[3], (int)x[4], (int)(int32_t)x[5]);
        t->handle = kernel_new_handle(&t->obj);
        LOG("[kernel] CreateThread entry=%llx arg=%llx stack=%llx prio=%d core=%d -> %x\n", x[1], x[2], x[3], (int)x[4], (int)(int32_t)x[5], t->handle);
        x[0] = R_OK;
        x[1] = t->handle;
        break;
    }
    case 0x09: {  // StartThread
        KObject *o = handle_get((uint32_t)x[0]);
        if (!o || o->type != KOBJ_THREAD) { x[0] = R_INVALID_HANDLE; break; }
        thread_start((KThread *)o);  // (it runs once its core is free: cores, above)
        x[0] = R_OK;
        break;
    }
    case 0x0A: longjmp(t_cur->unwind, 1);  // ExitThread: back to thread_main, which signals the thread object
    case 0x0B: {  // SleepThread (in slices of at most 50 ms: a reboot doesn't wait out a long sleep)
        int64_t ns = (int64_t)x[0];
        pthread_mutex_lock(&g_klock);
        if (ns <= 0) {  // yield: to a waiting thread of the same or better priority on this core
            KThread *w = t_cur && t_cur->core >= 0 ? core_best_waiter(t_cur->core) : NULL;
            if (w && w->prio <= t_cur->prio) { core_release(t_cur); core_acquire(t_cur); }
            pthread_mutex_unlock(&g_klock);
            if (!w) sched_yield();
            break;
        }
        core_release(t_cur);
        pthread_mutex_unlock(&g_klock);
        for (uint64_t end = plat_now_ns() + (uint64_t)ns, now; !g_rt_unwind && (now = plat_now_ns()) < end;) {
            uint64_t d = end - now < 50000000 ? end - now : 50000000;
            plat_sleep_until_ns(now + d);  // (not nanosleep: on Windows it may wake on the 15.6 ms scheduler tick)
            g_blocked_ns += plat_now_ns() - now;
        }
        pthread_mutex_lock(&g_klock);
        core_acquire(t_cur);
        pthread_mutex_unlock(&g_klock);
        break;
    }
    case 0x0C: {  // GetThreadPriority(_, handle)
        KObject *o = handle_get((uint32_t)x[1]);
        x[0] = o ? R_OK : R_INVALID_HANDLE;
        x[1] = o ? (uint64_t)((KThread *)o)->prio : 0;
        break;
    }
    case 0x0D: {  // SetThreadPriority
        KObject *o = handle_get((uint32_t)x[0]);
        if (o) ((KThread *)o)->prio = (int)x[1];
        x[0] = o ? R_OK : R_INVALID_HANDLE;
        break;
    }
    case 0x0E: {  // GetThreadCoreMask(_, _, handle)
        KObject *o = handle_get((uint32_t)x[2]);
        x[0] = o ? R_OK : R_INVALID_HANDLE;
        KThread *kt = (KThread *)o;
        x[1] = o ? (uint64_t)(kt->core >= 0 ? kt->core : 0) : 0;
        x[2] = o ? (kt->core >= 0 ? 1ull << kt->core : 0x7) : 0;
        break;
    }
    case 0x0F: {  // SetThreadCoreMask(handle, ideal core, affinity mask): one core = pinned there, several = free
        KObject *o = handle_get((uint32_t)x[0]);
        if (!o || o->type != KOBJ_THREAD) { x[0] = R_INVALID_HANDLE; break; }
        KThread *kt = (KThread *)o;
        int ideal = (int)(int32_t)x[1];
        int core = x[2] ? core_of_mask(x[2]) : ideal >= 0 ? ideal : kt->core;
        if (ENV("LARECOMP_LOG_CORES"))
            LOG("[kernel] SetThreadCoreMask thread %llu ideal %d mask %llx -> core %d\n", (unsigned long long)kt->id, ideal,
                (unsigned long long)x[2], core);
        pthread_mutex_lock(&g_klock);
        core_move(kt, core);
        pthread_mutex_unlock(&g_klock);
        x[0] = R_OK;
        break;
    }
    case 0x10: x[0] = t_cur->core >= 0 ? t_cur->core : 0; break;  // GetCurrentProcessorNumber
    case 0x11: case 0x12: case 0x17: {  // SignalEvent / ClearEvent / ResetSignal
        pthread_mutex_lock(&g_klock);
        KObject *o = handle_get((uint32_t)x[0]);
        if (!o) x[0] = R_INVALID_HANDLE;
        else {
            KObject *ev = o->type == KOBJ_EVENT ? o : NULL;
            if (!ev) x[0] = R_INVALID_HANDLE;
            else {
                if (imm == 0x11) kernel_signal(ev);
                else if (imm == 0x17 && !ev->signaled) { x[0] = R_INVALID_STATE; pthread_mutex_unlock(&g_klock); break; }
                else ev->signaled = false;
                x[0] = R_OK;
            }
        }
        pthread_mutex_unlock(&g_klock);
        break;
    }
    case 0x13: {  // MapSharedMemory(handle, addr, size, perm)
        KObject *o = handle_get((uint32_t)x[0]);
        if (!o || o->type != KOBJ_SHMEM) { x[0] = R_INVALID_HANDLE; break; }
        KSharedMem *s = (KSharedMem *)o;
        memset((void *)x[1], 0, x[2]);
        s->guest_addr = x[1];  // HLE services write straight into the guest's mapping
        region_add(x[1], x[2], 6, 3);
        if (s->on_map) s->on_map(s);
        x[0] = R_OK;
        break;
    }
    case 0x14: region_remove(x[1]); x[0] = R_OK; break;  // UnmapSharedMemory
    case 0x15: {  // CreateTransferMemory(_, addr, size, perm)
        KTransferMem *t = calloc(1, sizeof *t);
        t->obj.type = KOBJ_TMEM;
        t->addr = x[1];
        t->size = x[2];
        x[0] = R_OK;
        x[1] = kernel_new_handle(&t->obj);
        break;
    }
    case 0x16:  // CloseHandle
        pthread_mutex_lock(&g_klock);
        handle_close((uint32_t)x[0]);
        pthread_mutex_unlock(&g_klock);
        x[0] = R_OK;
        break;
    case 0x18: {  // WaitSynchronization(_, handles, count, timeout)
        int32_t idx = -1;
        x[0] = svc_wait_synchronization(x[1], (int32_t)x[2], (int64_t)x[3], &idx);
        x[1] = (uint32_t)idx;
        break;
    }
    case 0x19: {  // CancelSynchronization
        pthread_mutex_lock(&g_klock);
        KObject *o = handle_get((uint32_t)x[0]);
        if (o && o->type == KOBJ_THREAD) {
            ((KThread *)o)->cancel = true;
            wake((KThread *)o);
            x[0] = R_OK;
        } else x[0] = R_INVALID_HANDLE;
        pthread_mutex_unlock(&g_klock);
        break;
    }
    case 0x1A: x[0] = svc_arbitrate_lock((uint32_t)x[0], x[1], (uint32_t)x[2]); break;
    case 0x1B: x[0] = svc_arbitrate_unlock(x[0]); break;
    case 0x1C: x[0] = svc_wait_process_wide_key(x[0], x[1], (uint32_t)x[2], (int64_t)x[3]); break;
    case 0x1D: svc_signal_process_wide_key(x[0], (int32_t)x[1]); x[0] = R_OK; break;
    case 0x1E: x[0] = rt_ticks(); break;
    case 0x1F: {  // ConnectToNamedPort(_, name)
        uint32_t h = ipc_connect_named_port((const char *)(uintptr_t)x[1]);
        x[0] = h ? R_OK : R_NOT_FOUND;
        x[1] = h;
        break;
    }
    case 0x21: x[0] = ipc_request(c, (uint32_t)x[0]); break;  // SendSyncRequest
    case 0x22: {  // SendSyncRequestWithUserBuffer(buf, size, handle)
        uint64_t saved = c->tpidrro;
        c->tpidrro = x[0];
        x[0] = ipc_request(c, (uint32_t)x[2]);
        c->tpidrro = saved;
        break;
    }
    case 0x24: x[0] = R_OK; x[1] = 0x81; break;  // GetProcessId
    case 0x25: {  // GetThreadId(_, handle)
        KObject *o = handle_get((uint32_t)x[1]);
        x[0] = o ? R_OK : R_INVALID_HANDLE;
        x[1] = o ? ((KThread *)o)->id : 0;
        break;
    }
    case 0x26:  // Break
        if (x[0] & 0x80000000u) { LOG("[kernel] Break notification %llx\n", x[0]); x[0] = R_OK; break; }
        if (x[2] == 4 && x[1] >= GUEST_LO && x[1] < GUEST_HI) {  // (an nn::Result: module 2000 + n - description)
            uint32_t r = *(uint32_t *)(uintptr_t)x[1];
            LOG("[kernel] svcBreak result %#x (%04u-%04u)\n", r, 2000 + (r & 0x1FF), (r >> 9) & 0x1FFF);
        }
        FATAL("svcBreak(reason=%llx, info=%llx, size=%llx) at %llx\n", x[0], x[1], x[2], pc);
    case 0x27: debug_string(x[0], x[1]); x[0] = R_OK; break;
    case 0x29: {  // GetInfo(_, id0, handle, id1)
        uint32_t id0 = (uint32_t)x[1];
        uint64_t v = 0;
        uint32_t r = R_OK;
        switch (id0) {
        case 0: v = 0xF; break;
        case 1: v = 0xFFFFFFFFFFFFFFFFull; break;
        case 2: v = ALIAS_BASE; break;
        case 3: v = ALIAS_SIZE; break;
        case 4: v = HEAP_BASE; break;
        case 5: v = HEAP_MAX; break;
        case 6: case 21: v = 0xCD500000ull; break;  // application memory (3.2 GB, as on hardware)
        case 7: case 22: v = heap_size + 0x4000000; break;
        case 8: v = 0; break;
        case 9: v = 0; break;
        case 11: v = ((uint64_t)arc4random() << 32) | arc4random(); break;
        case 12: v = GUEST_LO; break;
        case 13: v = GUEST_HI - GUEST_LO; break;
        case 14: v = STACK_BASE; break;
        case 15: v = STACK_SIZE; break;
        case 16: case 17: v = 0; break;
        case 18: v = GAME_TITLE_ID; break;  // program id
        case 20: v = 0; break;
        default: r = R_INVALID_ENUM; LOG("[kernel] GetInfo unknown id %u/%llu\n", id0, x[3]);
        }
        x[0] = r;
        x[1] = v;
        break;
    }
    case 0x2C:  // MapPhysicalMemory(addr, size)
        memset((void *)x[0], 0, x[1]);
        region_add(x[0], x[1], 0x7, 3);
        x[0] = R_OK;
        break;
    case 0x2D:  // UnmapPhysicalMemory
        region_remove(x[0]);
        x[0] = R_OK;
        break;
    case 0x34: x[0] = svc_wait_for_address(x[0], (uint32_t)x[1], (int32_t)x[2], (int64_t)x[3]); break;
    case 0x35: x[0] = svc_signal_to_address(x[0], (uint32_t)x[1], (int32_t)x[2], (int32_t)x[3]); break;
    case 0x45: {  // CreateEvent -> w1 writable, w2 readable
        KObject *ev = calloc(1, sizeof *ev);
        ev->type = KOBJ_EVENT;
        x[0] = R_OK;
        x[1] = kernel_new_handle(ev);
        x[2] = kernel_new_handle(ev);
        if (ENV("LARECOMP_PROF_SVC")) LOG("[evt] guest w=%llx r=%llx lr=%llx\n", (unsigned long long)x[1], (unsigned long long)x[2], (unsigned long long)x[30]);
        break;
    }
    default:
        FATAL("unimplemented svc 0x%x at %llx (x0=%llx x1=%llx x2=%llx)\n", imm, pc, x[0], x[1], x[2]);
    }
}

// Reboot, step 1: stop every guest thread (see rt_unwind_point) and join it. `idle` keeps the window responsive.
void kernel_stop_threads(void (*idle)(void)) {
    g_rt_unwind = 1;
    uint64_t t0 = plat_now_ns(), logged = t0;
    for (;;) {
        int live = 0;
        pthread_mutex_lock(&g_klock);
        for (KThread *t = g_threads; t; t = t->anext)
            if (t->started && !t->finished) { live++; wake(t); }
        pthread_cond_broadcast(&g_nothread_cond);
        pthread_mutex_unlock(&g_klock);
        if (!live) break;
        uint64_t now = plat_now_ns();
        if (now - logged > 3000000000ull) {  // (a thread that never reaches a safe point: who and where)
            logged = now;
            LOG("[reboot] still waiting for %d guest threads after %llums:\n", live, (unsigned long long)((now - t0) / 1000000));
            for (KThread *t = g_threads; t; t = t->anext)
                if (t->started && !t->finished)
                    LOG("[reboot]   thread %llu (entry %llx) pc %llx lr %llx wait %d sync %d\n", (unsigned long long)t->id,
                        (unsigned long long)t->entry, (unsigned long long)t->cpu.pc, (unsigned long long)t->cpu.x[30],
                        t->wait_kind, t->in_sync_wait);
        }
        if (idle) idle();
        usleep(2000);
    }
    int n = 0;
    for (KThread *t = g_threads; t; t = t->anext)
        if (t->started && !t->joined) { pthread_join(t->host, NULL); n++; }
    LOG("[reboot] %d guest threads stopped in %llums\n", n, (unsigned long long)((plat_now_ns() - t0) / 1000000));
}

// Reboot, step 2 (threads stopped): a fresh kernel. Kernel objects are leaked rather than freed: host statics
// can still point at some (vi.c's vsync event, signalled by its host timer thread).
void kernel_reset(void) {
    pthread_mutex_lock(&g_klock);
    for (KThread *t = g_threads, *next; t; t = next) {
        next = t->anext;
        pthread_cond_destroy(&t->cond);
        free(t);
    }
    g_threads = NULL;
    g_waitlist = NULL;
    g_syncwaiters = NULL;
    memset(handles, 0, sizeof handles);
    nregions = 0;
    heap_size = 0;
    tls_next = TLS_BASE;
    next_thread_id = 0x50;
    g_rt_unwind = 0;
    pthread_mutex_unlock(&g_klock);
}

void kernel_init(void) {
    LOG("[kernel] file system requests %s the emulated core%s%s\n", kernel_ipc_keeps_core() ? "keep" : "give up",
        kernel_ipc_keeps_core() ? " (RECOMP_IPC_KEEPS_CORE)" : "", kernel_ipc_stats() ? ", an [ipcstat] line every second" : "");
    // Reserve the heap, alias, stack, and TLS regions.
    region_add(TLS_BASE, TLS_SIZE, 0xC, 3);
    for (int i = 0; i < g_nmodules; i++) {
        Module *m = &g_modules[i];
        region_add(m->base + m->text_off, m->ro_off - m->text_off, 3, 5);
        region_add(m->base + m->ro_off, m->data_off - m->ro_off, 3, 1);
        region_add(m->base + m->data_off, m->size - m->data_off, 4, 3);
    }
}

KEvent *kernel_create_event_pair(uint32_t *w, uint32_t *r) {
    KObject *ev = calloc(1, sizeof *ev);
    ev->type = KOBJ_EVENT;
    *w = kernel_new_handle(ev);
    *r = kernel_new_handle(ev);
    if (ENV("LARECOMP_PROF_SVC")) { const char *s = plat_symbol((uint64_t)(uintptr_t)__builtin_return_address(0), NULL); LOG("[evt] hle w=%x r=%x from %s\n", *w, *r, s ? s : "?"); }
    return ev;
}

KSharedMem *kernel_create_shared_memory(uint64_t size, void (*on_map)(KSharedMem *), uint32_t *handle) {
    KSharedMem *s = calloc(1, sizeof *s);
    s->obj.type = KOBJ_SHMEM;
    s->size = size;
    s->on_map = on_map;
    *handle = kernel_new_handle(&s->obj);
    return s;
}
