// Controller rumble (#158): runtime/hle/rumble.c.
#pragma once
#include <stdint.h>

// A vibration value from the game (any thread: the hid service's SendVibrationValue(s)): its device handle and
// nn::hid::VibrationValue (low band amplitude, frequency, high band amplitude, frequency).
void rumble_submit(uint32_t handle, const float value[4]);
// Main thread, after each round of events: the players' controllers' motors follow the game's latest values.
void rumble_tick(void);
