// Unit tests for the texture-pool slots a texture knows (runtime/nvn/texpool_slots.h, #121): registering, moving a
// slot to another texture, one texture in many slots and pools, and the finalize that empties them all.
// usage: make test-texpool-slots
#include <stdbool.h>
#include <stdio.h>

typedef struct NvnTexEntry NvnTexEntry;
typedef struct NvnTexture { int id; NvnTexEntry *slots; } NvnTexture;  // (stand-ins: the members the header uses)
struct NvnTexEntry { NvnTexture *tex; bool emptied; NvnTexEntry *next, *prev; };
#include "../runtime/nvn/texpool_slots.h"

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; return; } } while (0)

static int count(const NvnTexture *t) {
    int n = 0;
    for (const NvnTexEntry *e = t->slots; e; e = e->next) {
        if (e->tex != t) return -1;  // (a slot in the list that names another texture)
        if (e->next && e->next->prev != e) return -2;  // (links broken)
        n++;
    }
    return n;
}

static void test_register(void) {
    NvnTexture a = {1}, b = {2};
    NvnTexEntry pool[4] = {{0}};
    texpool_slot_set(&pool[0], &a);
    CHECK("registered", pool[0].tex == &a && count(&a) == 1);
    texpool_slot_set(&pool[0], &a);
    CHECK("again in the same slot: still one", count(&a) == 1);
    texpool_slot_set(&pool[0], &b);
    CHECK("slot moved to b", pool[0].tex == &b && count(&a) == 0 && count(&b) == 1 && a.slots == NULL);
    texpool_slot_set(&pool[0], NULL);
    CHECK("slot cleared", pool[0].tex == NULL && count(&b) == 0);
}

static void test_many_slots(void) {
    NvnTexture a = {1}, b = {2};
    NvnTexEntry p1[8] = {{0}}, p2[8] = {{0}};
    for (int i = 0; i < 8; i++) texpool_slot_set(&p1[i], i & 1 ? &b : &a);
    texpool_slot_set(&p2[3], &a);
    CHECK("a in 5 slots of two pools", count(&a) == 5);
    CHECK("b in 4", count(&b) == 4);
    texpool_slot_set(&p1[2], &b);  // (one from the middle of a's list)
    texpool_slot_set(&p2[3], &b);  // (the head of a's list: the last registered)
    texpool_slot_set(&p1[0], &b);  // (its tail: the first)
    CHECK("a lost three from head, middle and tail", count(&a) == 2 && p1[4].tex == &a && p1[6].tex == &a);
    CHECK("b gained them", count(&b) == 7);
    int n = texpool_slots_empty(&a);
    CHECK("finalize a: two emptied", n == 2 && a.slots == NULL);
    CHECK("its slots name nothing, marked", p1[4].tex == NULL && p1[6].tex == NULL && p1[4].emptied && p1[6].emptied);
    CHECK("b untouched", count(&b) == 7 && p1[0].tex == &b && !p1[0].emptied);
    texpool_slot_set(&p1[4], &b);
    CHECK("an emptied slot registered again: unmarked", p1[4].tex == &b && !p1[4].emptied && count(&b) == 8);
    CHECK("finalize b: all eight", texpool_slots_empty(&b) == 8);
    for (int i = 0; i < 8; i++) CHECK("pool 1 empty", p1[i].tex == NULL && p1[i].next == NULL && p1[i].prev == NULL);
    CHECK("pool 2 empty", p2[3].tex == NULL);
}

static void test_never_registered(void) {
    NvnTexture a = {1};
    CHECK("finalize with no slots", texpool_slots_empty(&a) == 0);
}

// The crash of #121: a slot keeps naming a finalized texture. After the finalize no slot of any pool may name it.
static void test_no_dangling(void) {
    enum { N = 256 };
    static NvnTexEntry pool[N];
    static NvnTexture tex[16];
    unsigned r = 12345;
    for (int step = 0; step < 20000; step++) {
        r = r * 1103515245u + 12345u;
        int slot = (r >> 8) % N, which = (r >> 20) % 16;
        if ((r >> 4) % 7 == 0) {  // (a finalize; the texture object is "new" again for the next register)
            texpool_slots_empty(&tex[which]);
            for (int i = 0; i < N; i++) CHECK("no slot names a finalized texture", pool[i].tex != &tex[which]);
        } else {
            texpool_slot_set(&pool[slot], (r >> 28) % 5 == 0 ? NULL : &tex[which]);
        }
    }
    int total = 0;
    for (int k = 0; k < 16; k++) { int c = count(&tex[k]); CHECK("lists sound", c >= 0); total += c; }
    int named = 0;
    for (int i = 0; i < N; i++) named += pool[i].tex != NULL;
    CHECK("every named slot is in its texture's list, once", total == named);
}

int main(void) {
    test_register();
    test_many_slots();
    test_never_registered();
    test_no_dangling();
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("texpool slots: all passed\n");
    return 0;
}
