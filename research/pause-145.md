# #145 follow-up: Start right as a Challenge course begins freezes the game - resume note

Branch fix/145-early-pause-freeze, worktree worktrees/pause-145 (build -> /Volumes/SSD/smm-work/pause-145-build).
Scratch: ~/smm-work/pause-145/{data,scripts}: reset.sh (test server 127.0.0.1:8675, 100 Mario easy saved),
run.sh <tag> <WxH> <secs> [ENV..] (hidden, muted, scratch data root), slot.sh <run.sh args> (takes a game slot).
Reporter's log: /tmp/ghlogs/36421938.log (also on the issue): Super Expert, SMM1 card on, "the course starts", then
1 draw per frame for good (the picture stops), window closed.

## Cause (reconstructed from the previous helper's WIP + its logs e2/e3, checked in the generated code)
- The Endless scene's play state exec (main+0x1bb9440, bridge.c PLAY_EXEC): `if (+0x244 frames == 0) step(+0x280) = 0`;
  step > 3 -> nothing; step 0: page +0x298 vtable+0xa8, step 1; 1 -> 2; 2: f_70017c02a0 then step 3; step 3 = the play
  (takes Start -> the pause).
- bridge.c course_held() (#145 delay fix, v0.8.x) skips the exec while the course waits under SMM1's card. The
  machine still counts the state's frames, so the first real exec call sees +0x244 = hundreds, never resets the step,
  and the step stays at what the previous state left: 4. The course itself runs (the course scene updates it), but the
  play state does nothing: Start sets the pause's world stop (flags +0x330 bit 0) and the pause never opens = freeze.
  e3.log (unfixed): released with +0x244 379, step 4; after Start flags330 = 1, pause exec never ran.
- Fix (WIP, bridge.c play_exec): on release, +0x244 := 0 (hundred_start.h hs_play_frames_on_release), so the exec does
  its own entry (steps 0-2) on the course's first real play frame. Model test in tools/test_hundred_start.c.
- Test hook (WIP): RECOMP_MOD_TEST_EARLY_PAUSE=s<n>|p<n>[,...]: Return key n frames after the start request / first
  play frame, closed again 180 frames later; DIAG lines (to drop before commit).

## Runs (scratch, 1280x720, ~35 fps: GPU shared)
- Harness: run.sh needs RECOMP_HUNDRED_SELECT_KEYS=1:220:A (Continue on the select) and RECOMP_HUNDRED_SMM1_CARD=1
  (the card is OFF by default in the harness; without it there is no hold and no bug). RECOMP_MOD_TEST_NO145=1 (temp)
  = unfixed.
- u600 (card off, unfixed, Start p600): no hold, step 3, pause opened and closed. OK.
- ur (card off, unfixed, Start p30 + RECOMP_MOD_TEST_PIT=400): no hold, pause OK; after the pit miss nothing more
  happened for 500 s (no retry logged) - harness/miss path, not looked into.
- e3 (prev helper, card on, unfixed, p30): held 8 s, released +0x244 379 step 4, Start -> flags330 1, no pause = bug.

- f0 (card on, FIXED, p0 = first play frame): held 10.7 s, released; +0 step 2 / +0x244 1 (entry ran), pause state
  ran (SMM2's PAUSE MENU shot), closed, the course plays on (timer ticking, full draws). Shots in
  ~/.switchboard/share/pause-145/.
- f60 (card on, FIXED, p60): held, released, step 3, the pause opened and closed.
- f120 (card on, FIXED, p120 = 2 s): held, released, pause opened and closed.
- fs300 (card on, FIXED, Start 300 frames after the start request = under the card, still held): that Start is
  ignored (no pause, harmless); the second Start 1.6 s after the release opened SMM2's pause normally.
- u600c (card on, UNFIXED, Start p600 = 10 s in): held, then "NO pause" too: with the hold the unfixed play state
  never takes Start for that whole course. The reporter's "waiting helps" = courses that weren't held (card done
  before the course loaded: card off, or a slow load) - the card-off runs never hold.
- e30 (SMM2 Endless, ruleset smm2, p30): no hold path; pause opened, course plays after (unaffected).
- Removed the DIAG lines; the test hook now logs "60 frames after Start: the pause is open | NO pause" and
  "2 s after the close: the course plays | NOT playing" (pause_exec stamps pause_seen_at).

- Final binary (bb6db287): g30 (card on, p30): held, the pause is open, the course plays after the close;
  goff0 (card off, p0): no hold, pause open, plays after. check.sh passed (cargo target on the SSD, removed after).

## Status
- [x] note, WIP reviewed; repro (e3 p30, u600c p600 unfixed); fixed: card on p0/p30/p60/p120/s300, card off p0,
  SMM2 Endless p30; DIAG dropped; check.sh passed; committed bb6db287 on fix/145-early-pause-freeze.
- Not done: no merge/push/reply (needs Adrian). The card-off pit-miss stall in run "ur" (no retry after
  RECOMP_MOD_TEST_PIT's miss, 500 s, unfixed build) was not looked into - may be harness only.
- Build output kept at /Volumes/SSD/smm-work/pause-145-build (game lib 137 MB + exe); scratch in ~/smm-work/pause-145.
