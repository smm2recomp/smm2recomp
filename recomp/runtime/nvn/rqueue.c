// The render queue: rqueue.h.
// With the render thread on, a submission's command lists are run by a thread of our own, in order. A call of the
// NVN object layer (runtime/nvn/objects.c) that is not queued behind them first waits for that thread to be done
// with all of them (rq_drain) and then does its work on the caller's thread as before, so the backend is only ever
// in one thread at a time. Recording command buffers (runtime/nvn/cmdbuf.c) does not touch the backend and does not
// drain.
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../hle.h"
#include "../kernel.h"
#include "../platform.h"
#include "../settings.h"
#include "nvn.h"
#include "rqueue.h"

// What "default" picks: on, but off on Apple systems (the Metal backend has not been run with this thread).
bool rq_auto(void) {
#ifdef __APPLE__
    return false;
#else
    return true;
#endif
}

bool rq_resolve(int setting, bool *by_env) {
    const char *e = getenv("LARECOMP_RENDER_THREAD");
    bool env = e && *e;
    if (by_env) *by_env = env;
    if (env) return strcmp(e, "0") != 0;
    return setting == RT_ON ? true : setting == RT_OFF ? false : rq_auto();
}

bool rq_on(void) {
    static int on = -1;
    if (on < 0) {
        bool by_env;
        on = rq_resolve(g_settings.render_thread, &by_env);
        LOG("[rq] render thread %s (%s)\n",
            on ? "on: submissions run on it" : "off",
            by_env ? "LARECOMP_RENDER_THREAD" : g_settings.render_thread == RT_ON ? "settings: on" :
            g_settings.render_thread == RT_OFF ? "settings: off" : "settings: default");
    }
    return on;
}

// What nvnQueueSubmitCommands did itself: start the builds the lists will need, run them, check the scan
static void submit_now(const uint64_t *handles, int n) {
    backend_prefetch(handles, n);
    for (int i = 0; i < n; i++) backend_execute(handles[i]);
    renderer_prefetch_verify();
}

// One thing for the render thread: a submission's command lists (fn NULL: n handles in data), or a call (rq_call:
// fn(a, b, c, data) - data a copy of the caller's blob, NULL without one)
typedef struct Item {
    struct Item *next;
    RqFn fn;
    uint64_t a, b, c;
    int n;         // handles (a submission), or the blob's bytes (a call)
    bool present;  // (rq_present)
    const char *name;  // (the watchdog's line)
    uint64_t data[];
} Item;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv_work = PTHREAD_COND_INITIALIZER, cv_idle = PTHREAD_COND_INITIALIZER;
static Item *head, *tail;
static bool busy, started;       // (mx) the thread is running an item; the thread exists
static _Thread_local bool on_rt;  // this is the render thread
// (mx) totals for the log line
static uint64_t n_items, n_drains, n_waited, wait_ns, run_ns;
// (mx) submissions run so far (n_items: queued so far), and the GPU submission each one's work went out in
#define NSEQ 4096
static uint64_t n_done, done_seq[NSEQ];
static pthread_cond_t cv_done = PTHREAD_COND_INITIALIZER;
static uint64_t n_item_waits, item_wait_ns;
static const char *cur_name = "nothing";  // (mx) what the render thread is running, and since when
static uint64_t cur_t0, cur_n;
static int presents_pending;  // (mx) rq_present items queued or running
static uint64_t n_present_waits, present_wait_ns;
uint64_t renderer_fence_seq(void);

static void who_log(void);
// A caller's wait for the render thread (mx held), with a watchdog: a wait of 3 s says once who waits for what, what
// the render thread is doing and for how long, and lists the game's threads (kernel_dump_threads) - a stall then
// names its side: the render thread stuck inside an item, or idle with the caller never woken.
static void wait_cv(pthread_cond_t *cv, const char *who_waits, const char *for_what) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 3;
    if (pthread_cond_timedwait(cv, &mx, &ts) == 0) return;
    static int said;
    if (said++ < 6) {
        LOG("[rq] %s has waited 3 s for %s: %llu items queued, %llu run, %d present(s) pending; the render thread is %s%s (item %llu, for %.0f ms)\n",
            who_waits, for_what, (unsigned long long)n_items, (unsigned long long)n_done, presents_pending,
            busy ? "running " : "idle, last ran ", cur_name, (unsigned long long)cur_n, (plat_now_ns() - cur_t0) / 1e6);
        if (said == 1) {
            extern void kernel_dump_threads(void);
            pthread_mutex_unlock(&mx);
            kernel_dump_threads();
            pthread_mutex_lock(&mx);
        }
    }
}

extern __thread uint64_t g_blocked_ns;  // kernel.c: this thread's time blocked in waits / sleeps
static void *rq_main(void *arg) {
    (void)arg;
    on_rt = true;
    plat_thread_perf_core(PLAT_PERF_RENDER);
    for (;;) {
        pthread_mutex_lock(&mx);
        if (!head) {  // (idle, not the frame's work: vulkan/exec.c vk_pace_frame)
            uint64_t t0 = plat_now_ns();
            while (!head) pthread_cond_wait(&cv_work, &mx);
            g_blocked_ns += plat_now_ns() - t0;
        }
        // Everything queued is taken at once and run without coming back to the queue for each item. Each item is
        // still counted done as it finishes: a fence waits for its own item, not for the batch.
        Item *batch = head;
        head = tail = NULL;
        busy = true;
        cur_name = batch->fn ? batch->name : "a submission's lists";
        cur_t0 = plat_now_ns();
        cur_n = n_done + 1;
        pthread_mutex_unlock(&mx);
        while (batch) {
            Item *it = batch;
            batch = it->next;
            uint64_t t0 = plat_now_ns();
            bool present = it->present;
            if (it->fn) it->fn(it->a, it->b, it->c, it->n ? it->data : NULL);
            else submit_now(it->data, it->n);
            free(it);
            uint64_t dt = plat_now_ns() - t0;
            uint64_t seq = renderer_fence_seq();
            pthread_mutex_lock(&mx);
            run_ns += dt;
            __atomic_store_n(&n_done, n_done + 1, __ATOMIC_RELEASE);  // (rq_done_item reads it without mx)
            done_seq[n_done % NSEQ] = seq;
            if (present) presents_pending--;
            pthread_cond_broadcast(&cv_done);
            if (batch) {
                cur_name = batch->fn ? batch->name : "a submission's lists";
                cur_t0 = plat_now_ns();
                cur_n = n_done + 1;
            } else if (!head) {
                busy = false;
                pthread_cond_broadcast(&cv_idle);
            }
            pthread_mutex_unlock(&mx);
        }
    }
    return NULL;
}

// (mx held) the thread, on first use
static void start_thread(void) {
    if (started) return;
    started = true;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 8u << 20);  // (the lists were run on guest threads' stacks, megabytes deep)
    pthread_t th;
    if (pthread_create(&th, &at, rq_main, NULL)) FATAL("[rq] cannot start the render thread\n");
    pthread_attr_destroy(&at);
    pthread_detach(th);
    LOG("[rq] render thread started\n");
}
// (mx held) it at the queue's end. The queue holds at most RQ_CAP items not yet run: a caller that finds it full waits
// for the render thread, so a game thread that gets ahead of it does not pile up memory.
#define RQ_CAP 0x1000
static void enqueue(Item *it) {
    start_thread();
    while (n_items - n_done >= RQ_CAP) wait_cv(&cv_done, "a queued call", "room in the queue");
    it->next = NULL;
    if (tail) tail->next = it; else head = it;
    tail = it;
    // every 4000 items: how much of the render thread's time the callers still spent waiting for it
    if (++n_items % 4000 == 0) {
        LOG("[rq] %llu items: the render thread ran them for %.0f ms; %llu of %llu object calls waited for all of it, %.0f ms; "
            "fences waited for their submission %llu times, %.0f ms; presents waited for the one before %llu times, %.0f ms\n",
            (unsigned long long)n_items, run_ns / 1e6, (unsigned long long)n_waited, (unsigned long long)n_drains, wait_ns / 1e6,
            (unsigned long long)n_item_waits, item_wait_ns / 1e6, (unsigned long long)n_present_waits, present_wait_ns / 1e6);
        who_log();
    }
    pthread_cond_signal(&cv_work);
}

// Without the render thread the backend runs on the calling guest thread, and the submitting thread's emulated core
// is free while it translates (objects.c nvnQueueSubmitCommands; as it was already through the present's wait):
// another guest thread of that core can then call into the backend too (a texture or pool finalised, a mapped range flushed: rq_call),
// and the backend has no lock of its own (texture dead lists, alias table, vertex cache, pool tables). So the three
// direct paths below take one recursive lock (a backend call made from inside a submission takes it again). nvnSyncWait
// does not take it (it touches only the sequence numbers): a thread waiting for the GPU does not wait for a translation.
static pthread_mutex_t g_backend_mx;
static pthread_once_t g_backend_once = PTHREAD_ONCE_INIT;
static void backend_mx_init(void) {
    pthread_mutexattr_t at;
    pthread_mutexattr_init(&at);
    pthread_mutexattr_settype(&at, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_backend_mx, &at);
    pthread_mutexattr_destroy(&at);
}
static void backend_lock(void) { pthread_once(&g_backend_once, backend_mx_init); pthread_mutex_lock(&g_backend_mx); }
static void backend_unlock(void) { pthread_mutex_unlock(&g_backend_mx); }

void rq_submit(const uint64_t *handles, int n) {
    if (!rq_on()) { backend_lock(); submit_now(handles, n); backend_unlock(); return; }
    if (n <= 0) return;
    Item *it = calloc(1, sizeof *it + (size_t)n * sizeof it->data[0]);
    it->n = n;
    memcpy(it->data, handles, (size_t)n * sizeof it->data[0]);
    pthread_mutex_lock(&mx);
    enqueue(it);
    pthread_mutex_unlock(&mx);
}

static Item *call_item(const char *name, RqFn fn, uint64_t a, uint64_t b, uint64_t c, const void *blob, size_t size) {
    Item *it = calloc(1, sizeof *it + ((size + 7) & ~(size_t)7));
    it->fn = fn, it->a = a, it->b = b, it->c = c, it->n = (int)size, it->name = name;
    if (size) memcpy(it->data, blob, size);
    return it;
}
void rq_call_named(const char *name, RqFn fn, uint64_t a, uint64_t b, uint64_t c, const void *blob, size_t size) {
    if (on_rt) { fn(a, b, c, size ? (void *)blob : NULL); return; }
    if (!rq_on()) { backend_lock(); fn(a, b, c, size ? (void *)blob : NULL); backend_unlock(); return; }
    Item *it = call_item(name, fn, a, b, c, blob, size);
    pthread_mutex_lock(&mx);
    enqueue(it);
    pthread_mutex_unlock(&mx);
}
void rq_present_named(const char *name, RqFn fn, uint64_t a, uint64_t b, uint64_t c) {
    if (on_rt) { fn(a, b, c, NULL); return; }
    if (!rq_on()) { backend_lock(); fn(a, b, c, NULL); backend_unlock(); return; }
    Item *it = call_item(name, fn, a, b, c, NULL, 0);
    it->present = true;
    pthread_mutex_lock(&mx);
    if (presents_pending > 0) {  // the frame before is still with the render thread: not a second one behind it
        uint64_t t0 = plat_now_ns();
        while (presents_pending > 0) wait_cv(&cv_done, "the present", "the present before it");
        n_present_waits++;
        present_wait_ns += plat_now_ns() - t0;
    }
    presents_pending++;
    enqueue(it);
    pthread_mutex_unlock(&mx);
}

// Who waits (LARECOMP_RQ_LOG=1): per calling function, how often it found the render thread busy and for how long -
// the calls to take out of the "drain first" rule next
#define NWHO 512
static struct { const char *name; uint64_t calls, waited, ns; } who[NWHO];  // (mx)
static void who_log(void) {  // (mx held)
    for (int k = 0; k < 12; k++) {
        int best = -1;
        for (int i = 0; i < NWHO && who[i].name; i++)
            if (who[i].ns && (best < 0 || who[i].ns > who[best].ns)) best = i;
        if (best < 0) break;
        LOG("[rq]   %-40s %8llu calls, %7llu waited, %8.0f ms\n", who[best].name, (unsigned long long)who[best].calls,
            (unsigned long long)who[best].waited, who[best].ns / 1e6);
        who[best].ns = 0;  // (each line: since the last report)
        who[best].calls = who[best].waited = 0;
    }
}

// A guest thread that waits for the render thread gives its emulated core up meanwhile, as in a kernel wait - the
// core's other threads run instead of waiting for it too. The present's wait already is inside
// nvnQueuePresentTexture's kernel_host_wait_begin / _end (objects.c); these are the other two: a fence's wait for its
// submission and the "run dry" wait of the few calls that still drain. mx is not held while the core changes hands:
// taking it back can wait for another guest thread, and that one may need mx (a submit, a queued call).
// LARECOMP_RQ_KEEPS_CORE=1: the waits keep the core, as before.
static bool rq_frees_core(void) {
    static int keep = -1;
    if (keep < 0) keep = getenv("LARECOMP_RQ_KEEPS_CORE") != NULL;
    return !keep;
}

void rq_drain_at(const char *name) {
    if (on_rt || !rq_on()) return;
    static int log = -1;
    if (log < 0) log = getenv("LARECOMP_RQ_LOG") != NULL;
    pthread_mutex_lock(&mx);
    n_drains++;
    int w = -1;
    if (log) {
        for (w = 0; w < NWHO && who[w].name && who[w].name != name; w++) {}
        if (w == NWHO) w = -1;
        else { who[w].name = name; who[w].calls++; }
    }
    if (head || busy) {
        bool free_core = rq_frees_core();
        if (free_core) {
            pthread_mutex_unlock(&mx);
            kernel_host_wait_begin();
            pthread_mutex_lock(&mx);
        }
        uint64_t t0 = plat_now_ns();
        while (head || busy) wait_cv(&cv_idle, name, "the queue to run dry");
        n_waited++;
        uint64_t dt = plat_now_ns() - t0;
        wait_ns += dt;
        if (w >= 0) { who[w].waited++; who[w].ns += dt; }
        pthread_mutex_unlock(&mx);
        if (free_core) kernel_host_wait_end();
        return;
    }
    pthread_mutex_unlock(&mx);
}
void rq_drain(void) { rq_drain_at("(other)"); }
bool rq_is_render_thread(void) { return on_rt; }
// LARECOMP_RQ_LOG=2: the order of the game's calls around a frame, 120 lines once 3000 items have been queued
void rq_trace(const char *what, uint64_t a, uint64_t b, uint64_t c) {
    static int on = -1, left = 120;
    if (on < 0) { const char *e = getenv("LARECOMP_RQ_LOG"); on = e && atoi(e) >= 2; }
    if (!on || left <= 0 || !rq_on()) return;
    pthread_mutex_lock(&mx);
    uint64_t q = n_items, d = n_done;
    pthread_mutex_unlock(&mx);
    if (q < 3000) return;
    left--;
    LOG("[rq] trace: %s %llx %llu %llu (queued %llu, run %llu)\n", what, (unsigned long long)a, (unsigned long long)b,
        (unsigned long long)c, (unsigned long long)q, (unsigned long long)d);
}

uint64_t rq_last_item(void) {
    if (!rq_on()) return 0;
    pthread_mutex_lock(&mx);
    uint64_t n = n_items;
    pthread_mutex_unlock(&mx);
    return n;
}
uint64_t rq_done_item(void) { return rq_on() ? __atomic_load_n(&n_done, __ATOMIC_ACQUIRE) : UINT64_MAX; }
uint64_t rq_wait_item(uint64_t item) {
    if (!item || on_rt || !rq_on()) return 0;
    bool free_core = false;
    pthread_mutex_lock(&mx);
    if (n_done < item) {
        free_core = rq_frees_core();
        if (free_core) {  // (rq_frees_core, above)
            pthread_mutex_unlock(&mx);
            kernel_host_wait_begin();
            pthread_mutex_lock(&mx);
        }
        uint64_t t0 = plat_now_ns();
        while (n_done < item) wait_cv(&cv_done, "nvnSyncWait", "its fence's submission");
        n_item_waits++;
        item_wait_ns += plat_now_ns() - t0;
    }
    // (older than the ring: long done on the GPU as well - what is submitted now covers it)
    uint64_t seq = n_done - item < NSEQ ? done_seq[item % NSEQ] : done_seq[n_done % NSEQ];
    pthread_mutex_unlock(&mx);
    if (free_core) kernel_host_wait_end();
    return seq;
}
