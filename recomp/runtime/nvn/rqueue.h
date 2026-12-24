// The render queue: what the game's submitting thread asks of the renderer goes through here, so that it can be
// done on a render thread of our own instead of on the game's thread, as Link's Awakening Recomp's rqueue.c does
// (runtime/nvn/rqueue.c, MIT).
//
// The settings file's render_thread = default | on | off decides, and LARECOMP_RENDER_THREAD = 0 / 1 over it; default
// is what rq_auto picks for this machine. Off, every rq_* call does right away, on the caller's thread, what the
// caller did before - nothing changes.
//
// With the switch on (rqueue.c):
//  - a submission's lists are run by the render thread (rq_submit);
//  - what must happen in order with them is queued behind them (rq_call): "this guest memory was written", a
//    texture's end, freeing an object a queued list may still use, a descriptor pool's registration;
//  - the present is queued too (rq_present), at most one frame behind the game: the game's thread records the next
//    frame while the render thread translates and presents this one;
//  - a fence waits for its own submission to have been run, then for the GPU (rq_last_item / rq_wait_item);
//  - the calls that touch neither the backend nor such objects go straight through; everything else in the object
//    layer (runtime/nvn/objects.c) first waits for the queue to run dry (rq_drain).
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The switch of this run (read once, at the first call: after settings_load)
bool rq_on(void);
// What "default" picks on this machine
bool rq_auto(void);
// What a start with that setting (RT_*, runtime/settings.h) would use; *by_env: LARECOMP_RENDER_THREAD decided
bool rq_resolve(int setting, bool *by_env);
// nvnQueueSubmitCommands: the command lists of one submission, in order
void rq_submit(const uint64_t *handles, int n);
// Wait until the render thread has run everything submitted so far (nothing with the switch off, or on the render
// thread itself): before anything else that touches the backend or frees what a list may use
void rq_drain(void);
// This is the render thread (false with the switch off)
bool rq_is_render_thread(void);
void rq_trace(const char *what, uint64_t a, uint64_t b, uint64_t c);  // (LARECOMP_RQ_LOG=2)
void rq_drain_at(const char *name);  // (the same, for LARECOMP_RQ_LOG=1's table of who waited)
// A fence waits for its own submission only.
// The number of the last submission queued (1, 2, ...; 0: none yet, or the switch is off)
uint64_t rq_last_item(void);
// How many the render thread has run (UINT64_MAX with the switch off: nothing is ever waiting there)
uint64_t rq_done_item(void);
// Wait until the render thread has run submission number item; returns the GPU submission its work went out in
// (renderer_fence_seq right after it), for renderer_wait_seq
uint64_t rq_wait_item(uint64_t item);
// Calls in order with the submissions. fn(a, b, c, blob copy or NULL) runs on the render thread after
// everything queued before it; with the switch off (or on the render thread) right here.
#include <stddef.h>
typedef void (*RqFn)(uint64_t a, uint64_t b, uint64_t c, void *blob);
void rq_call_named(const char *name, RqFn fn, uint64_t a, uint64_t b, uint64_t c, const void *blob, size_t size);
#define rq_call(fn, ...) rq_call_named(#fn, fn, __VA_ARGS__)  // (the name: the watchdog's line, rqueue.c wait_cv)
// The present: as rq_call, but first waits until the present queued before it has been done
void rq_present_named(const char *name, RqFn fn, uint64_t a, uint64_t b, uint64_t c);
#define rq_present(fn, ...) rq_present_named(#fn, fn, __VA_ARGS__)
