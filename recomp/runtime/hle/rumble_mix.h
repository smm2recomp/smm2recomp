// Controller rumble (#158): the game's Switch HD rumble values turned into a host controller's two motors. Header-only:
// runtime/hle/rumble.c and tools/test_rumble_mix.c.
//
// A Switch vibration value (nn::hid::VibrationValue) drives one linear actuator (a Joy-Con, or one side of a Pro
// Controller) in two bands: a low band (amplitude 0..1 at 40..640 Hz, nominally 160 Hz) and a high band (0..1 at
// 80..1280 Hz, nominally 320 Hz). A host controller has two motors as SDL sees it (SDL_RumbleGamepad): a "low
// frequency" one (an Xbox / PlayStation pad's heavy left motor; a Switch Pro Controller's low band, through SDL's
// HIDAPI driver; the left handle's actuator through Apple's GameController haptics) and a "high frequency" one (the
// light right motor; the Pro Controller's high band; the right handle). So each band goes by its frequency: 160 Hz
// and below to the low motor, 320 Hz and up to the high one, in between split by where it lies (on a log scale).
// Both of the game's devices (left / right) feed the same two motors; the stronger of them counts.
//
// The Switch's actuators are linear resonant ones that are felt at small amplitudes; a pad's rotating motors barely
// start below about a quarter of their power. The mixed amplitude is raised by a curve (a^0.6: 0.1 -> 0.25, 0.3 ->
// 0.49, 0.5 -> 0.66) before the strength setting scales it, and anything below RUMBLE_FLOOR is silence (the game's
// fades end in long tails of near-zero values).
#pragma once
#include <math.h>
#include <stdint.h>

typedef struct {
    float amp_low, freq_low, amp_high, freq_high;  // nn::hid::VibrationValue's layout
} RumbleValue;

#define RUMBLE_FLOOR 0.02f

// The share of a band at `freq` Hz that goes to the low motor: 1 at 160 Hz and below, 0 at 320 Hz and up.
static inline float rumble_low_share(float freq) {
    if (!(freq > 160.0f)) return 1.0f;  // (also a NaN / 0 frequency: as the low band's default)
    if (freq >= 320.0f) return 0.0f;
    return 1.0f - log2f(freq / 160.0f);
}

static inline float rumble_clamp01(float v) { return v > 0 ? (v < 1 ? v : 1) : 0; }  // (NaN -> 0)

// The two motors' speeds (0..65535, SDL_RumbleGamepad's) for a player's devices (n of them: left, right) at
// `strength` (0..1, Controls > Rumble strength).
static inline void rumble_mix(const RumbleValue *dev, int n, float strength, uint16_t *low, uint16_t *high) {
    float lo = 0, hi = 0;
    for (int i = 0; i < n; i++) {
        float al = rumble_clamp01(dev[i].amp_low), ah = rumble_clamp01(dev[i].amp_high);
        float sl = rumble_low_share(dev[i].freq_low), sh = rumble_low_share(dev[i].freq_high);
        float l = rumble_clamp01(al * sl + ah * sh), h = rumble_clamp01(al * (1 - sl) + ah * (1 - sh));
        if (l > lo) lo = l;
        if (h > hi) hi = h;
    }
    strength = rumble_clamp01(strength);
    lo = lo < RUMBLE_FLOOR ? 0 : powf(lo, 0.6f) * strength;
    hi = hi < RUMBLE_FLOOR ? 0 : powf(hi, 0.6f) * strength;
    *low = (uint16_t)lroundf(rumble_clamp01(lo) * 65535.0f);
    *high = (uint16_t)lroundf(rumble_clamp01(hi) * 65535.0f);
}

// Controls > Rumble strength: Low, Medium, High.
#define RUMBLE_STRENGTHS 3
static inline float rumble_strength(int level) {
    static const float k[RUMBLE_STRENGTHS] = {0.4f, 0.7f, 1.0f};
    return k[level < 0 ? 0 : level >= RUMBLE_STRENGTHS ? RUMBLE_STRENGTHS - 1 : level];
}
