// NVN objects, builders, and state objects (everything except command recording).
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../kernel.h"
#include "nvn.h"
#include "rqueue.h"

// (rqueue.h) Every call of this layer first lets the render queue run dry - nothing with
// the render thread off - so the backend and the objects the queued lists use are only ever in one thread's hands.
// NVN_QUEUED: the calls that do not wait - nvnQueueSubmitCommands (it fills the queue), nvnQueueFenceSync and nvnSyncWait
// (a fence waits for its own submission only, below), and those that touch neither the backend nor an object a
// queued list uses: the builders (they fill the game's own builder structs), getters, debug labels, nvnBufferMap, and
// nvnQueueFlush (nothing here - the game calls it after every submission: LARECOMP_RQ_LOG's table had it as nearly
// all of the waiting).
#define NVN_QUEUED(name) HLE_FUNC(#name, hle_##name)
#undef NVN
#define NVN(name)                                                          static void impl_##name(Cpu *c);                                       HLE_FUNC(#name, hle_##name) { rq_drain_at(#name); impl_##name(c); }            static void impl_##name(Cpu *c)
#include "shader_ahead.h"

// ---- what the render queue runs for this layer (rq_call: right here with the render thread off)
static void rq_free(uint64_t p, uint64_t b, uint64_t c, void *blob) { (void)b, (void)c, (void)blob; free((void *)(uintptr_t)p); }
static void rq_pool_written(uint64_t addr, uint64_t size, uint64_t c, void *blob) { (void)c, (void)blob; backend_pool_written(addr, size); }
static void rq_register_sampler(uint64_t entry, uint64_t b, uint64_t c, void *desc) {
    (void)b, (void)c;
    *(NvnSamplerDesc *)(uintptr_t)entry = *(NvnSamplerDesc *)desc;
}
static void rq_texture_final(uint64_t tex, uint64_t b, uint64_t c, void *blob);
static void rq_do_present(uint64_t tex, uint64_t hidden, uint64_t c, void *blob);

void renderer_sync(void);

static uint64_t next_debug_id = 1;

// ================================================================== device
// NVNdeviceInfo -> value
static uint32_t device_integer(uint32_t which) {
    static const uint32_t v[] = {
        [0] = 53, [1] = 311,           // API version (LAS reported 207 for LA; SMM2 v3.0.3 requires 53.x, x >= 311)
        [2] = 14, [3] = 65536, [4] = 256, [5] = 8, [6] = 16, [7] = 4, [8] = 16, [9] = 32,
        [10] = 16, [11] = 4, [12] = 4, [13] = 4, [14] = 16, [15] = 32, [16] = 32,
        [17] = 256, [18] = 256,        // reserved texture / sampler descriptors
        [19] = 4, [20] = 8, [21] = 0x10000, [22] = 0x1000,
        [23] = 256, [24] = 256, [25] = 4096, [26] = 0x20000, [27] = 16,
        [28] = 1536, [29] = 1024, [30] = 64, [31] = 1536,
        [32] = 0x7FFFFFFF, [33] = 65535, [34] = 65535,
        [35] = 8, [36] = 1048576, [37] = 4096, [38] = 16, [39] = 0x10000,
        [40] = 1, [41] = 1, [42] = 1,  // min/max filtering, stencil8, ASTC
        [43] = 0x40000, [44] = 15, [45] = 2048,
        [46] = 1, [47] = 5, [48] = 1, [49] = 15,
        [50] = 256, [51] = 1, [52] = 0, [53] = 0, [54] = 0, [55] = 256, [56] = 1,
        // 57: a linear texture's row alignment (nn::gfx asks before each nvnTextureBuilderSetStride, sdk+0x2e9be4).
        // 32 as deko3d's DK_IMAGE_LINEAR_STRIDE_ALIGNMENT; it was 0x1000, which gave SMM2's comment drawing canvas
        // (320x180 RGBA8) a 4096-byte stride while the game writes its rows 1280 bytes apart.
        [57] = 32,
        [58] = 1, [59] = 1, [60] = 1, [61] = 1, [62] = 1, [63] = 1, [64] = 1,
    };
    return which < sizeof v / sizeof *v ? v[which] : 0;
}

NVN_QUEUED(nvnDeviceBuilderSetDefaults) { G(uint32_t, A(0), 0) = 0; }
NVN_QUEUED(nvnDeviceBuilderSetFlags) { G(uint32_t, A(0), 0) = (uint32_t)A(1); }
NVN_QUEUED(nvnDeviceBuilderGetFlags) { RET(G(uint32_t, A(0), 0)); }
NVN(nvnDeviceInitialize) {
    static bool once;
    if (!once) { once = true; backend_init(); }
    LOG("[nvn] device initialized\n");
    RET(1);
}
NVN(nvnDeviceFinalize) { (void)c; }
NVN_QUEUED(nvnDeviceSetDebugLabel) { (void)c; }
NVN_QUEUED(nvnDeviceGetInteger) { *(int32_t *)AP(2) = (int32_t)device_integer((uint32_t)A(1)); }
NVN_QUEUED(nvnDeviceGetCurrentTimestampInNanoseconds) {
    RET(plat_now_ns());
}
NVN_QUEUED(nvnDeviceGetTimestampInNanoseconds) {  // counter.timestamp: Switch GPU ticks (614.4 MHz, as the counters are written)
    RET((uint64_t)((unsigned __int128)G(uint64_t, A(1), 8) * 625 / 384));
}
NVN(nvnDeviceSetIntermediateShaderCache) { (void)c; }
NVN_QUEUED(nvnDeviceGetTextureHandle) { RET((A(1) & 0xFFFFF) | ((A(2) & 0xFFF) << 20)); }
NVN_QUEUED(nvnDeviceGetTexelFetchHandle) { RET(A(1) & 0xFFFFF); }
NVN_QUEUED(nvnDeviceGetImageHandle) { RET(A(1) & 0xFFFFF); }
NVN_QUEUED(nvnDeviceGetSeparateTextureHandle) { RET(A(1) & 0xFFFFF); }
NVN_QUEUED(nvnDeviceGetSeparateSamplerHandle) { RET((A(1) & 0xFFF) << 20); }
NVN(nvnDeviceInstallDebugCallback) { (void)c; }
NVN(nvnDeviceGenerateDebugDomainId) { RET(1); }
static uint32_t window_origin, depth_mode;
RT_ON_RESET(nvn_device_reset) { window_origin = depth_mode = 0; }  // (the next boot sets its own)
NVN(nvnDeviceSetWindowOriginMode) { window_origin = (uint32_t)A(1); LOG("[nvn] window origin mode %u\n", window_origin); }
uint32_t nvn_window_origin(void) { return window_origin; }
uint32_t nvn_depth_mode(void) { return depth_mode; }
NVN_QUEUED(nvnDeviceGetWindowOriginMode) { RET(window_origin); }
NVN(nvnDeviceSetDepthMode) { depth_mode = (uint32_t)A(1); LOG("[nvn] depth mode %u\n", depth_mode); }
NVN_QUEUED(nvnDeviceGetDepthMode) { RET(depth_mode); }
NVN(nvnDeviceRegisterFastClearColor) { RET(1); }
NVN(nvnDeviceRegisterFastClearColori) { RET(1); }
NVN(nvnDeviceRegisterFastClearColorui) { RET(1); }
NVN(nvnDeviceRegisterFastClearDepth) { RET(1); }
NVN_QUEUED(nvnDeviceApplyDeferredFinalizes) { (void)c; }
NVN_QUEUED(nvnDeviceFinalizeCommandHandle) { (void)c; }
NVN(nvnDeviceIsExternalDebuggerAttached) { RET(0); }
NVN(nvnDeviceWalkDebugDatabase) { (void)c; }

// ================================================================== queue
// QueueBuilder layout: device@0 flags@8 cmd@0xC compute@0x10 control@0x14 mem@0x18 memsize@0x20
//                      flush@0x28 priority@0x2C
NVN_QUEUED(nvnQueueBuilderSetDevice) { G(uint64_t, A(0), 0) = A(1); }
NVN_QUEUED(nvnQueueBuilderSetDefaults) {
    memset(AP(0), 0, 0x30);
    G(uint32_t, A(0), 0x0C) = 0x10000;
    G(uint32_t, A(0), 0x10) = 0x40000;
    G(uint32_t, A(0), 0x14) = 0x4000;
    G(uint32_t, A(0), 0x28) = 0x8000;
    G(uint32_t, A(0), 0x2C) = 1;
}
NVN_QUEUED(nvnQueueBuilderSetFlags) { G(uint32_t, A(0), 8) = (uint32_t)A(1); }
NVN_QUEUED(nvnQueueBuilderSetCommandMemorySize) { G(uint32_t, A(0), 0x0C) = (uint32_t)A(1); }
NVN_QUEUED(nvnQueueBuilderSetComputeMemorySize) { G(uint32_t, A(0), 0x10) = (uint32_t)A(1); }
NVN_QUEUED(nvnQueueBuilderSetControlMemorySize) { G(uint32_t, A(0), 0x14) = (uint32_t)A(1); }
NVN_QUEUED(nvnQueueBuilderSetQueueMemory) { G(uint64_t, A(0), 0x18) = A(1); G(uint64_t, A(0), 0x20) = A(2); }
NVN_QUEUED(nvnQueueBuilderSetCommandFlushThreshold) { G(uint32_t, A(0), 0x28) = (uint32_t)A(1); }
NVN_QUEUED(nvnQueueBuilderSetQueuePriority) { G(uint32_t, A(0), 0x2C) = (uint32_t)A(1); }
NVN_QUEUED(nvnQueueBuilderGetDevice) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnQueueBuilderGetFlags) { RET(G(uint32_t, A(0), 8)); }
NVN_QUEUED(nvnQueueBuilderGetCommandMemorySize) { *(int32_t *)AP(1) = G(int32_t, A(0), 0x0C); RET(1); }
NVN_QUEUED(nvnQueueBuilderGetComputeMemorySize) { *(int32_t *)AP(1) = G(int32_t, A(0), 0x10); RET(1); }
NVN_QUEUED(nvnQueueBuilderGetControlMemorySize) { *(int32_t *)AP(1) = G(int32_t, A(0), 0x14); RET(1); }
NVN_QUEUED(nvnQueueBuilderGetCommandFlushThreshold) { *(int32_t *)AP(1) = G(int32_t, A(0), 0x28); RET(1); }
NVN_QUEUED(nvnQueueBuilderGetQueuePriority) { RET(G(uint32_t, A(0), 0x2C)); }
NVN_QUEUED(nvnQueueBuilderGetMemorySize) { RET(0x10000); }  // required queue memory
NVN_QUEUED(nvnQueueBuilderGetQueueMemorySize) { RET(G(uint64_t, A(0), 0x20)); }
NVN_QUEUED(nvnQueueBuilderGetMemory) { RET(G(uint64_t, A(0), 0x18)); }

NVN(nvnQueueInitialize) { RET(1); }
NVN(nvnQueueFinalize) { (void)c; }
NVN_QUEUED(nvnQueueSetDebugLabel) { (void)c; }
NVN_QUEUED(nvnQueueGetError) { RET(0); }
NVN_QUEUED(nvnQueueGetTotalCommandMemoryUsed) { RET(0); }
NVN_QUEUED(nvnQueueGetTotalControlMemoryUsed) { RET(0); }
NVN_QUEUED(nvnQueueGetTotalComputeMemoryUsed) { RET(0); }
NVN_QUEUED(nvnQueueResetMemoryUsageCounts) { (void)c; }
static void fences_submitted(void);
// LARECOMP_SYNC_TRACE=1: the order of fence recordings, fence commands run, submissions, presents and SyncWaits
// with their GPU submission numbers, 160 lines from the 1500th submission on - with or without the render queue
static _Atomic uint64_t g_sync_trace_submits;
void nvn_sync_trace(const char *what, uint64_t sync, uint64_t a, uint64_t b) {
    static int on = -1;
    static _Atomic int left = 160;
    if (on < 0) on = getenv("LARECOMP_SYNC_TRACE") != NULL;
    if (!on || atomic_load(&g_sync_trace_submits) < 1500 || atomic_fetch_sub(&left, 1) <= 0) return;
    LOG("[sync] %s: sync %llx, %llu, %llu (submission %llu)\n", what, (unsigned long long)sync, (unsigned long long)a,
        (unsigned long long)b, (unsigned long long)atomic_load(&g_sync_trace_submits));
}
static int g_nfences_recorded;
NVN_QUEUED(nvnQueueSubmitCommands) {
    int n = (int)A(1);
    const uint64_t *handles = AP(2);
    if (ENV("LARECOMP_TRACE_CALLS"))
        for (int i = 0; i < n; i++) LOG("[trace] Submit %d/%d handle %llx\n", i, n, (unsigned long long)handles[i]);
    atomic_fetch_add(&g_sync_trace_submits, 1);
    nvn_sync_trace("submit (lists, first handle)", 0, (uint64_t)n, n > 0 ? handles[0] : 0);
    // Run here and now (no render thread), the lists' translation and the pipeline builds it waits for are the
    // console GPU's work, not the calling thread's: its emulated core is free meanwhile, as in the present's wait, so
    // the core's other threads run (their calls that are queued with the render thread on take rqueue.c's backend
    // lock: rq_call).
    // LARECOMP_SUBMIT_KEEPS_CORE=1: the core is held, as before.
    static int keep = -1;
    if (keep < 0) keep = getenv("LARECOMP_SUBMIT_KEEPS_CORE") != NULL;
    bool free_core = !keep && !rq_on();
    if (free_core) kernel_host_wait_begin();
    rq_submit(handles, n);  // (rqueue.c: through the render queue, or here and now with the render thread off)
    if (free_core) kernel_host_wait_end();
    rq_trace("submit: lists, fences recorded", 0, (uint64_t)n, (uint64_t)g_nfences_recorded);
    fences_submitted();
}
NVN_QUEUED(nvnQueueFlush) { (void)c; }
NVN(nvnQueueFinish) { (void)c; renderer_sync(); }

static NvnSync *sync_of(uint64_t guest) {
    NvnSync *s = HOST(NvnSync, guest);
    if (!s) { s = calloc(1, sizeof *s); SET_HOST(guest, s); }
    return s;
}
uint64_t renderer_fence_seq(void);
void renderer_wait_seq(uint64_t seq);
// With the render queue the fence belongs to the last submission queued (its number: s->item); what GPU
// submission that becomes is known once the render thread has run it (rq_wait_item, in nvnSyncWait).
NVN_QUEUED(nvnQueueFenceSync) {
    NvnSync *s = sync_of(A(1));
    uint64_t item = rq_last_item();
    s->item = item;
    s->seq = item ? 0 : renderer_fence_seq();  // (nothing queued ever: as without the queue)
    nvn_sync_trace("QueueFenceSync (seq, item)", A(1), s->seq, item);
    s->signaled = 1;
}
void nvn_sync_set_seq(uint64_t guest, uint64_t seq) {
    NvnSync *s = sync_of(guest);
    s->signaled = 1; s->seq = seq; s->exe++;
    nvn_sync_trace("fence command run (its GPU submission, exe)", guest, seq, s->exe);
}
// A fence recorded into a command list (nvnCommandBufferFenceSync) belongs to the submission that list goes out
// in - taken to be the next one: the fences recorded since the last submission get its number there. nvnSyncWait
// then waits for the GPU submission the fence's command set when its list ran (nvn_sync_set_seq).
static uint64_t g_fences_recorded[64];
static int g_nfences_recorded;
static pthread_mutex_t g_fences_lock = PTHREAD_MUTEX_INITIALIZER;
RT_ON_RESET(fences_reset) { g_nfences_recorded = 0; }  // (addresses of the boot before)
void nvn_sync_recorded(uint64_t guest) {
    if (!rq_on()) return;
    NvnSync *s = sync_of(guest);
    pthread_mutex_lock(&g_fences_lock);
    s->rec++;
    s->item = 0;  // (until its submission: everything queued)
    rq_trace("fence recorded: sync, rec, exe", guest, s->rec, s->exe);
    if (g_nfences_recorded < 64) g_fences_recorded[g_nfences_recorded++] = guest;
    pthread_mutex_unlock(&g_fences_lock);
}
static void fences_submitted(void) {
    if (!rq_on()) return;
    uint64_t item = rq_last_item();
    pthread_mutex_lock(&g_fences_lock);
    for (int i = 0; i < g_nfences_recorded; i++) {
        NvnSync *s = HOST(NvnSync, g_fences_recorded[i]);
        if (s) s->item = item;
    }
    g_nfences_recorded = 0;
    pthread_mutex_unlock(&g_fences_lock);
}
NVN_QUEUED(nvnQueueWaitSync) { RET(1); }

// ================================================================== sync / event
static void sync_trace_init(uint64_t g) { nvn_sync_trace("SyncInitialize", g, 0, 0); }
NVN_QUEUED(nvnSyncInitialize) { sync_trace_init(A(0)); SET_HOST(A(0), calloc(1, sizeof(NvnSync))); RET(1); }
NVN_QUEUED(nvnSyncFinalize) { nvn_sync_trace("SyncFinalize", A(0), 0, 0); rq_call(rq_free, (uint64_t)(uintptr_t)HOST(NvnSync, A(0)), 0, 0, NULL, 0); SET_HOST(A(0), 0); }
NVN_QUEUED(nvnSyncSetDebugLabel) { (void)c; }
void renderer_flush(void);
NVN_QUEUED(nvnSyncWait) {  // NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED
    static int flush = -1;
    static uint64_t n;
    if (flush < 0) flush = getenv("LARECOMP_SYNC_FLUSH") ? 1 : 0;
    if (ENV("LARECOMP_LOG_SYNC") && n++ % 60 == 0) LOG("[nvn] SyncWait #%llu (lr %llx)\n", (unsigned long long)n, c->x[30]);
    static int whole = -1;  // LARECOMP_SYNC_ALL=1: old behaviour, wait for all submitted work
    if (whole < 0) whole = getenv("LARECOMP_SYNC_ALL") ? 1 : 0;
    NvnSync *s = sync_of(A(0));
    uint64_t seq;
    rq_trace("SyncWait: sync, item, rec - exe", A(0), s->item, (uint64_t)(s->rec - s->exe));
    nvn_sync_trace("SyncWait (its seq, the fence seq now)", A(0), s->seq, renderer_fence_seq());
    // first the render thread: up to the fence's own submission, or - a fence set inside a command list, the
    // test switches - everything queued
    if (flush || whole) { rq_drain_at("nvnSyncWait (LARECOMP_SYNC_FLUSH / SYNC_ALL)"); seq = s->seq; }
    else {
        // The render thread first, as far as this fence needs it: the submission it was queued with (nvnQueueFenceSync),
        // or the one after it was recorded into a command list. Then the GPU submission: the item's, or for a
        // fence in a list what its command set when the list ran - 0 while it has not, and then there is nothing to
        // wait for, as without the queue.
        seq = s->item ? rq_wait_item(s->item) : 0;
        if (s->rec || !s->item) seq = s->seq;
    }
    if (flush) renderer_flush();
    else if (whole) renderer_sync();
    else renderer_wait_seq(seq);  // only the submission that holds this fence
    RET(0);
}
NVN(nvnSyncCreateGLSync) { RET(0); }
NVN(nvnSyncInitializeFromFencedGLSync) { RET(0); }

// EventBuilder: pool@0 offset@8 ; Event: storage address (u32 value lives in guest memory)
NVN_QUEUED(nvnEventBuilderSetDefaults) { G(uint64_t, A(0), 0) = 0; G(uint64_t, A(0), 8) = 0; }
NVN_QUEUED(nvnEventBuilderSetStorage) { G(uint64_t, A(0), 0) = A(1); G(uint64_t, A(0), 8) = A(2); }
NVN_QUEUED(nvnEventBuilderGetStorage) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnEventBuilderGetMemoryPool) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnEventBuilderGetMemoryOffset) { RET(G(uint64_t, A(0), 8)); }
static uint64_t event_addr(uint64_t ev) { return G(uint64_t, ev, 0); }
NVN_QUEUED(nvnEventInitialize) {
    uint64_t pool = G(uint64_t, A(1), 0), off = G(uint64_t, A(1), 8);
    G(uint64_t, A(0), 0) = HOST(NvnPool, pool)->storage + off;
    G(uint64_t, A(0), 8) = pool;
    G(uint64_t, A(0), 16) = off;
    RET(1);
}
NVN_QUEUED(nvnEventFinalize) { (void)c; }
NVN_QUEUED(nvnEventGetValue) { RET(*(uint32_t *)(uintptr_t)event_addr(A(0))); }
NVN_QUEUED(nvnEventSignal) { *(uint32_t *)(uintptr_t)event_addr(A(0)) = (uint32_t)A(2); }
NVN_QUEUED(nvnEventGetMemoryPool) { RET(G(uint64_t, A(0), 8)); }
NVN_QUEUED(nvnEventGetMemoryOffset) { RET(G(uint64_t, A(0), 16)); }

// ================================================================== memory pools
// Builder: device@0 flags@8 storage@0x10 size@0x18
NVN_QUEUED(nvnMemoryPoolBuilderSetDevice) { G(uint64_t, A(0), 0) = A(1); }
NVN_QUEUED(nvnMemoryPoolBuilderSetDefaults) { memset(AP(0), 0, 0x20); G(uint32_t, A(0), 8) = 0x9; }
NVN_QUEUED(nvnMemoryPoolBuilderSetFlags) { G(uint32_t, A(0), 8) = (uint32_t)A(1); }
NVN_QUEUED(nvnMemoryPoolBuilderSetStorage) { G(uint64_t, A(0), 0x10) = A(1); G(uint64_t, A(0), 0x18) = A(2); }
NVN_QUEUED(nvnMemoryPoolBuilderGetDevice) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnMemoryPoolBuilderGetFlags) { RET(G(uint32_t, A(0), 8)); }
NVN_QUEUED(nvnMemoryPoolBuilderGetMemory) { RET(G(uint64_t, A(0), 0x10)); }
NVN_QUEUED(nvnMemoryPoolBuilderGetSize) { RET(G(uint64_t, A(0), 0x18)); }

NVN_QUEUED(nvnMemoryPoolInitialize) {
    NvnPool *p = calloc(1, sizeof *p);
    p->storage = G(uint64_t, A(1), 0x10);
    p->size = G(uint64_t, A(1), 0x18);
    p->flags = G(uint32_t, A(1), 8);
    if (ENV("LARECOMP_LOG_VMAP")) LOG("[pool] %p storage %llx size %llx flags %#x\n", (void *)p, (unsigned long long)p->storage, (unsigned long long)p->size, p->flags);
    SET_HOST(A(0), p);
    RET(1);
}
NVN_QUEUED(nvnMemoryPoolFinalize) {
    NvnPool *p = HOST(NvnPool, A(0));
    rq_call(rq_free, (uint64_t)(uintptr_t)p, 0, 0, NULL, 0);
    SET_HOST(A(0), 0);
}
NVN_QUEUED(nvnMemoryPoolSetDebugLabel) { (void)c; }
NVN_QUEUED(nvnMemoryPoolMap) { RET(HOST(NvnPool, A(0))->storage); }
NVN_QUEUED(nvnMemoryPoolGetBufferAddress) { RET(HOST(NvnPool, A(0))->storage); }  // GPU address == CPU address
NVN_QUEUED(nvnMemoryPoolGetSize) { RET(HOST(NvnPool, A(0))->size); }
NVN_QUEUED(nvnMemoryPoolGetFlags) { RET(HOST(NvnPool, A(0))->flags); }
NVN_QUEUED(nvnMemoryPoolFlushMappedRange) {
    NvnPool *p = HOST(NvnPool, A(0));
    rq_call(rq_pool_written, p->storage + A(1), A(2), 0, NULL, 0);
}
NVN_QUEUED(nvnMemoryPoolInvalidateMappedRange) { (void)c; }
// nvnMemoryPoolMapVirtual(virtual pool, count, NVNmappingRequest[count]): request (0x28 bytes) = {physical pool,
// physical offset, virtual offset, size, storage class} (layout as SuperMarioWonderRecomp found it, MIT).
NVN(nvnMemoryPoolMapVirtual) {
    NvnPool *v = HOST(NvnPool, A(0));
    int n = (int)A(1);
    for (int k = 0; k < n; k++) {
        uint64_t r = A(2) + 0x28ull * (uint64_t)k;
        uint64_t phys = G(uint64_t, r, 0), poff = G(uint64_t, r, 8), voff = G(uint64_t, r, 16), size = G(uint64_t, r, 24);
        NvnPool *pp = phys ? HOST(NvnPool, phys) : NULL;
        if (ENV("LARECOMP_LOG_VMAP"))
            LOG("[vmap] pool %p (flags %#x size %llx) +%llx..%llx -> phys pool %p (storage %llx) +%llx\n", (void *)v, v ? v->flags : 0,
                v ? (unsigned long long)v->size : 0ull, (unsigned long long)voff, (unsigned long long)(voff + size), (void *)pp,
                pp ? (unsigned long long)pp->storage : 0ull, (unsigned long long)poff);
        if (!v) continue;
        // GPU addresses are CPU addresses here, so a virtual pool's offsets resolve to the physical memory behind them.
        // A whole-pool mapping (SMM2 maps its render-target pool once, all of it) makes the pool's own address that
        // memory; textures and buffers made over it then use it as they would any pool.
        if (pp && voff == 0 && size >= v->size) {
            v->storage = pp->storage + poff;
        } else if (pp) {
            static int warned;
            if (warned++ < 5) LOG("[nvn] partial virtual mapping (+%llx size %llx): not supported\n", (unsigned long long)voff,
                                  (unsigned long long)size);
        }
    }
    RET(1);
}

// ================================================================== buffers
// Builder: device@0 pool@8 offset@0x10 size@0x18. Buffer: address@0 pool@8 offset@0x10 size@0x18 id@0x20
NVN_QUEUED(nvnBufferBuilderSetDevice) { G(uint64_t, A(0), 0) = A(1); }
NVN_QUEUED(nvnBufferBuilderSetDefaults) { memset(AP(0) + 8, 0, 0x18); }
NVN_QUEUED(nvnBufferBuilderSetStorage) {
    G(uint64_t, A(0), 8) = A(1); G(uint64_t, A(0), 0x10) = A(2); G(uint64_t, A(0), 0x18) = A(3);
}
NVN_QUEUED(nvnBufferBuilderGetDevice) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnBufferBuilderGetMemoryPool) { RET(G(uint64_t, A(0), 8)); }
NVN_QUEUED(nvnBufferBuilderGetMemoryOffset) { RET(G(uint64_t, A(0), 0x10)); }
NVN_QUEUED(nvnBufferBuilderGetSize) { RET(G(uint64_t, A(0), 0x18)); }
NVN_QUEUED(nvnBufferInitialize) {
    uint64_t pool = G(uint64_t, A(1), 8), off = G(uint64_t, A(1), 0x10);
    G(uint64_t, A(0), 0) = HOST(NvnPool, pool)->storage + off;
    G(uint64_t, A(0), 8) = pool;
    G(uint64_t, A(0), 0x10) = off;
    G(uint64_t, A(0), 0x18) = G(uint64_t, A(1), 0x18);
    G(uint64_t, A(0), 0x20) = next_debug_id++;
    RET(1);
}
NVN_QUEUED(nvnBufferFinalize) { (void)c; }
NVN_QUEUED(nvnBufferSetDebugLabel) { (void)c; }
NVN_QUEUED(nvnBufferMap) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnBufferGetAddress) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnBufferGetMemoryPool) { RET(G(uint64_t, A(0), 8)); }
NVN_QUEUED(nvnBufferGetMemoryOffset) { RET(G(uint64_t, A(0), 0x10)); }
NVN_QUEUED(nvnBufferGetSize) { RET(G(uint64_t, A(0), 0x18)); }
NVN_QUEUED(nvnBufferGetDebugID) { RET(G(uint64_t, A(0), 0x20)); }
NVN_QUEUED(nvnBufferFlushMappedRange) { rq_call(rq_pool_written, G(uint64_t, A(0), 0) + A(1), A(2), 0, NULL, 0); }
NVN_QUEUED(nvnBufferInvalidateMappedRange) { (void)c; }

// ================================================================== textures
// TextureBuilder: device@0 flags@8 target@0xC width@0x10 height@0x14 depth@0x18 levels@0x1C
//   format@0x20 samples@0x24 swizzle@0x28 dsmode@0x2C stride@0x30 pool@0x38 offset@0x40
//   packaged@0x48 layout@0x50 glname@0x58
#define TB(T, off) G(T, A(0), off)
NVN_QUEUED(nvnTextureBuilderSetDevice) { TB(uint64_t, 0) = A(1); }
NVN_QUEUED(nvnTextureBuilderSetDefaults) {
    memset(AP(0) + 8, 0, 0x58);
    TB(uint32_t, 0xC) = 1;  // 2D
    TB(uint32_t, 0x10) = TB(uint32_t, 0x14) = TB(uint32_t, 0x18) = 1;
    TB(uint32_t, 0x1C) = 1;
    TB(uint8_t, 0x28) = 2; TB(uint8_t, 0x29) = 3; TB(uint8_t, 0x2A) = 4; TB(uint8_t, 0x2B) = 5;
}
NVN_QUEUED(nvnTextureBuilderSetFlags) { TB(uint32_t, 8) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetTarget) { TB(uint32_t, 0xC) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetWidth) { TB(uint32_t, 0x10) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetHeight) { TB(uint32_t, 0x14) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetDepth) { TB(uint32_t, 0x18) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetSize1D) { TB(uint32_t, 0x10) = (uint32_t)A(1); TB(uint32_t, 0x14) = 1; TB(uint32_t, 0x18) = 1; }
NVN_QUEUED(nvnTextureBuilderSetSize2D) { TB(uint32_t, 0x10) = (uint32_t)A(1); TB(uint32_t, 0x14) = (uint32_t)A(2); TB(uint32_t, 0x18) = 1; }
NVN_QUEUED(nvnTextureBuilderSetSize3D) {
    TB(uint32_t, 0x10) = (uint32_t)A(1); TB(uint32_t, 0x14) = (uint32_t)A(2); TB(uint32_t, 0x18) = (uint32_t)A(3);
}
NVN_QUEUED(nvnTextureBuilderSetLevels) { TB(uint32_t, 0x1C) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetFormat) { TB(uint32_t, 0x20) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetSamples) { TB(uint32_t, 0x24) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetSwizzle) {
    TB(uint8_t, 0x28) = (uint8_t)A(1); TB(uint8_t, 0x29) = (uint8_t)A(2);
    TB(uint8_t, 0x2A) = (uint8_t)A(3); TB(uint8_t, 0x2B) = (uint8_t)A(4);
}
NVN_QUEUED(nvnTextureBuilderSetDepthStencilMode) { TB(uint32_t, 0x2C) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderSetStride) { TB(uint64_t, 0x30) = A(1); }
NVN_QUEUED(nvnTextureBuilderSetStorage) { TB(uint64_t, 0x38) = A(1); TB(uint64_t, 0x40) = A(2); }
NVN_QUEUED(nvnTextureBuilderSetPackagedTextureData) { TB(uint64_t, 0x48) = A(1); }
NVN_QUEUED(nvnTextureBuilderSetPackagedTextureLayout) { TB(uint64_t, 0x50) = A(1) ? *(uint64_t *)AP(1) : 0; }
NVN_QUEUED(nvnTextureBuilderSetGLTextureName) { TB(uint32_t, 0x58) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureBuilderGetDevice) { RET(TB(uint64_t, 0)); }
NVN_QUEUED(nvnTextureBuilderGetFlags) { RET(TB(uint32_t, 8)); }
NVN_QUEUED(nvnTextureBuilderGetTarget) { RET(TB(uint32_t, 0xC)); }
NVN_QUEUED(nvnTextureBuilderGetWidth) { RET(TB(uint32_t, 0x10)); }
NVN_QUEUED(nvnTextureBuilderGetHeight) { RET(TB(uint32_t, 0x14)); }
NVN_QUEUED(nvnTextureBuilderGetDepth) { RET(TB(uint32_t, 0x18)); }
NVN_QUEUED(nvnTextureBuilderGetLevels) { RET(TB(uint32_t, 0x1C)); }
NVN_QUEUED(nvnTextureBuilderGetFormat) { RET(TB(uint32_t, 0x20)); }
NVN_QUEUED(nvnTextureBuilderGetSamples) { RET(TB(uint32_t, 0x24)); }
NVN_QUEUED(nvnTextureBuilderGetSwizzle) {
    for (int i = 0; i < 4; i++) *(uint32_t *)AP(1 + i) = TB(uint8_t, 0x28 + i);
}
NVN_QUEUED(nvnTextureBuilderGetDepthStencilMode) { RET(TB(uint32_t, 0x2C)); }
NVN_QUEUED(nvnTextureBuilderGetStride) { RET(TB(uint64_t, 0x30)); }
NVN_QUEUED(nvnTextureBuilderGetMemoryPool) { RET(TB(uint64_t, 0x38)); }
NVN_QUEUED(nvnTextureBuilderGetMemoryOffset) { RET(TB(uint64_t, 0x40)); }
NVN_QUEUED(nvnTextureBuilderGetPackagedTextureData) { RET(TB(uint64_t, 0x48)); }
NVN_QUEUED(nvnTextureBuilderGetPackagedTextureLayout) { RET(0); }
NVN_QUEUED(nvnTextureBuilderGetGLTextureName) { RET(TB(uint32_t, 0x58)); }
NVN_QUEUED(nvnTextureBuilderGetSparseTileLayout) { RET(0); }
NVN_QUEUED(nvnTextureBuilderGetZCullStorageSize) { RET(0); }
NVN_QUEUED(nvnTextureBuilderGetStorageClass) { RET(0); }
NVN_QUEUED(nvnTextureBuilderGetRawStorageClass) { RET(0); }

static bool target_is_array(uint32_t t) { return t == 3 || t == 4 || t == 6 || t == 8 || t == 9; }

static void builder_layout(uint64_t b, TexLayout *t) {
    uint32_t target = G(uint32_t, b, 0xC);
    t->fmt = nvn_format_info(G(uint32_t, b, 0x20));
    t->width = G(uint32_t, b, 0x10);
    t->height = target == 0 || target == 3 ? 1 : G(uint32_t, b, 0x14);
    if (target == 3) {  // 1D array: height is the layer count
        t->layers = G(uint32_t, b, 0x14);
    }
    t->depth = target == 2 ? G(uint32_t, b, 0x18) : 1;
    if (target_is_array(target) && target != 3) t->layers = G(uint32_t, b, 0x18);
    if (target == 8) t->layers = 6;
    if (!t->layers) t->layers = 1;
    t->levels = G(uint32_t, b, 0x1C) ? G(uint32_t, b, 0x1C) : 1;
    tegra_layout_init(t);
    // Packaged textures (BNTX) were swizzled offline with their own block height, which can differ
    // from the driver default: NVNpackagedTextureLayout's low word is log2(GOBs per block).
    uint64_t pl = G(uint64_t, b, 0x50);
    if (pl && (uint32_t)pl <= 5) t->block_height_log2 = (uint32_t)pl;
    if (pl && getenv("LARECOMP_LOG_PACKAGED")) {
        static int n;
        if (n++ < 4000) LOG("[nvn] packaged layout %016llx fmt %#x %ux%u lv %u -> default bh %u\n", pl, G(uint32_t, b, 0x20), t->width, t->height, t->levels, t->block_height_log2);
    }
}

static bool is_linear(uint64_t b) { return nvn_texture_pitch(G(uint32_t, b, 8)) || G(uint32_t, b, 0xC) == 10; }

static uint64_t builder_storage_size(uint64_t b) {
    if (G(uint32_t, b, 0xC) == 10) {  // buffer texture
        return (uint64_t)G(uint32_t, b, 0x10) * nvn_format_info(G(uint32_t, b, 0x20))->bpb;
    }
    if (is_linear(b)) return G(uint64_t, b, 0x30) * G(uint32_t, b, 0x14);
    TexLayout t = {0};
    builder_layout(b, &t);
    return tegra_total_size(&t);
}
NVN_QUEUED(nvnTextureBuilderGetStorageSize) { RET(builder_storage_size(A(0))); }
NVN_QUEUED(nvnTextureBuilderGetStorageAlignment) { RET(is_linear(A(0)) ? 32 : 512); }

static NvnTexture *texture_from_builder(uint64_t b) {
    NvnTexture *t = calloc(1, sizeof *t);
    t->target = G(uint32_t, b, 0xC);
    t->flags = G(uint32_t, b, 8);
    t->width = G(uint32_t, b, 0x10);
    t->height = G(uint32_t, b, 0x14);
    t->depth = G(uint32_t, b, 0x18);
    t->levels = G(uint32_t, b, 0x1C) ? G(uint32_t, b, 0x1C) : 1;
    t->format = G(uint32_t, b, 0x20);
    t->samples = G(uint32_t, b, 0x24);
    memcpy(t->swizzle, (void *)(uintptr_t)(b + 0x28), 4);
    t->ds_mode = G(uint32_t, b, 0x2C);
    t->stride = G(uint64_t, b, 0x30);
    uint64_t pool = G(uint64_t, b, 0x38);
    t->pool = pool ? HOST(NvnPool, pool) : NULL;
    t->pool_offset = G(uint64_t, b, 0x40);
    t->addr = t->pool ? t->pool->storage + t->pool_offset : 0;
    builder_layout(b, &t->layout);
    t->debug_id = next_debug_id++;
    return t;
}

// a game's look at the textures it makes and drops (runtime/game_hooks.c; SMM2's costumes find their models' textures)
void game_texture_init(uint64_t addr, uint32_t width, uint32_t height, uint32_t format);
void game_texture_final(uint64_t addr);
NVN_QUEUED(nvnTextureInitialize) {
    NvnTexture *t = texture_from_builder(A(1));
    game_texture_init(t->addr, t->width, t->height, t->format);
    if (t->flags & 2)
        LOG("[nvn] video texture %p: %ux%u fmt %#x flags %#x target %u addr %llx stride %llu\n", t, t->width, t->height,
            t->format, t->flags, t->target, t->addr, t->stride);
    SET_HOST(A(0), t);
    RET(1);
}
// Texture-pool slots and the textures they name (texpool_slots.h): registering and finalizing can happen on different
// guest threads.
static pthread_mutex_t g_slots_lock = PTHREAD_MUTEX_INITIALIZER;
NVN_QUEUED(nvnTextureFinalize) {
    NvnTexture *t = HOST(NvnTexture, A(0));
    if (t) {
        game_texture_final(t->addr);  // (now, as game_texture_init: the memory may be a new texture's before the queue is there)
        rq_call(rq_texture_final, (uint64_t)(uintptr_t)t, 0, 0, NULL, 0);  // (after the lists that use it)
    }
    SET_HOST(A(0), 0);
}
NVN_QUEUED(nvnTextureSetDebugLabel) {
    NvnTexture *t = HOST(NvnTexture, A(0));
    if (t && A(1)) strncpy(t->label, (const char *)AP(1), sizeof t->label - 1);
}
#define TEX HOST(NvnTexture, A(0))
NVN_QUEUED(nvnTextureGetFlags) { RET(TEX->flags); }
NVN_QUEUED(nvnTextureGetTarget) { RET(TEX->target); }
NVN_QUEUED(nvnTextureGetWidth) { RET(TEX->width); }
NVN_QUEUED(nvnTextureGetHeight) { RET(TEX->height); }
NVN_QUEUED(nvnTextureGetDepth) { RET(TEX->depth); }
NVN_QUEUED(nvnTextureGetLevels) { RET(TEX->levels); }
NVN_QUEUED(nvnTextureGetFormat) { RET(TEX->format); }
NVN_QUEUED(nvnTextureGetSamples) { RET(TEX->samples); }
NVN_QUEUED(nvnTextureGetSwizzle) { for (int i = 0; i < 4; i++) *(uint32_t *)AP(1 + i) = TEX->swizzle[i]; }
NVN_QUEUED(nvnTextureGetDepthStencilMode) { RET(TEX->ds_mode); }
NVN_QUEUED(nvnTextureGetStride) { RET(TEX->stride); }
NVN_QUEUED(nvnTextureGetTextureAddress) { RET(TEX->addr); }
NVN_QUEUED(nvnTextureGetMemoryPool) { RET(0); }
NVN_QUEUED(nvnTextureGetMemoryOffset) { RET(TEX->pool_offset); }
NVN_QUEUED(nvnTextureGetStorageSize) { RET(nvn_texture_storage_size(TEX)); }
NVN_QUEUED(nvnTextureGetDebugID) { RET(TEX->debug_id); }
NVN_QUEUED(nvnTextureGetViewOffset) { RET(0); }
NVN_QUEUED(nvnTextureGetStorageClass) { RET(0); }
NVN_QUEUED(nvnTextureGetRawStorageClass) { RET(0); }
NVN_QUEUED(nvnTextureGetSparseTileLayout) { RET(0); }
NVN_QUEUED(nvnTextureGetZCullStorageSize) { RET(0); }
NVN_QUEUED(nvnTextureCompare) { RET(A(0) == A(1)); }
NVN_QUEUED(nvnTextureFlushTexels) { (void)c; }
NVN_QUEUED(nvnTextureInvalidateTexels) { (void)c; }

// Texture views (our layout of the 0x28-byte guest struct)
#define TV(T, off) G(T, A(0), off)
NVN_QUEUED(nvnTextureViewSetDefaults) { memset(AP(0), 0, 0x28); }
NVN_QUEUED(nvnTextureViewSetLevels) { TV(uint32_t, 0) |= 1; TV(uint16_t, 4) = (uint16_t)A(1); TV(uint16_t, 6) = (uint16_t)A(2); }
NVN_QUEUED(nvnTextureViewSetLayers) { TV(uint32_t, 0) |= 2; TV(uint16_t, 8) = (uint16_t)A(1); TV(uint16_t, 10) = (uint16_t)A(2); }
NVN_QUEUED(nvnTextureViewSetFormat) { TV(uint32_t, 0) |= 4; TV(uint32_t, 12) = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureViewSetSwizzle) {
    NvnTextureView *v = AP(0);
    v->setmask |= 8;
    v->swizzle[0] = (uint8_t)A(1); v->swizzle[1] = (uint8_t)A(2); v->swizzle[2] = (uint8_t)A(3); v->swizzle[3] = (uint8_t)A(4);
}
NVN_QUEUED(nvnTextureViewSetDepthStencilMode) { NvnTextureView *v = AP(0); v->setmask |= 16; v->ds_mode = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureViewSetTarget) { NvnTextureView *v = AP(0); v->setmask |= 32; v->target = (uint32_t)A(1); }
NVN_QUEUED(nvnTextureViewGetLevels) { *(int32_t *)AP(1) = TV(uint16_t, 4); *(int32_t *)AP(2) = TV(uint16_t, 6); RET(TV(uint32_t, 0) & 1); }
NVN_QUEUED(nvnTextureViewGetLayers) { *(int32_t *)AP(1) = TV(uint16_t, 8); *(int32_t *)AP(2) = TV(uint16_t, 10); RET(!!(TV(uint32_t, 0) & 2)); }
NVN_QUEUED(nvnTextureViewGetFormat) { *(uint32_t *)AP(1) = TV(uint32_t, 12); RET(!!(TV(uint32_t, 0) & 4)); }
NVN_QUEUED(nvnTextureViewGetSwizzle) { NvnTextureView *v = AP(0); for (int i = 0; i < 4; i++) *(uint32_t *)AP(1 + i) = v->swizzle[i]; RET(!!(v->setmask & 8)); }
NVN_QUEUED(nvnTextureViewGetDepthStencilMode) { NvnTextureView *v = AP(0); *(uint32_t *)AP(1) = v->ds_mode; RET(!!(v->setmask & 16)); }
NVN_QUEUED(nvnTextureViewGetTarget) { NvnTextureView *v = AP(0); *(uint32_t *)AP(1) = v->target; RET(!!(v->setmask & 32)); }
NVN_QUEUED(nvnTextureViewCompare) { RET(memcmp(AP(0), AP(1), 0x1C) == 0); }

NVN_QUEUED(nvnTextureWriteTexels) {
    // (texture, view, region, data) -- linear data into block-linear storage
    NvnTexture *t = HOST(NvnTexture, A(0));
    const int32_t *r = AP(2);  // xoffset, yoffset, zoffset, width, height, depth
    LevelLayout l = tegra_level(&t->layout, 0);
    if (r && r[0] == 0 && r[1] == 0 && (uint32_t)r[3] == t->width && (uint32_t)r[4] == t->height && nvn_texture_pitch(t->flags)) {
        uint64_t row = (uint64_t)l.wb * t->layout.fmt->bpb;  // pitch-linear: rows at the texture's stride
        for (uint32_t y = 0; y < l.hb && t->stride >= row; y++)
            memcpy((uint8_t *)(uintptr_t)t->addr + y * t->stride, (const uint8_t *)AP(3) + y * row, row);
        rq_call(rq_pool_written, t->addr, nvn_texture_storage_size(t), 0, NULL, 0);
    } else if (r && r[0] == 0 && r[1] == 0 && (uint32_t)r[3] == t->width && (uint32_t)r[4] == t->height) {
        tegra_swizzle(AP(3), (uint8_t *)(uintptr_t)t->addr + l.offset, l.wb, l.hb, r[5] > 0 ? (uint32_t)r[5] : 1,
                      t->layout.fmt->bpb, l.block_height_log2, l.block_depth_log2);
        rq_call(rq_pool_written, t->addr, tegra_total_size(&t->layout), 0, NULL, 0);
    } else {
        LOG("[nvn] partial WriteTexels not implemented\n");
    }
}
NVN(nvnTextureWriteTexelsStrided) { LOG("[nvn] WriteTexelsStrided not implemented\n"); (void)c; }
NVN(nvnTextureReadTexels) { LOG("[nvn] ReadTexels not implemented\n"); (void)c; }
NVN(nvnTextureReadTexelsStrided) { (void)c; }

// ================================================================== samplers
// SamplerBuilder: device@0 then an NvnSamplerDesc at 8
#define SD ((NvnSamplerDesc *)(AP(0) + 8))
NVN_QUEUED(nvnSamplerBuilderSetDevice) { G(uint64_t, A(0), 0) = A(1); }
NVN_QUEUED(nvnSamplerBuilderSetDefaults) {
    NvnSamplerDesc *d = SD;
    memset(d, 0, sizeof *d);
    d->min_filter = 0; d->mag_filter = 0;
    d->wrap[0] = d->wrap[1] = d->wrap[2] = 1;  // REPEAT
    d->lod_min = 0; d->lod_max = 1000.0f; d->max_aniso = 1.0f;
    d->compare_func = 4;
}
NVN_QUEUED(nvnSamplerBuilderSetMinMagFilter) { SD->min_filter = (uint32_t)A(1); SD->mag_filter = (uint32_t)A(2); }
NVN_QUEUED(nvnSamplerBuilderSetWrapMode) { SD->wrap[0] = (uint32_t)A(1); SD->wrap[1] = (uint32_t)A(2); SD->wrap[2] = (uint32_t)A(3); }
NVN_QUEUED(nvnSamplerBuilderSetLodClamp) { SD->lod_min = AF(0); SD->lod_max = AF(1); }
NVN_QUEUED(nvnSamplerBuilderSetLodBias) { SD->lod_bias = AF(0); }
NVN_QUEUED(nvnSamplerBuilderSetCompare) { SD->compare_mode = (uint32_t)A(1); SD->compare_func = (uint32_t)A(2); }
NVN_QUEUED(nvnSamplerBuilderSetBorderColor) { memcpy(SD->border, AP(1), 16); }
NVN_QUEUED(nvnSamplerBuilderSetBorderColori) { memcpy(SD->border, AP(1), 16); }
NVN_QUEUED(nvnSamplerBuilderSetBorderColorui) { memcpy(SD->border, AP(1), 16); }
NVN_QUEUED(nvnSamplerBuilderSetMaxAnisotropy) { SD->max_aniso = AF(0); }
NVN_QUEUED(nvnSamplerBuilderSetReductionFilter) { SD->reduction = (uint32_t)A(1); }
NVN_QUEUED(nvnSamplerBuilderSetLodSnap) { (void)c; }
NVN_QUEUED(nvnSamplerBuilderGetDevice) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnSamplerBuilderGetMinMagFilter) { *(uint32_t *)AP(1) = SD->min_filter; *(uint32_t *)AP(2) = SD->mag_filter; }
NVN_QUEUED(nvnSamplerBuilderGetWrapMode) { for (int i = 0; i < 3; i++) *(uint32_t *)AP(1 + i) = SD->wrap[i]; }
NVN_QUEUED(nvnSamplerBuilderGetLodClamp) { *(float *)AP(1) = SD->lod_min; *(float *)AP(2) = SD->lod_max; }
NVN_QUEUED(nvnSamplerBuilderGetLodBias) { RETF(SD->lod_bias); }
NVN_QUEUED(nvnSamplerBuilderGetCompare) { *(uint32_t *)AP(1) = SD->compare_mode; *(uint32_t *)AP(2) = SD->compare_func; }
NVN_QUEUED(nvnSamplerBuilderGetBorderColor) { memcpy(AP(1), SD->border, 16); }
NVN_QUEUED(nvnSamplerBuilderGetBorderColori) { memcpy(AP(1), SD->border, 16); }
NVN_QUEUED(nvnSamplerBuilderGetBorderColorui) { memcpy(AP(1), SD->border, 16); }
NVN_QUEUED(nvnSamplerBuilderGetMaxAnisotropy) { RETF(SD->max_aniso); }
NVN_QUEUED(nvnSamplerBuilderGetReductionFilter) { RET(SD->reduction); }
NVN_QUEUED(nvnSamplerBuilderGetLodSnap) { RETF(0); }

NVN_QUEUED(nvnSamplerInitialize) {
    NvnSamplerDesc *d = malloc(sizeof *d);
    *d = *(NvnSamplerDesc *)(AP(1) + 8);
    SET_HOST(A(0), d);
    RET(1);
}
NVN_QUEUED(nvnSamplerFinalize) { rq_call(rq_free, (uint64_t)(uintptr_t)HOST(NvnSamplerDesc, A(0)), 0, 0, NULL, 0); SET_HOST(A(0), 0); }
NVN_QUEUED(nvnSamplerSetDebugLabel) { (void)c; }
#define SMP HOST(NvnSamplerDesc, A(0))
NVN_QUEUED(nvnSamplerGetMinMagFilter) { *(uint32_t *)AP(1) = SMP->min_filter; *(uint32_t *)AP(2) = SMP->mag_filter; }
NVN_QUEUED(nvnSamplerGetWrapMode) { for (int i = 0; i < 3; i++) *(uint32_t *)AP(1 + i) = SMP->wrap[i]; }
NVN_QUEUED(nvnSamplerGetLodClamp) { *(float *)AP(1) = SMP->lod_min; *(float *)AP(2) = SMP->lod_max; }
NVN_QUEUED(nvnSamplerGetLodBias) { RETF(SMP->lod_bias); }
NVN_QUEUED(nvnSamplerGetCompare) { *(uint32_t *)AP(1) = SMP->compare_mode; *(uint32_t *)AP(2) = SMP->compare_func; }
NVN_QUEUED(nvnSamplerGetBorderColor) { memcpy(AP(1), SMP->border, 16); }
NVN_QUEUED(nvnSamplerGetBorderColori) { memcpy(AP(1), SMP->border, 16); }
NVN_QUEUED(nvnSamplerGetBorderColorui) { memcpy(AP(1), SMP->border, 16); }
NVN_QUEUED(nvnSamplerGetMaxAnisotropy) { RETF(SMP->max_aniso); }
NVN_QUEUED(nvnSamplerGetReductionFilter) { RET(SMP->reduction); }
NVN_QUEUED(nvnSamplerCompare) { RET(memcmp(HOST(NvnSamplerDesc, A(0)), HOST(NvnSamplerDesc, A(1)), sizeof(NvnSamplerDesc)) == 0); }
NVN_QUEUED(nvnSamplerGetDebugID) { RET(A(0)); }

// ================================================================== descriptor pools
NvnDescPool *g_texture_pools[64], *g_sampler_pools[64];
RT_ON_RESET(desc_pools_reset) { memset(g_texture_pools, 0, sizeof g_texture_pools); memset(g_sampler_pools, 0, sizeof g_sampler_pools); }

static NvnDescPool *desc_pool_init(uint64_t guest, uint64_t pool, uint64_t off, int count, size_t entry, NvnDescPool **reg) {
    NvnDescPool *d = calloc(1, sizeof *d);
    d->addr = HOST(NvnPool, pool)->storage + off;
    d->count = count;
    d->entries = calloc(count, entry);
    SET_HOST(guest, d);
    G(uint64_t, guest, 8) = pool;
    G(uint64_t, guest, 16) = off;
    G(uint32_t, guest, 24) = (uint32_t)count;
    for (int i = 0; i < 64; i++) if (!reg[i]) { reg[i] = d; break; }
    return d;
}

NVN(nvnTexturePoolInitialize) {
    desc_pool_init(A(0), A(1), A(2), (int)A(3), sizeof(NvnTexEntry), g_texture_pools);
    RET(1);
}
NVN(nvnTexturePoolFinalize) { (void)c; }
NVN_QUEUED(nvnTexturePoolSetDebugLabel) { (void)c; }
NVN_QUEUED(nvnTexturePoolGetMemoryPool) { RET(G(uint64_t, A(0), 8)); }
NVN_QUEUED(nvnTexturePoolGetMemoryOffset) { RET(G(uint64_t, A(0), 16)); }
NVN_QUEUED(nvnTexturePoolGetSize) { RET(G(uint32_t, A(0), 24)); }
// (the pools' entries are read when lists run: a registration is queued behind the lists recorded before it)
static void rq_register_texture(uint64_t entry, uint64_t tex, uint64_t has_view, void *view) {
    NvnTexEntry *e = (NvnTexEntry *)(uintptr_t)entry;
    pthread_mutex_lock(&g_slots_lock);
    texpool_slot_set(e, (NvnTexture *)(uintptr_t)tex);  // (and out of the list of the texture it named before)
    pthread_mutex_unlock(&g_slots_lock);
    e->has_view = has_view != 0;
    if (e->has_view) memcpy(&e->view, view, sizeof e->view);
}
static void register_texture(Cpu *c) {
    NvnDescPool *d = HOST(NvnDescPool, A(0));
    int id = (int)A(1);
    if (id < 0 || id >= d->count) return;
    NvnTexEntry *e = &((NvnTexEntry *)d->entries)[id];
    rq_call(rq_register_texture, (uint64_t)(uintptr_t)e, (uint64_t)(uintptr_t)HOST(NvnTexture, A(2)), A(3) != 0,
            A(3) ? AP(3) : NULL, A(3) ? sizeof e->view : 0);
}
NVN_QUEUED(nvnTexturePoolRegisterTexture) { register_texture(c); }
NVN_QUEUED(nvnTexturePoolRegisterImage) { register_texture(c); }

NVN(nvnSamplerPoolInitialize) {
    desc_pool_init(A(0), A(1), A(2), (int)A(3), sizeof(NvnSamplerDesc), g_sampler_pools);
    RET(1);
}
NVN(nvnSamplerPoolFinalize) { (void)c; }
NVN_QUEUED(nvnSamplerPoolSetDebugLabel) { (void)c; }
NVN_QUEUED(nvnSamplerPoolGetMemoryPool) { RET(G(uint64_t, A(0), 8)); }
NVN_QUEUED(nvnSamplerPoolGetMemoryOffset) { RET(G(uint64_t, A(0), 16)); }
NVN_QUEUED(nvnSamplerPoolGetSize) { RET(G(uint32_t, A(0), 24)); }
NVN_QUEUED(nvnSamplerPoolRegisterSampler) {
    NvnDescPool *d = HOST(NvnDescPool, A(0));
    int id = (int)A(1);
    if (id >= 0 && id < d->count)
        rq_call(rq_register_sampler, (uint64_t)(uintptr_t)&((NvnSamplerDesc *)d->entries)[id], 0, 0, HOST(NvnSamplerDesc, A(2)),
                sizeof(NvnSamplerDesc));
}
NVN_QUEUED(nvnSamplerPoolRegisterSamplerBuilder) {
    NvnDescPool *d = HOST(NvnDescPool, A(0));
    int id = (int)A(1);
    if (id >= 0 && id < d->count)
        rq_call(rq_register_sampler, (uint64_t)(uintptr_t)&((NvnSamplerDesc *)d->entries)[id], 0, 0, AP(2) + 8,
                sizeof(NvnSamplerDesc));
}

NvnDescPool *nvn_find_pool(NvnDescPool **reg, uint64_t guest_pool) {
    return guest_pool ? HOST(NvnDescPool, guest_pool) : NULL;
}

// ================================================================== programs
NVN_QUEUED(nvnProgramInitialize) { SET_HOST(A(0), calloc(1, sizeof(NvnProgram))); RET(1); }
NVN_QUEUED(nvnProgramFinalize) { rq_call(rq_free, (uint64_t)(uintptr_t)HOST(NvnProgram, A(0)), 0, 0, NULL, 0); SET_HOST(A(0), 0); }
NVN_QUEUED(nvnProgramSetDebugLabel) { (void)c; }
NVN_QUEUED(nvnProgramSetSampleShading) { (void)c; }
NVN_QUEUED(nvnProgramSetSubroutineLinkage) { RET(1); }
// (measurement, LARECOMP_PROG_STATS=1) when each program got its shaders, so the renderer can log how long before
// its first draw that was
#define SETAT_N 8192
static struct { uint64_t p, ns; } g_setat[SETAT_N];
static void setat_put(uint64_t p, uint64_t ns) {
    uint32_t i = (uint32_t)(p >> 4) & (SETAT_N - 1);
    for (int k = 0; k < SETAT_N && g_setat[i].p && g_setat[i].p != p; k++) i = (i + 1) & (SETAT_N - 1);
    g_setat[i].p = p, g_setat[i].ns = ns;
}
uint64_t nvn_program_set_ns(const void *p) {
    uint32_t i = (uint32_t)((uint64_t)(uintptr_t)p >> 4) & (SETAT_N - 1);
    for (int k = 0; k < SETAT_N && g_setat[i].p; k++, i = (i + 1) & (SETAT_N - 1))
        if (g_setat[i].p == (uint64_t)(uintptr_t)p) return g_setat[i].ns;
    return 0;
}

static void set_shaders(Cpu *c, int stride) {
    NvnProgram *p = HOST(NvnProgram, A(0));
    int n = (int)A(1);
    const uint8_t *data = AP(2);  // NVNshaderData[n] = {u64 data (GPU addr), const void* control}
    memset(p->stages, 0, sizeof p->stages);
    p->stage_mask = 0;
    p->backend = NULL;
    for (int i = 0; i < n; i++) {
        uint64_t code = *(uint64_t *)(data + i * stride);
        const uint8_t *control = (const uint8_t *)(uintptr_t) * (uint64_t *)(data + i * stride + 8);
        // stage from the Maxwell shader program header (after the 0x30-byte NVN header)
        uint32_t sph0 = *(uint32_t *)(uintptr_t)(code + 0x30);
        uint32_t stage;
        switch ((sph0 >> 10) & 0xF) {
        case 1: stage = 0; break;  // vertex
        case 5: stage = 1; break;  // fragment
        case 4: stage = 2; break;  // geometry
        case 2: stage = 3; break;  // tess control
        case 3: stage = 4; break;  // tess eval
        default: stage = 5; break; // compute (no SPH)
        }
        if (*(uint32_t *)(uintptr_t)code != 0x12345678) stage = 5;
        p->stages[stage].stage = stage;
        p->stages[stage].code_addr = code;
        p->stages[stage].control = control;
        p->stages[stage].const_offset = *(const uint32_t *)(control + 0x700);
        p->stages[stage].const_size = *(const uint32_t *)(control + 0x6FC);
        p->stage_mask |= 1u << stage;
    }
    if ((p->stage_mask & 3) == 3) {  // (compile-ahead: a program set now is often drawn much later; shader_ahead.h)
        const uint8_t *code[3] = {(const uint8_t *)(uintptr_t)p->stages[0].code_addr, (const uint8_t *)(uintptr_t)p->stages[1].code_addr,
                                  (p->stage_mask & 4) ? (const uint8_t *)(uintptr_t)p->stages[2].code_addr : NULL};
        size_t cmax[3];
        for (int i = 0; i < 3; i++) cmax[i] = p->stages[i].const_offset ? p->stages[i].const_offset : 0x10000;
        shader_ahead_program_set(code, cmax);
    }
    static int stats = -1;
    if (stats < 0) stats = getenv("LARECOMP_PROG_STATS") != NULL;
    if (stats) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        setat_put((uint64_t)(uintptr_t)p, (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec);
    }
    RET(1);
}

NVN_QUEUED(nvnProgramSetShaders) { set_shaders(c, 16); }    // NVNshaderData {data, control}
NVN_QUEUED(nvnProgramSetShadersExt) { set_shaders(c, 24); } // NVNshaderDataExt {data, control, debug hash}

// ================================================================== window
// WindowBuilder: device@0 native@8 num@0x10 textures@0x18 interval@0x20 active@0x24
NVN_QUEUED(nvnWindowBuilderSetDevice) { G(uint64_t, A(0), 0) = A(1); }
NVN_QUEUED(nvnWindowBuilderSetDefaults) { memset(AP(0) + 8, 0, 0x20); G(uint32_t, A(0), 0x20) = 1; }
NVN_QUEUED(nvnWindowBuilderSetNativeWindow) { G(uint64_t, A(0), 8) = A(1); }
NVN_QUEUED(nvnWindowBuilderSetTextures) { G(uint32_t, A(0), 0x10) = (uint32_t)A(1); G(uint64_t, A(0), 0x18) = A(2); }
NVN_QUEUED(nvnWindowBuilderSetPresentInterval) { G(uint32_t, A(0), 0x20) = (uint32_t)A(1); }
NVN_QUEUED(nvnWindowBuilderSetNumActiveTextures) { G(uint32_t, A(0), 0x24) = (uint32_t)A(1); }
NVN_QUEUED(nvnWindowBuilderGetDevice) { RET(G(uint64_t, A(0), 0)); }
NVN_QUEUED(nvnWindowBuilderGetNativeWindow) { RET(G(uint64_t, A(0), 8)); }
NVN_QUEUED(nvnWindowBuilderGetNumTextures) { RET(G(uint32_t, A(0), 0x10)); }
NVN_QUEUED(nvnWindowBuilderGetTexture) {
    int i = (int)A(1);
    RET(i < (int)G(uint32_t, A(0), 0x10) ? ((uint64_t *)(uintptr_t)G(uint64_t, A(0), 0x18))[i] : 0);
}
NVN_QUEUED(nvnWindowBuilderGetPresentInterval) { RET(G(uint32_t, A(0), 0x20)); }
NVN_QUEUED(nvnWindowBuilderGetNumActiveTextures) { RET(G(uint32_t, A(0), 0x24)); }

NVN(nvnWindowInitialize) {
    NvnWindow *w = calloc(1, sizeof *w);
    w->num = (int)G(uint32_t, A(1), 0x10);
    if (w->num > 8) w->num = 8;
    memcpy(w->textures, (void *)(uintptr_t)G(uint64_t, A(1), 0x18), w->num * 8);
    w->interval = (int)G(uint32_t, A(1), 0x20);
    w->active = G(uint32_t, A(1), 0x24) ? (int)G(uint32_t, A(1), 0x24) : w->num;
    SET_HOST(A(0), w);
    LOG("[nvn] window with %d textures\n", w->num);
    RET(1);
}
NVN(nvnWindowFinalize) { (void)c; }
NVN_QUEUED(nvnWindowSetDebugLabel) { (void)c; }
#define WIN HOST(NvnWindow, A(0))
NVN_QUEUED(nvnWindowGetNativeWindow) { RET(0); }
NVN_QUEUED(nvnWindowGetNumTextures) { RET(WIN->num); }
NVN_QUEUED(nvnWindowGetNumActiveTextures) { RET(WIN->active); }
NVN_QUEUED(nvnWindowSetNumActiveTextures) { WIN->active = (int)A(1); }
NVN_QUEUED(nvnWindowGetPresentInterval) { RET(WIN->interval); }
NVN_QUEUED(nvnWindowSetPresentInterval) { WIN->interval = (int)A(1); }
NVN(nvnWindowSetCrop) { int *cr = WIN->crop; cr[0] = (int)A(1); cr[1] = (int)A(2); cr[2] = (int)A(3); cr[3] = (int)A(4); }
NVN_QUEUED(nvnWindowGetCrop) { memcpy(AP(1), WIN->crop, 16); }
NVN_QUEUED(nvnWindowAcquireTexture) {
    NvnWindow *w = WIN;
    if (A(1)) sync_of(A(1))->signaled = 1;
    *(int32_t *)AP(2) = w->next;
    w->next = (w->next + 1) % (w->active ? w->active : 1);
    RET(0);  // NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_SUCCESS
}
NVN_QUEUED(nvnQueueAcquireTexture) {
    NvnWindow *w = HOST(NvnWindow, A(1));
    *(int32_t *)AP(2) = w->next;
    w->next = (w->next + 1) % (w->active ? w->active : 1);
    RET(0);
}
extern __thread uint64_t g_blocked_ns;  // kernel.c: this thread's time blocked in waits / sleeps
// The Switch's display takes a new image at most once per present interval (vsyncs of 1/60 s). Games that pace
// themselves through presenting (SMM2: it doesn't wait for the vsync event) would otherwise run as fast as the host
// can draw, their logic too (a fixed step per frame). Presents are spaced to the interval on a 60 Hz clock.
// RECOMP_NO_DISPLAY_PACE=1: off.
static void display_pace(int interval) {
    static uint64_t next;
    static int off = -1;
    if (off < 0) off = getenv("RECOMP_NO_DISPLAY_PACE") != NULL;
    if (off || interval <= 0) return;
    const uint64_t vsync = 1000000000ull / 60;
    uint64_t now = plat_now_ns();
    if (next > now && next - now < 4 * vsync) {
        plat_sleep_until_ns(next);  // (not nanosleep: on Windows it may wake on the 15.6 ms scheduler tick)
        g_blocked_ns += plat_now_ns() - now;  // (idle, not the frame's work: exec.c vk_pace_frame)
        now = next;
    } else if (next + 2 * vsync < now) {
        next = now;  // (a hitch or the first frame: start over from now)
    }
    next = (next > now ? next : now) + (uint64_t)interval * vsync;
}

// Frames the game runs without waiting for the display and without a window image, while a mod fast-forwards
// (games/smm2/mods/quick_retry.c: a miss's animation and the restart): the frame's GPU work and the per-frame work of
// the renderers still run. It counts down by one per frame, so a mod that loses track can't leave it on.
_Atomic int g_present_hidden;
bool g_frame_hidden;  // (this present's: the backends read it)
static pthread_mutex_t g_present_mx = PTHREAD_MUTEX_INITIALIZER;  // (nvn_represent)
static _Atomic uint64_t g_game_present_ns;                        // the game's last present

NVN_QUEUED(nvnQueuePresentTexture) {
    NvnWindow *w = HOST(NvnWindow, A(1));
    int i = (int)A(2);
    int hidden = atomic_load(&g_present_hidden);
    bool hide = hidden > 0;
    if (hide) atomic_compare_exchange_strong(&g_present_hidden, &hidden, hidden - 1);
    // (the pacing sleep and the drawable wait are the console's present wait: the thread's core is free meanwhile)
    kernel_host_wait_begin();
    if (!hide) display_pace(w->interval);
    // (on the render thread, behind this frame's lists; waits here only for the frame before to be presented)
    rq_trace("present", 0, 0, 0);
    nvn_sync_trace("present", 0, 0, 0);
    if (i >= 0 && i < w->num) {
        rq_present(rq_do_present, (uint64_t)(uintptr_t)HOST(NvnTexture, w->textures[i]), hide, 0);
        if (rq_on()) {  // (the frame clock on the game's thread: vulkan/device.c, where the present calls input_frame)
            static _Atomic uint64_t game_frames;
            extern void input_frame(uint64_t frame);
            input_frame(atomic_fetch_add(&game_frames, 1) + 1);
        }
    }
    kernel_host_wait_end();
}

// A game thread waiting in a host dialog (runtime/ui/menu.mm menu_keyboard_run) presents the last frame again so the
// overlay keeps drawing and taking input. The game's render thread may go on presenting meanwhile: two threads in the
// backend and in the overlay's ImGui frame (ImGui asserted: "Forgot to call Render()"). So the dialog presents only
// while the game hasn't for 100 ms (the game's own presents draw the dialog otherwise), one present at a time.
void nvn_represent(void) {
    extern void backend_represent(void);
    if (plat_now_ns() - atomic_load(&g_game_present_ns) < 100000000ull) {
        struct timespec ts = {0, 16000000};
        nanosleep(&ts, NULL);
        return;
    }
    rq_drain();
    pthread_mutex_lock(&g_present_mx);
    backend_represent();
    pthread_mutex_unlock(&g_present_mx);
}

// ================================================================== small state objects
// BlendState (8): target, srcC, dstC, srcA, dstA, eqC, eqA, advanced
NVN_QUEUED(nvnBlendStateSetDefaults) {
    uint8_t *b = AP(0);
    b[0] = 0; b[1] = 2; b[2] = 1; b[3] = 2; b[4] = 1; b[5] = 1; b[6] = 1; b[7] = 0;
}
NVN_QUEUED(nvnBlendStateSetBlendTarget) { G(uint8_t, A(0), 0) = (uint8_t)A(1); }
NVN_QUEUED(nvnBlendStateSetBlendFunc) {
    uint8_t *b = AP(0);
    b[1] = (uint8_t)A(1); b[2] = (uint8_t)A(2); b[3] = (uint8_t)A(3); b[4] = (uint8_t)A(4);
}
NVN_QUEUED(nvnBlendStateSetBlendEquation) { G(uint8_t, A(0), 5) = (uint8_t)A(1); G(uint8_t, A(0), 6) = (uint8_t)A(2); }
NVN_QUEUED(nvnBlendStateSetAdvancedMode) { G(uint8_t, A(0), 7) = (uint8_t)A(1); }
NVN_QUEUED(nvnBlendStateSetAdvancedOverlap) { (void)c; }
NVN_QUEUED(nvnBlendStateSetAdvancedPremultipliedSrc) { (void)c; }
NVN_QUEUED(nvnBlendStateSetAdvancedNormalizedDst) { (void)c; }
NVN_QUEUED(nvnBlendStateGetBlendTarget) { RET(G(uint8_t, A(0), 0)); }
NVN_QUEUED(nvnBlendStateGetBlendFunc) {
    uint8_t *b = AP(0);
    for (int i = 0; i < 4; i++) *(uint32_t *)AP(1 + i) = b[1 + i];
}
NVN_QUEUED(nvnBlendStateGetBlendEquation) { *(uint32_t *)AP(1) = G(uint8_t, A(0), 5); *(uint32_t *)AP(2) = G(uint8_t, A(0), 6); }
NVN_QUEUED(nvnBlendStateGetAdvancedMode) { RET(G(uint8_t, A(0), 7)); }
NVN_QUEUED(nvnBlendStateGetAdvancedOverlap) { RET(0); }
NVN_QUEUED(nvnBlendStateGetAdvancedPremultipliedSrc) { RET(1); }
NVN_QUEUED(nvnBlendStateGetAdvancedNormalizedDst) { RET(1); }

// ChannelMaskState (4): 4 bits per target
NVN_QUEUED(nvnChannelMaskStateSetDefaults) { G(uint32_t, A(0), 0) = 0xFFFFFFFF; }
NVN_QUEUED(nvnChannelMaskStateSetChannelMask) {
    int t = (int)A(1);
    uint32_t m = (A(2) ? 1 : 0) | (A(3) ? 2 : 0) | (A(4) ? 4 : 0) | (A(5) ? 8 : 0);
    G(uint32_t, A(0), 0) = (G(uint32_t, A(0), 0) & ~(0xFu << (t * 4))) | (m << (t * 4));
}
NVN_QUEUED(nvnChannelMaskStateGetChannelMask) {
    uint32_t m = G(uint32_t, A(0), 0) >> ((int)A(1) * 4);
    for (int i = 0; i < 4; i++) *(uint8_t *)AP(2 + i) = (m >> i) & 1;
}

// ColorState (4): blend enable mask, logic op, alpha test
NVN_QUEUED(nvnColorStateSetDefaults) { G(uint8_t, A(0), 0) = 0; G(uint8_t, A(0), 1) = 3; G(uint8_t, A(0), 2) = 8; }
NVN_QUEUED(nvnColorStateSetBlendEnable) {
    uint8_t m = G(uint8_t, A(0), 0), bit = (uint8_t)(1u << A(1));
    G(uint8_t, A(0), 0) = A(2) ? (m | bit) : (m & ~bit);
}
NVN_QUEUED(nvnColorStateSetLogicOp) { G(uint8_t, A(0), 1) = (uint8_t)A(1); }
NVN_QUEUED(nvnColorStateSetAlphaTest) { G(uint8_t, A(0), 2) = (uint8_t)A(1); }
NVN_QUEUED(nvnColorStateGetBlendEnable) { RET((G(uint8_t, A(0), 0) >> A(1)) & 1); }
NVN_QUEUED(nvnColorStateGetLogicOp) { RET(G(uint8_t, A(0), 1)); }
NVN_QUEUED(nvnColorStateGetAlphaTest) { RET(G(uint8_t, A(0), 2)); }

// DepthStencilState (8): [0]=depthTest [1]=depthWrite [2]=depthFunc [3]=stencilTest
//   [4]=front func|back func<<4 [5..7]=ops (front fail,zfail,zpass / back) in 4-bit fields
NVN_QUEUED(nvnDepthStencilStateSetDefaults) {
    uint8_t *d = AP(0);
    d[0] = 0; d[1] = 1; d[2] = 2; d[3] = 0; d[4] = 0x88;
    d[5] = 0x11; d[6] = 0x11; d[7] = 0x11;
}
NVN_QUEUED(nvnDepthStencilStateSetDepthTestEnable) { G(uint8_t, A(0), 0) = (uint8_t)A(1); }
NVN_QUEUED(nvnDepthStencilStateSetDepthWriteEnable) { G(uint8_t, A(0), 1) = (uint8_t)A(1); }
NVN_QUEUED(nvnDepthStencilStateSetDepthFunc) { G(uint8_t, A(0), 2) = (uint8_t)A(1); }
NVN_QUEUED(nvnDepthStencilStateSetStencilTestEnable) { G(uint8_t, A(0), 3) = (uint8_t)A(1); }
NVN_QUEUED(nvnDepthStencilStateSetStencilFunc) {
    uint8_t *d = AP(0);
    int face = (int)A(1);  // 1 front, 2 back, 3 both
    if (face & 1) d[4] = (d[4] & 0xF0) | (A(2) & 0xF);
    if (face & 2) d[4] = (d[4] & 0x0F) | (uint8_t)((A(2) & 0xF) << 4);
}
NVN_QUEUED(nvnDepthStencilStateSetStencilOp) {
    uint8_t *d = AP(0);
    int face = (int)A(1);
    uint32_t ops = (uint32_t)((A(2) & 0xF) | (A(3) & 0xF) << 4 | (A(4) & 0xF) << 8);
    uint32_t packed = d[5] | d[6] << 8 | d[7] << 16;
    if (face & 1) packed = (packed & ~0xFFFu) | ops;
    if (face & 2) packed = (packed & 0xFFF) | ops << 12;
    d[5] = (uint8_t)packed; d[6] = (uint8_t)(packed >> 8); d[7] = (uint8_t)(packed >> 16);
}
NVN_QUEUED(nvnDepthStencilStateGetDepthTestEnable) { RET(G(uint8_t, A(0), 0)); }
NVN_QUEUED(nvnDepthStencilStateGetDepthWriteEnable) { RET(G(uint8_t, A(0), 1)); }
NVN_QUEUED(nvnDepthStencilStateGetDepthFunc) { RET(G(uint8_t, A(0), 2)); }
NVN_QUEUED(nvnDepthStencilStateGetStencilTestEnable) { RET(G(uint8_t, A(0), 3)); }
NVN_QUEUED(nvnDepthStencilStateGetStencilFunc) { RET((A(1) & 2) ? G(uint8_t, A(0), 4) >> 4 : G(uint8_t, A(0), 4) & 0xF); }
NVN_QUEUED(nvnDepthStencilStateGetStencilOp) {
    uint8_t *d = AP(0);
    uint32_t packed = d[5] | d[6] << 8 | d[7] << 16;
    if (A(1) & 2) packed >>= 12;
    for (int i = 0; i < 3; i++) *(uint32_t *)AP(2 + i) = (packed >> (4 * i)) & 0xF;
}

// MultisampleState (0x18): enable@0 samples@4 raster@8 a2c@0xC a2cdither@0xD cov2color@0xE output@0xF
NVN_QUEUED(nvnMultisampleStateSetDefaults) { memset(AP(0), 0, 0x18); G(uint8_t, A(0), 0) = 1; G(uint8_t, A(0), 0xD) = 1; }
NVN_QUEUED(nvnMultisampleStateSetMultisampleEnable) { G(uint8_t, A(0), 0) = (uint8_t)A(1); }
NVN_QUEUED(nvnMultisampleStateSetSamples) { G(uint32_t, A(0), 4) = (uint32_t)A(1); }
NVN_QUEUED(nvnMultisampleStateSetRasterSamples) { G(uint32_t, A(0), 8) = (uint32_t)A(1); }
NVN_QUEUED(nvnMultisampleStateSetAlphaToCoverageEnable) { G(uint8_t, A(0), 0xC) = (uint8_t)A(1); }
NVN_QUEUED(nvnMultisampleStateSetAlphaToCoverageDither) { G(uint8_t, A(0), 0xD) = (uint8_t)A(1); }
NVN_QUEUED(nvnMultisampleStateSetCoverageToColorEnable) { G(uint8_t, A(0), 0xE) = (uint8_t)A(1); }
NVN_QUEUED(nvnMultisampleStateSetCoverageToColorOutput) { G(uint8_t, A(0), 0xF) = (uint8_t)A(1); }
NVN_QUEUED(nvnMultisampleStateSetCoverageModulationMode) { G(uint8_t, A(0), 0x10) = (uint8_t)A(1); }
NVN_QUEUED(nvnMultisampleStateSetSampleLocations) { (void)c; }
NVN_QUEUED(nvnMultisampleStateSetSampleLocationsEnable) { (void)c; }
NVN_QUEUED(nvnMultisampleStateSetSampleLocationsGridEnable) { (void)c; }
NVN_QUEUED(nvnMultisampleStateGetMultisampleEnable) { RET(G(uint8_t, A(0), 0)); }
NVN_QUEUED(nvnMultisampleStateGetSamples) { RET(G(uint32_t, A(0), 4)); }
NVN_QUEUED(nvnMultisampleStateGetRasterSamples) { RET(G(uint32_t, A(0), 8)); }
NVN_QUEUED(nvnMultisampleStateGetAlphaToCoverageEnable) { RET(G(uint8_t, A(0), 0xC)); }
NVN_QUEUED(nvnMultisampleStateGetAlphaToCoverageDither) { RET(G(uint8_t, A(0), 0xD)); }
NVN_QUEUED(nvnMultisampleStateGetCoverageToColorEnable) { RET(G(uint8_t, A(0), 0xE)); }
NVN_QUEUED(nvnMultisampleStateGetCoverageToColorOutput) { RET(G(uint8_t, A(0), 0xF)); }
NVN_QUEUED(nvnMultisampleStateGetCoverageModulationMode) { RET(G(uint8_t, A(0), 0x10)); }
NVN_QUEUED(nvnMultisampleStateGetSampleLocationsEnable) { RET(0); }
NVN_QUEUED(nvnMultisampleStateGetSampleLocationsGrid) { (void)c; }
NVN_QUEUED(nvnMultisampleStateGetSampleLocationsGridEnable) { RET(0); }

// PolygonState (4): cull, front face, polygon mode, offset enables
NVN_QUEUED(nvnPolygonStateSetDefaults) { uint8_t *p = AP(0); p[0] = 0; p[1] = 1; p[2] = 2; p[3] = 0; }
NVN_QUEUED(nvnPolygonStateSetCullFace) { G(uint8_t, A(0), 0) = (uint8_t)A(1); }
NVN_QUEUED(nvnPolygonStateSetFrontFace) { G(uint8_t, A(0), 1) = (uint8_t)A(1); }
NVN_QUEUED(nvnPolygonStateSetPolygonMode) { G(uint8_t, A(0), 2) = (uint8_t)A(1); }
NVN_QUEUED(nvnPolygonStateSetPolygonOffsetEnables) { G(uint8_t, A(0), 3) = (uint8_t)A(1); }
NVN_QUEUED(nvnPolygonStateGetCullFace) { RET(G(uint8_t, A(0), 0)); }
NVN_QUEUED(nvnPolygonStateGetFrontFace) { RET(G(uint8_t, A(0), 1)); }
NVN_QUEUED(nvnPolygonStateGetPolygonMode) { RET(G(uint8_t, A(0), 2)); }
NVN_QUEUED(nvnPolygonStateGetPolygonOffsetEnables) { RET(G(uint8_t, A(0), 3)); }

// VertexAttribState (4): format bits 0-7, stream bits 8-12, relative offset bits 13-31
NVN_QUEUED(nvnVertexAttribStateSetDefaults) { G(uint32_t, A(0), 0) = 0; }
NVN_QUEUED(nvnVertexAttribStateSetFormat) {
    uint32_t v = G(uint32_t, A(0), 0);
    G(uint32_t, A(0), 0) = (v & 0x1F00) | (uint32_t)(A(1) & 0xFF) | (uint32_t)(A(2) << 13);
}
NVN_QUEUED(nvnVertexAttribStateSetStreamIndex) {
    G(uint32_t, A(0), 0) = (G(uint32_t, A(0), 0) & ~0x1F00u) | (uint32_t)((A(1) & 0x1F) << 8);
}
NVN_QUEUED(nvnVertexAttribStateGetFormat) {
    uint32_t v = G(uint32_t, A(0), 0);
    *(uint32_t *)AP(1) = v & 0xFF;
    *(int64_t *)AP(2) = v >> 13;
}
NVN_QUEUED(nvnVertexAttribStateGetStreamIndex) { RET((G(uint32_t, A(0), 0) >> 8) & 0x1F); }

// VertexStreamState (8): stride u32, divisor u32
NVN_QUEUED(nvnVertexStreamStateSetDefaults) { G(uint64_t, A(0), 0) = 0; }
NVN_QUEUED(nvnVertexStreamStateSetStride) { G(uint32_t, A(0), 0) = (uint32_t)A(1); }
NVN_QUEUED(nvnVertexStreamStateSetDivisor) { G(uint32_t, A(0), 4) = (uint32_t)A(1); }
NVN_QUEUED(nvnVertexStreamStateGetStride) { RET(G(uint32_t, A(0), 0)); }
NVN_QUEUED(nvnVertexStreamStateGetDivisor) { RET(G(uint32_t, A(0), 4)); }

// ---- (render queue) a texture's end and the present, in order with the lists
static void rq_texture_final(uint64_t tex, uint64_t b, uint64_t c, void *blob) {
    (void)b, (void)c, (void)blob;
    NvnTexture *t = (NvnTexture *)(uintptr_t)tex;
    // (the Switch keeps sampling a slot the texture was registered in, from the descriptor copied there; here the
    // slot pointed at this object, so it is emptied before the object goes: #121)
    pthread_mutex_lock(&g_slots_lock);
    int n = texpool_slots_empty(t);
    pthread_mutex_unlock(&g_slots_lock);
    static int nlog;
    if (n && (nlog < 8 || (nlog & 1023) == 0))
        LOG("[nvn] texture %p (%ux%u fmt %#x %s) finalized while %d texture-pool slot(s) named it: emptied (%d so far, #121)\n",
            (void *)t, t->width, t->height, t->format, t->label, n, nlog + 1);
    if (n) nlog++;
    backend_texture_destroyed(t);
    free(t);
}
static void rq_do_present(uint64_t tex, uint64_t hidden, uint64_t c, void *blob) {
    (void)c, (void)blob;
    pthread_mutex_lock(&g_present_mx);
    g_frame_hidden = hidden != 0;  // (this present's: the backends read it)
    if (g_frame_hidden) {
        // (a game's host-drawn screens tick once per presented frame, from the menu layer: they go on ticking, unseen.
        // Here, as the menu layer's tick: the present before may still draw them while the game queues this one)
        extern const uint8_t *game_overlay_image(int *w, int *h, int *full, uint64_t *seq);
        int ow, oh, of;
        uint64_t os;
        (void)game_overlay_image(&ow, &oh, &of, &os);
    }
    backend_present((NvnTexture *)(uintptr_t)tex);
    atomic_store(&g_game_present_ns, plat_now_ns());
    pthread_mutex_unlock(&g_present_mx);
}
