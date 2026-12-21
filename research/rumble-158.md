# Rumble (#158) - resume note

Branch `feat/158-rumble` (worktree `worktrees/rumble-158`, from origin/main). Not merged, not pushed.

## Where the values come from
- main imports the SDK's whole vibration graph (VibrationPlayer / Mixer / Target / Writer / NodeConnection,
  VibrationNode::Update) and `nn::hid::SendVibrationValue`; none of them is HLE'd. All of it ends in the hid service:
  cmd 201 SendVibrationValue (raw: u32 handle, VibrationValue {amp_low, freq_low, amp_high, freq_high} at +4, aruid
  at +0x18) and cmd 206 SendVibrationValues (handles and values as two X buffers). `runtime/services/hid_set.c` now
  hands each to `rumble_submit` (`runtime/hle/rumble.c`); the reply is unchanged (empty, success).
- Handles are ours (`runtime/hle/input.c` GetVibrationDeviceHandles): byte 0 = device (0 left, 1 right), byte 1 =
  Npad id (0 / 0x20 handheld = player 1, 1-3 = players 2-4).
- Seen on the Mac [run t1]: the game sends its first values ~6 s after boot (zeros at 160/320 Hz, then zeros at
  10 Hz), on the title.

## How they reach a controller
- `rumble_tick` (main thread, `menu_apply_window_requests`, after each round of events) mixes each player's left and
  right values (`runtime/hle/rumble_mix.h`) into SDL's two motors and calls `SDL_RumbleGamepad` with a 200 ms
  duration, renewed every 60 ms while the value holds; nothing from the game for 120 ms (menu open, reboot, stall)
  stops the motors.
- Mix: each band by its frequency (<=160 Hz low motor, >=320 Hz high motor, log-split between); the stronger device
  counts; curve a^0.6 (the pads' rotating motors barely start below ~25%), floor 0.02, then strength
  Low 0.4 / Medium 0.7 / High 1.0.
- One path everywhere (SDL 3.4): on macOS / iOS SDL already drives GameController haptics (CHHapticEngine per handle,
  `SDL3_RumbleMotor` in both the Homebrew dylib and the iOS static lib) and on macOS drives Switch Pro / DualSense /
  DS4 / Xbox directly through HIDAPI (Switch Pro: SDL's low = HD rumble low band at 160 Hz, high = high band at
  320 Hz, both actuators). Our own GCController path would fight SDL for the same controller.

## Setting
Controls tab > Rumble: "Rumble" on/off (default on) and "Rumble strength" Low / Medium / High (default Medium);
ini keys `rumble = 0|1`, `rumble_strength = low|medium|high` (unknown -> medium). Tests: `make test-settings-ini`
(defaults, write, read back by a fresh process), `make test-rumble-mix` (in check.sh).

## Testing
- `LARECOMP_RUMBLE_LOG=1`: every changed game value, every motor change (with the controller or "no controller"),
  the game's send rate every 10 s.
- Scratch runs: `~/smm-work/rumble-158/scripts/run.sh <tag> <secs>` (takes a game slot, hidden, muted, scratch data
  root `~/smm-work/rumble-158/data`); `scripts/padcheck` lists SDL's gamepads and rumbles each (no game).
- No controller was connected to the Mac (the Pro Controller is paired, not connected): see the findings below.

## Findings / status
(see the end of this file, updated as runs finish)

### Findings (2026-12-21)
- Runs t1-t6 (scripted, muted, hidden): the game sends ~50 values/s per device to cmd 201/206 from ~6 s after boot,
  all zeros (160/320 Hz neutral, 10 Hz idle) - so the IPC layout is read right. It loads .bnvib files into
  VibrationPlayers during play (Load 444 / 176 / 112 / 136 bytes, result 0) and later Stops/Unloads them, but in these
  scripted runs it never called VibrationPlayer::Play, so no non-zero game value was seen. The scripts only run and
  jump; whatever the game vibrates for (impacts, damage...) never happened. Not a missing permission: the game imports
  no IsVibrationPermitted / IsVibrationDeviceMounted.
- Output path proven with `LARECOMP_RUMBLE_TEST=1` (t7: a 300 ms pulse every 3 s on player 1): the log shows
  `p1 motors low 30266 high 30266 -> no controller` then `0 0` (0.5^0.6 * Medium 0.7 * 65535 = 30266). padcheck: 0 gamepads.
- Default: on at Medium. Off-by-default would hide a Switch feature that is on by default there and only fires for
  the game's own events; Medium because a pad's rotating motors at full are much harsher than HD rumble.
- Not tested: real rumble on any controller (none connected), the iPad (SDL's GameController haptics), Windows/Linux
  (same SDL call; HIDAPI drivers), a non-zero value coming from the game itself.

## Status
Committed on feat/158-rumble (temporary hook file rumble_debug.c deleted). check.sh passed. Next (owner): connect a
controller, run with LARECOMP_RUMBLE_TEST=1 (should pulse) and play a course with LARECOMP_RUMBLE_LOG=1 to see the
game's own values.
