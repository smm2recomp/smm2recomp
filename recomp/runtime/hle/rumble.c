// Controller rumble (#158). The game drives its vibration through the SDK's nn::hid (VibrationPlayer / Mixer / Target
// node graph, recompiled as it is, and its own SendVibrationValue calls); all of it ends in the hid service's
// SendVibrationValue / SendVibrationValues (runtime/services/hid_set.c), which hands each value here. Here each
// player's latest values (left and right device) are kept, and the main thread (rumble_tick, after each round of
// events) turns them into the player's controller's two motors (rumble_mix.h) with SDL_RumbleGamepad.
//
// SDL is the one path on every platform. On macOS and iOS / iPadOS it already uses Apple's GameController haptics
// (CHHapticEngine on the controller's left and right handle) for the controllers it reaches through GameController,
// and on macOS it drives a Switch Pro Controller, DualSense, DualShock 4 and Xbox pads directly (HIDAPI), as on Windows
// and Linux. A second path of our own through GCController.haptics would fight SDL for the same controller.
//
// The game sends a value every few milliseconds while something vibrates, and ends with zeros. A value is sent to the
// controller with a short duration and renewed while the game keeps sending, so a game that stops (the overlay menu,
// a reboot, a stall) stops the motors within RUMBLE_HOLD_MS. Off (Controls > Rumble) or a strength change applies
// on the next tick. The guest sees nothing of this: its calls succeed as before.
//
// LARECOMP_RUMBLE_LOG=1: every value the game sends (changes only) and every motor change, with the controller or
// "no controller", so the path can be seen without a controller attached. LARECOMP_RUMBLE_TEST=1: player 1 gets a
// 300 ms pulse (half strength, both bands) every 3 s on top of the game's values, to try a controller's rumble (and
// the Controls settings) without finding something in the game that vibrates.
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../input_bind.h"
#include "../settings.h"
#include "rumble.h"
#include "rumble_mix.h"

#define RUMBLE_PLAYERS 4
#define RUMBLE_HOLD_MS 120    // the game has sent nothing for this long: the motors stop
#define RUMBLE_RENEW_MS 60    // an unchanged non-zero value is sent to the controller again this often
#define RUMBLE_SEND_MS 200    // the duration each SDL_RumbleGamepad call asks for

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static RumbleValue values[RUMBLE_PLAYERS][2];  // the game's latest per player, left / right device
static uint64_t last_sent_ms[RUMBLE_PLAYERS];  // (SDL_GetTicks) when the game last sent one for the player
static uint64_t game_values;                   // how many the game has sent (the log's first-value line)

static bool env_on(const char *name) { const char *e = ENV(name); return e && *e && *e != '0'; }
static bool log_on(void) { return env_on("LARECOMP_RUMBLE_LOG"); }

// The handle's player (runtime/hle/input.c GetVibrationDeviceHandles: byte 0 the device, byte 1 the Npad id): Npad 0
// and Handheld (0x20) are player 1, Npads 1-3 players 2-4 (as fill_state reads them). -1: none of ours.
static int handle_player(uint32_t handle) {
    uint32_t id = handle >> 8 & 0xFF;
    if (id == 0x20) return 0;
    return id < RUMBLE_PLAYERS ? (int)id : -1;
}

void rumble_submit(uint32_t handle, const float value[4]) {
    int p = handle_player(handle);
    if (p < 0) return;
    int d = handle & 1;
    RumbleValue v = {value[0], value[1], value[2], value[3]};
    pthread_mutex_lock(&lock);
    bool changed = memcmp(&values[p][d], &v, sizeof v) != 0;
    values[p][d] = v;
    last_sent_ms[p] = SDL_GetTicks();
    uint64_t n = ++game_values;
    pthread_mutex_unlock(&lock);
    if (n == 1) LOG("[rumble] the game sends vibration (player %d)\n", p + 1);
    if (changed && log_on())
        LOG("[rumble] game p%d %s low %.3f@%.0fHz high %.3f@%.0fHz\n", p + 1, d ? "R" : "L", v.amp_low, v.freq_low,
            v.amp_high, v.freq_high);
}

// What each player's controller was last told, and when.
static struct {
    uint32_t pad;  // its SDL_JoystickID (0: none)
    uint16_t low, high;
    uint64_t at_ms;
} applied[RUMBLE_PLAYERS];

void rumble_tick(void) {
    uint64_t now = SDL_GetTicks();
    static uint64_t rate_at, rate_n;  // (the log: how often the game sends, every 10 s while it does)
    if (log_on() && now - rate_at >= 10000) {
        pthread_mutex_lock(&lock);
        uint64_t n = game_values;
        pthread_mutex_unlock(&lock);
        if (n < rate_n) rate_n = 0;  // (a reboot started the count again)
        if (n > rate_n) LOG("[rumble] the game sent %llu values in %.1f s\n", (unsigned long long)(n - rate_n),
                            (now - rate_at) / 1000.0);
        rate_at = now, rate_n = n;
    }
    for (int p = 0; p < RUMBLE_PLAYERS; p++) {
        RumbleValue dev[2];
        pthread_mutex_lock(&lock);
        memcpy(dev, values[p], sizeof dev);
        bool live = last_sent_ms[p] && now - last_sent_ms[p] < RUMBLE_HOLD_MS;
        pthread_mutex_unlock(&lock);
        static int test = -1;
        if (test < 0) test = env_on("LARECOMP_RUMBLE_TEST");
        if (test && p == 0 && now % 3000 < 300) {  // (LARECOMP_RUMBLE_TEST's pulse)
            dev[0] = (RumbleValue){0.5f, 160, 0.5f, 320};
            live = true;
        }
        uint16_t low = 0, high = 0;
        if (live && g_settings.rumble) rumble_mix(dev, 2, rumble_strength(g_settings.rumble_strength), &low, &high);
        uint32_t pad = input_player_pad(p + 1);
        bool same = pad == applied[p].pad && low == applied[p].low && high == applied[p].high;
        if (same && (!(low | high) || now - applied[p].at_ms < RUMBLE_RENEW_MS)) continue;
        if (pad != applied[p].pad && applied[p].pad) {  // (the player's controller changed: stop the one it had)
            SDL_Gamepad *old = SDL_GetGamepadFromID(applied[p].pad);
            if (old) SDL_RumbleGamepad(old, 0, 0, 0);
        }
        SDL_Gamepad *g = pad ? SDL_GetGamepadFromID(pad) : NULL;
        bool ok = g && SDL_RumbleGamepad(g, low, high, RUMBLE_SEND_MS);
        if (!same && log_on())
            LOG("[rumble] p%d motors low %u high %u -> %s%s\n", p + 1, low, high, g ? SDL_GetGamepadName(g) : "no controller",
                g && !ok ? " (no rumble)" : "");
        static uint32_t told[RUMBLE_PLAYERS];  // (once per controller: whether it can rumble)
        if (g && told[p] != pad && (low | high)) {
            told[p] = pad;
            LOG("[rumble] player %d: %s %s\n", p + 1, SDL_GetGamepadName(g), ok ? "rumbles" : "can't rumble");
        }
        applied[p].pad = pad, applied[p].low = low, applied[p].high = high, applied[p].at_ms = now;
    }
}

// (reboot: the game's values go with it; the motors stop on the next tick, RUMBLE_HOLD_MS)
RT_ON_RESET(rumble_reset) {
    pthread_mutex_lock(&lock);
    memset(values, 0, sizeof values);
    memset(last_sent_ms, 0, sizeof last_sent_ms);
    game_values = 0;
    pthread_mutex_unlock(&lock);
}
