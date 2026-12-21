// Unit tests for controller rumble's mix (runtime/hle/rumble_mix.h, #158): the Switch's low band (160 Hz) drives the
// low frequency motor and its high band (320 Hz) the high one, a band in between is split, the stronger device of
// the two counts, silence and near-silence stop the motors, the strength scales, odd values stay in range.
// usage: make test-rumble-mix
#include <stdio.h>
#include <stdlib.h>

#include "../runtime/hle/rumble_mix.h"

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; return; } } while (0)

static uint16_t lo, hi;
static void mix2(RumbleValue l, RumbleValue r, float strength) {
    RumbleValue d[2] = {l, r};
    rumble_mix(d, 2, strength, &lo, &hi);
}
static const RumbleValue SILENT = {0, 160, 0, 320};

static void test_silent(void) {
    mix2(SILENT, SILENT, 1);
    CHECK("silent", lo == 0 && hi == 0);
    mix2((RumbleValue){0.01f, 160, 0.015f, 320}, SILENT, 1);  // (a fade's tail)
    CHECK("below the floor", lo == 0 && hi == 0);
}

static void test_bands(void) {
    mix2((RumbleValue){1, 160, 0, 320}, SILENT, 1);
    CHECK("full low band", lo == 65535 && hi == 0);
    mix2((RumbleValue){0, 160, 1, 320}, SILENT, 1);
    CHECK("full high band", lo == 0 && hi == 65535);
    mix2((RumbleValue){0, 160, 0.5f, 100}, SILENT, 1);  // (a high band played low goes to the low motor)
    CHECK("high band at 100 Hz", lo > 0 && hi == 0);
    mix2((RumbleValue){0.5f, 226.27417f, 0, 320}, SILENT, 1);  // (half way on a log scale: split evenly)
    CHECK("between", lo > 0 && abs(lo - hi) < 64);
}

static void test_devices(void) {
    mix2((RumbleValue){0.2f, 160, 0, 320}, (RumbleValue){0.8f, 160, 0, 320}, 1);
    uint16_t strong = lo;
    mix2((RumbleValue){0.8f, 160, 0, 320}, SILENT, 1);
    CHECK("the stronger device counts", strong == lo && lo > 0);
}

static void test_curve_and_strength(void) {
    mix2((RumbleValue){0.1f, 160, 0, 320}, SILENT, 1);
    CHECK("small amplitudes raised", lo > 65535 / 5 && lo < 65535 / 2);
    mix2((RumbleValue){1, 160, 1, 320}, SILENT, rumble_strength(0));
    CHECK("Low", lo == hi && lo > 65535 * 0.39 && lo < 65535 * 0.41);
    mix2((RumbleValue){1, 160, 1, 320}, SILENT, rumble_strength(1));
    CHECK("Medium", lo > 65535 * 0.69 && lo < 65535 * 0.71);
    CHECK("strength levels clamp", rumble_strength(-1) == rumble_strength(0) && rumble_strength(9) == 1.0f);
}

static void test_odd_values(void) {
    mix2((RumbleValue){5, 160, -3, 320}, SILENT, 1);
    CHECK("amplitudes clamp", lo == 65535 && hi == 0);
    mix2((RumbleValue){0.5f, 0.0f / 0.0f, 0.0f / 0.0f, 320}, SILENT, 1);
    CHECK("NaN", lo > 0 && hi == 0);
    mix2((RumbleValue){1, 160, 1, 320}, SILENT, 7);
    CHECK("strength clamps", lo == 65535 && hi == 65535);
}

int main(void) {
    test_silent();
    test_bands();
    test_devices();
    test_curve_and_strength();
    test_odd_values();
    printf(failures ? "rumble mix: %d FAILED\n" : "rumble mix: all pass\n", failures);
    return failures != 0;
}
