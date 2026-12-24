// NVN implemented on the host. Guest NVN objects hold a pointer to a host object at offset 0;
// builders and small state objects store their fields directly in guest memory.
#pragma once
#include "../hle.h"
#include "tegra.h"

#define NVN(name) HLE_FUNC(#name, hle_##name)

// argument helpers
#define A(i) (c->x[(i)])
#define AP(i) ((void *)(uintptr_t)c->x[(i)])
#define AF(i) (*(float *)&c->v[(i)])
#define RET(v) (c->x[0] = (uint64_t)(v))
#define RETF(f) do { c->v[0] = 0; *(float *)&c->v[0] = (f); } while (0)
#define HOST(T, guest) ((T *)(uintptr_t)(*(uint64_t *)(uintptr_t)(guest)))
#define SET_HOST(guest, p) (*(uint64_t *)(uintptr_t)(guest) = (uint64_t)(uintptr_t)(p))
#define G(T, base, off) (*(T *)((uint8_t *)(uintptr_t)(base) + (off)))

typedef struct NvnPool {
    uint64_t storage, size;
    uint32_t flags;
} NvnPool;

typedef struct NvnTexEntry NvnTexEntry;
typedef struct NvnTexture {
    TexLayout layout;
    uint32_t target, format, flags, width, height, depth, levels, samples, ds_mode;
    uint8_t swizzle[4];
    uint64_t stride;
    uint64_t addr;  // guest address of texel storage
    NvnPool *pool;
    uint64_t pool_offset;
    void *backend;  // renderer-side texture
    uint64_t debug_id;
    char label[64];
    NvnTexEntry *slots;  // the texture-pool slots that name it, linked through them (texpool_slots.h, #121)
} NvnTexture;

// Pitch-linear storage (rows of `stride` bytes) instead of block-linear: NVN_TEXTURE_FLAGS_LINEAR (0x10), and
// LINEAR_RENDER_TARGET (0x40), which SMM2's comment drawing canvas has (320x180 RGBA8, stride 4096, written by the
// CPU: read as block-linear, a drawn line came out as a column of blocks or dashes, and lines that changed few bytes
// were not noticed at all).
#define NVN_TEXTURE_FLAGS_PITCH 0x50u
static inline bool nvn_texture_pitch(uint32_t flags) { return (flags & NVN_TEXTURE_FLAGS_PITCH) != 0; }
// The bytes a texture's storage spans (pitch-linear: stride x rows of blocks x layers).
static inline uint64_t nvn_texture_storage_size(const NvnTexture *t) {
    if (nvn_texture_pitch(t->flags) && t->stride && t->layout.fmt) {
        uint64_t rows = (t->layout.height + t->layout.fmt->bh - 1) / t->layout.fmt->bh;
        return t->stride * rows * (t->layout.layers ? t->layout.layers : 1);
    }
    return tegra_total_size(&t->layout);
}

typedef struct {
    uint32_t min_filter, mag_filter, wrap[3], compare_mode, compare_func, reduction;
    float lod_min, lod_max, lod_bias, max_aniso;
    float border[4];
    void *backend;
} NvnSamplerDesc;

typedef struct {
    uint32_t setmask;  // which fields are overridden
    uint16_t base_level, num_levels, min_layer, num_layers;
    uint32_t format, target, ds_mode;
    uint8_t swizzle[4];
} NvnTextureView;  // our layout of the guest NVNtextureView (0x28 bytes)

struct NvnTexEntry {
    NvnTexture *tex;
    NvnTextureView view;
    bool has_view;
    bool emptied;              // its texture was finalized while registered here: nothing to sample (#121)
    NvnTexEntry *next, *prev;  // the other slots that name the same texture (texpool_slots.h)
};
#include "texpool_slots.h"

// A draw samples a slot whose texture the game finalized (texpool_slots.h): it gets nothing bound there, as an empty
// slot. Said a few times, so a missing image can be told from that (#121).
static inline void nvn_note_emptied_slot(const char *who, uint32_t tic) {
    static int n;
    if (n < 8 || (n & 1023) == 0) LOG("[%s] a draw samples texture-pool slot %u, whose texture was finalized: nothing bound (%d so far, #121)\n", who, tic, n + 1);
    n++;
}

typedef struct NvnDescPool {
    uint64_t addr;
    int count;
    void *entries;  // NvnTexEntry[] or NvnSamplerDesc[]
} NvnDescPool;

typedef struct NvnShaderStage {
    uint32_t stage;           // NVNshaderStage
    uint64_t code_addr;       // GPU (== CPU) address of the code
    const uint8_t *control;   // control section
    uint32_t const_offset, const_size;  // compiler constants (bound as c1), within the code blob
    void *backend;
} NvnShaderStage;

typedef struct NvnProgram {
    NvnShaderStage stages[6];
    uint32_t stage_mask;
    void *backend;
} NvnProgram;

typedef struct NvnWindow {
    uint64_t textures[8];  // guest NVNtexture*
    int num, active, interval, next;
    int crop[4];
} NvnWindow;

typedef struct NvnSync {
    volatile int signaled;
    volatile uint64_t seq;  // GPU submission this fence belongs to (renderer_fence_seq), 0 = none
    volatile uint64_t item;  // (render queue, rqueue.h) the queued submission it belongs to, 0 = seq says
    volatile uint32_t rec, exe;  // (render queue) times a command list was recorded with it / such a list ran
} NvnSync;

// ---- command recording (stored in guest command memory)
typedef struct {
    uint8_t *buf;                 // the list being recorded (host)
    uint64_t buf_cap, buf_used;
    uint64_t rec_start;           // guest command memory where it started (estimate: runtime/nvn/cmdbuf.c)
    uint64_t cmd_mem, cmd_size, ctl_size;  // the guest memory last added
    uint64_t ncmd, ncmd_base, nctl, nctl_base;  // commands recorded (ever / when memory was added)
    uint8_t *calls_only[64];      // recent lists that used no command memory (lifetime: cmdbuf.c)
    uint64_t ncalls_only;
    uint64_t callback, callback_data;
    bool recording;
    uint64_t guest;  // the guest NVNcommandBuffer*
} NvnCmdBuf;

// One recorded command: header, the call's integer and float arguments, then copied data.
typedef struct {
    uint32_t op, size;  // size includes the header, multiple of 8
    uint64_t x[7];      // x1..x7 of the call
    float f[4];         // s0..s3 of the call
    uint8_t extra[];
} CmdRec;

enum {
    CMD_END = 0, CMD_JUMP, CMD_CALL,
    CMD_BIND_PROGRAM, CMD_BIND_BLEND, CMD_BIND_CHANNEL_MASK, CMD_BIND_COLOR, CMD_BIND_DEPTH_STENCIL,
    CMD_BIND_MULTISAMPLE, CMD_BIND_POLYGON, CMD_BIND_VERTEX_ATTRIB, CMD_BIND_VERTEX_STREAM,
    CMD_BIND_VERTEX_BUFFERS, CMD_BIND_UNIFORM_BUFFERS, CMD_BIND_STORAGE_BUFFERS, CMD_BIND_TEXTURES,
    CMD_BIND_IMAGES, CMD_SET_TEXTURE_POOL, CMD_SET_SAMPLER_POOL, CMD_SET_RENDER_TARGETS,
    CMD_SET_VIEWPORTS, CMD_SET_SCISSORS, CMD_SET_DEPTH_RANGES, CMD_SET_BLEND_COLOR, CMD_SET_STENCIL,
    CMD_SET_PRIMITIVE_RESTART, CMD_SET_ALPHA_REF, CMD_SET_DEPTH_BOUNDS, CMD_SET_POLYGON_OFFSET,
    CMD_SET_LINE_WIDTH, CMD_SET_POINT_SIZE, CMD_SET_SAMPLE_MASK, CMD_SET_RENDER_ENABLE,
    CMD_CLEAR_COLOR, CMD_CLEAR_DEPTH_STENCIL, CMD_CLEAR_TEXTURE, CMD_CLEAR_BUFFER,
    CMD_DRAW_ARRAYS, CMD_DRAW_ELEMENTS, CMD_DRAW_ARRAYS_INDIRECT, CMD_DRAW_ELEMENTS_INDIRECT,
    CMD_DISPATCH, CMD_DISPATCH_INDIRECT,
    CMD_COPY_BUFFER_TO_BUFFER, CMD_COPY_BUFFER_TO_TEXTURE, CMD_COPY_TEXTURE_TO_BUFFER,
    CMD_COPY_TEXTURE_TO_TEXTURE, CMD_DOWNSAMPLE, CMD_UPDATE_UNIFORM_BUFFER, CMD_FENCE_SYNC, CMD_WAIT_SYNC,
    CMD_BARRIER, CMD_SIGNAL_EVENT, CMD_WAIT_EVENT, CMD_REPORT_COUNTER, CMD_DISCARD_COLOR,
    CMD_DISCARD_DEPTH_STENCIL, CMD_SET_COPY_STRIDES, CMD_DRAW_TEXTURE, CMD_RESOLVE_DEPTH, CMD_REPORT_VALUE,
    CMD_SET_DEPTH_CLAMP,
    CMD_COUNT
};



// renderer backend (runtime/nvn/metal.m)
void backend_init(void);
void backend_execute(uint64_t handle);            // run a recorded command list
void backend_prefetch(const uint64_t *handles, int n);  // start the builds a submission will need (shader prefetch)
void renderer_prefetch_verify(void);              // (LARECOMP_PREFETCH_VERIFY=1: the scan's state against the real one)
void backend_present(NvnTexture *tex);            // show a texture in the window
void backend_texture_destroyed(NvnTexture *tex);
void backend_pool_written(uint64_t addr, uint64_t size);
