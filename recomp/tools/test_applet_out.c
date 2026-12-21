// Unit tests for a library applet's output when it ends at once (runtime/services/applet_out.h, #161): the Mii
// editor leaves nn::mii::AppletOutput saying "cancelled", every other applet leaves nothing.
// usage: make test-applet-out
#include <stdio.h>

#include "../runtime/services/applet_out.h"

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; return; } } while (0)

static uint32_t u32_at(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static void test_mii_edit(void) {
    uint8_t out[0x40];
    memset(out, 0xAA, sizeof out);
    size_t n = applet_end_output(APPLET_MII_EDIT, out, sizeof out);
    CHECK("Mii editor: the 0x20 bytes StartImpl reads", n == 0x20);
    CHECK("Mii editor: result 1 = cancelled (0 would claim a new Mii)", u32_at(out) == 1);
    CHECK("Mii editor: index 0", u32_at(out + 4) == 0);
    int zero = 1;
    for (int i = 8; i < 0x20; i++) zero &= out[i] == 0;
    CHECK("Mii editor: the rest zero", zero);
    CHECK("Mii editor: nothing written past 0x20", out[0x20] == 0xAA);
}

static void test_small_buffer(void) {
    uint8_t out[0x10];
    CHECK("Mii editor: no room, nothing", applet_end_output(APPLET_MII_EDIT, out, sizeof out) == 0);
}

static void test_others(void) {
    // (0x0A player select, 0x0E error, 0x0F web/share, 0x10 web, 0x11 software keyboard, 0x13 web, 0x15 photo viewer)
    static const uint32_t ids[] = {0x0A, 0x0B, 0x0E, 0x0F, 0x10, 0x11, 0x13, 0x14, 0x15, 0x17, 0x1A};
    uint8_t out[0x40];
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++)
        CHECK("other applets leave no output", applet_end_output(ids[i], out, sizeof out) == 0);
}

int main(void) {
    test_mii_edit();
    test_small_buffer();
    test_others();
    if (failures) { printf("test_applet_out: %d failure(s)\n", failures); return 1; }
    printf("test_applet_out: all passed\n");
    return 0;
}
