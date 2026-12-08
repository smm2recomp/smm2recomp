// Which texture-pool slots name a texture (GitHub #121, #112).
//
// A pool slot holds a pointer to the host texture object (objects.c register_texture). On the Switch, registering
// copies the texture's descriptor into the pool's memory, so the game may finalize the texture object and leave the
// slot as it is; SMM2 does (a 152x128 ASTC texture, after an online menu). Here finalize frees the object, and a draw
// that later sampled the slot read freed memory: the size made from the clobbered width / height ran the texture
// hash off the end of guest memory (SIGSEGV at GUEST_HI in upload_texture). So a texture knows its slots (linked
// through the slots themselves: no allocation, O(1) to register, O(slots naming it) to finalize, no scan of the
// pools) and its finalize empties them; an empty slot samples nothing, as one never registered.
//
// Include after NvnTexture (with `NvnTexEntry *slots`) and NvnTexEntry (`tex`, `emptied`, `next`, `prev`) are
// defined: nvn.h, or a test's stand-ins with those members (tools/test_texpool_slots.c). The caller serialises
// texpool_slot_set and texpool_slots_empty (objects.c's lock); the renderers read `tex` without it.
#pragma once
#include <stddef.h>

// Slot e now names t (NULL: nothing): out of its old texture's list, into t's.
static inline void texpool_slot_set(NvnTexEntry *e, NvnTexture *t) {
    e->emptied = false;
    NvnTexture *old = e->tex;
    if (old == t) return;
    if (old) {
        if (e->prev) e->prev->next = e->next;
        else old->slots = e->next;
        if (e->next) e->next->prev = e->prev;
    }
    e->next = e->prev = NULL;
    e->tex = t;
    if (t) {
        e->next = t->slots;
        if (t->slots) t->slots->prev = e;
        t->slots = e;
    }
}

// t is being finalized: every slot that names it is emptied (marked, for the renderers' note). Returns how many.
static inline int texpool_slots_empty(NvnTexture *t) {
    int n = 0;
    for (NvnTexEntry *e = t->slots, *next; e; e = next) {
        next = e->next;
        e->tex = NULL;
        e->emptied = true;
        e->next = e->prev = NULL;
        n++;
    }
    t->slots = NULL;
    return n;
}
