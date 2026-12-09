// Tests for runtime/dispatch.c's guest_call: a host function calling guest code gets its x30 and pc back as they were.
// A hook (hle_override) that calls the function it replaces with c->pc (guest_call_orig) after a guest call of its own
// relies on it: #138, where split mode's GetUsers hook took the game's lock first and then called the SDK's
// UnlockMutex instead of GetUsers. dispatch.c on its own, with stubs for the rest of the runtime; the guest functions
// are overrides at made-up addresses, shaped as the game's are. Run by `make test-guest-call`.
// Usage: test_guest_call [case...]   (no case: all of them)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/gamelib.h"
#include "../runtime/hle.h"

static int failures;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) { printf("  %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failures++; }     \
    } while (0)

// ---- what dispatch.c needs from the rest of the runtime
volatile int g_fnprof;
void fnprof_hit(uint64_t addr, uint64_t lr, uint64_t x0) { (void)addr, (void)lr, (void)x0; }
void fnprof_dump_ring(void) {}
const GameLibTables *gamelib_tables(void) { return NULL; }
Cpu *kernel_current_cpu(void) { return NULL; }
uint64_t loader_find_symbol(const char *name) { (void)name; return 0; }
const char *loader_symbol_at(uint64_t addr, uint64_t *offset) { (void)addr, (void)offset; return NULL; }
void plat_commit(uint64_t addr, uint64_t size) { (void)addr, (void)size; }
void plat_crash_handler_install(void) {}
void plat_fatal_notice(void) {}
uint64_t plat_now_ns(void) { return 0; }
void plat_print_backtrace(void) {}
int plat_protect(uint64_t addr, uint64_t size, int prot) { (void)addr, (void)size, (void)prot; return 0; }
const char *plat_symbol(uint64_t pc, uint64_t *offset) { (void)pc, (void)offset; return NULL; }
void rt_unwind_point(void) {}
void usermods_note_crash(void) {}
HLE_FUNC("test_unused", test_unused) { (void)c; }  // (dispatch.c's HLE table needs its section)

// ---- the guest side: main+0x292430 (the wrappers' unlock: x0 += 0x20, then a tail call into the import stub) and
// the stub's indirect jump to the SDK's UnlockMutex, as the generated code does them
#define HOOK 0x70014d02d0ull    // the function a hook replaces (GetUsers for listed players)
#define UNLOCK 0x7000292430ull  // the guest function the hook calls first
#define STUB 0x7001cb7790ull    // its import stub
#define SDK 0x7004123450ull     // what the stub jumps to
static int unlocked, stub_ran;
static uint64_t unlocked_x0;
static void sdk_unlock(Cpu *c) { unlocked++, unlocked_x0 = c->x[0]; }
static void stub(Cpu *c) {
    stub_ran++;
    c->x[16] = 0x70029fbb78ull, c->x[17] = SDK;
    c->pc = c->x[17];
    rt_dispatch(c);
}
static void unlock(Cpu *c) {
    c->x[0] += 0x20;
    stub(c);  // (a direct tail call: the generated code calls f_7001cb7790 itself, pc untouched)
}

static void setup(void) {
    static int done;
    if (done) return;
    done = 1;
    hle_override(UNLOCK, unlock, "test: unlock");
    hle_override(SDK, sdk_unlock, "test: the SDK's UnlockMutex");
}

// A hook at HOOK, as rt_dispatch called it, makes a guest call: afterwards c->pc still names HOOK (so
// guest_call_orig(c, c->pc) is the function replaced) and x30 is the hook's caller's return address.
static void test_pc_kept(void) {
    setup();
    Cpu c;
    memset(&c, 0, sizeof c);
    unlocked = stub_ran = 0;
    c.pc = HOOK, c.x[30] = 0x7001500000ull;
    c.x[0] = 0x7260000000ull;  // (netobj() + 0x20, as netobj_unlock passes it)
    guest_call(&c, UNLOCK);
    CHECK(unlocked == 1 && stub_ran == 1, "the guest call ran %d / %d times, not once", stub_ran, unlocked);
    CHECK(unlocked_x0 == 0x7260000020ull, "UnlockMutex got %#llx", (unsigned long long)unlocked_x0);
    CHECK(c.pc == HOOK, "pc after the guest call: %#llx, not the hook's own %#llx", (unsigned long long)c.pc, HOOK);
    CHECK(c.x[30] == 0x7001500000ull, "x30 after the guest call: %#llx", (unsigned long long)c.x[30]);
}

// The same twice over (the second call goes through rt_dispatch's cache), and nested: a guest call from inside a
// guest call gives the outer one its pc back too.
static uint64_t inner_pc;
static void outer(Cpu *c) {
    c->x[0] = 0x7260000000ull;
    guest_call(c, UNLOCK);
    inner_pc = c->pc;
}
static void test_pc_kept_cached_and_nested(void) {
    setup();
    static int once;
    if (!once) once = 1, hle_override(0x7000111110ull, outer, "test: outer");
    Cpu c;
    memset(&c, 0, sizeof c);
    for (int i = 0; i < 2; i++) {
        c.pc = HOOK + 0x10, c.x[30] = 0x7001500004ull;
        guest_call(&c, UNLOCK);
        CHECK(c.pc == HOOK + 0x10, "call %d: pc %#llx", i + 1, (unsigned long long)c.pc);
    }
    c.pc = HOOK, c.x[30] = 0x7001500008ull;
    guest_call(&c, 0x7000111110ull);
    CHECK(inner_pc == 0x7000111110ull, "inside the outer call, pc %#llx after the inner one", (unsigned long long)inner_pc);
    CHECK(c.pc == HOOK && c.x[30] == 0x7001500008ull, "after the outer call: pc %#llx, x30 %#llx",
          (unsigned long long)c.pc, (unsigned long long)c.x[30]);
}

static const struct { const char *name; void (*fn)(void); } cases[] = {
    {"pc_kept", test_pc_kept},
    {"pc_kept_cached_and_nested", test_pc_kept_cached_and_nested},
};

int main(int argc, char **argv) {
    int ran = 0;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        bool want = argc < 2;
        for (int a = 1; a < argc; a++) want |= !strcmp(argv[a], cases[i].name);
        if (!want) continue;
        int before = failures;
        cases[i].fn();
        printf("%s %s\n", failures == before ? "ok  " : "FAIL", cases[i].name);
        ran++;
    }
    if (!ran) { fprintf(stderr, "no such case\n"); return 2; }
    printf("%s (%d failure%s)\n", failures ? "FAILED" : "passed", failures, failures == 1 ? "" : "s");
    return failures != 0;
}
