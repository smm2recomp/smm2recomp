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

## Status
- [x] note written, WIP reviewed
- [ ] repro unfixed (p30 = e3.log, done by previous helper); check "waiting avoids it"
- [ ] fixed runs: 100 Mario card on (p0,p5,p30,p60,p120), card off, SMM2 Endless
- [ ] drop DIAG, check.sh, commit
