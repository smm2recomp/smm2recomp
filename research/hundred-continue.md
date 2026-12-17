# 100 Mario: Continue shows SMM2's Endless menu (owner's iPad, 2026-12-17) - resume note

Branch fix/hundred-continue-endless (worktree worktrees/hundred-continue). Scratch data and scripts outside the repo:
~/smm-work/hundred-continue/{data,scripts} (run.sh <tag> <WxH> <secs> [ENV..], reset.sh [smm2] restarts the scratch
server on 127.0.0.1:8671 with the iPad's state, freeze.sh <after> <secs> SIGSTOPs the game). Exe built with
`make -s GAME=smm2 build/smm2/smm2recomp`, generated/ linked to the main checkout's, game lib 5e1a7d linked next to it.

## Root causes (reproduced on the Mac)
1. SMM2's menus after a touch (Challenge Modes tapped on Course World) show no focus and ignore A until a direction
   is pressed. The run side's Continue was A alone, so SMM2 never took it: no course search, the flow's handoff black
   timed out after 10 s and SMM2's Endless menu showed. Repro: LARECOMP_HOST_INPUT="4800:touch:865/439:12" instead of
   the D-pad path; a Right press then made the driver's next A take it. Same on v0.8.0 (not new). Native view: no part.
   Backgrounding / a 100 s freeze: no part.
2. Leaving Challenge Modes (menu Disappear) kept run_d >= 0 and DRV_PLAY: seq_activate needs run_d < 0, so every later
   visit opened SMM2's Endless until a restart; the flow stayed in S_PLAYING (Q_OPEN ignored). With buttons the stuck
   driver's A presses even took Course World back into Challenge Modes and played the run on SMM2's screens.
   Also SMM2's own Endless New Game sets run_d (same lock-out after an SMM2 session) - fixed by the same reset.

## Fix (done, tested on the Mac)
- hundred_start.h: Right before A (Left after it for New Game over a save); a try waits for SMM2's answer
  (bridge_event "search"/"new"), again up to 3 tries, then give up: run side reset, HUNDRED_ERROR -> the select, the run
  kept (endless_restore_run). menu_disappear resets the run side and closes the flow (hundred_flow_close).
- Test: make test-hundred-start (in check.sh). RECOMP_MOD_TEST_START_DEAF=<n> for game runs.
- Mac runs passed: touch Continue (native off/on), button Continue, New Game over save / without (touch), give-up then
  Continue, leave during a stall then Challenge Modes again, Save & Quit then Continue, restart then Continue, SMM2 run
  saved alongside (kept 5 lives / 2 clears), 100 s freeze on the select.

## Four-course native-view run (Mac, 1376x1032 = 4:3, autoplay)
- [view] lines: title "on title 384x288 (screen 1.333, area 3760x432)"; menus / cards "16:9 no camera 384x216";
  100 Mario course TKN-4FH-FGG "on Endless / 100 Mario 384x232 (screen 1.333, area 1360x232 low camera)" every
  attempt (the low-camera cap, native_view.c:165, not touched). iPad logs: Course World course 384x288 full,
  100 Mario course 384x232 low camera.
- Reached: Continue, 3 deaths + retries (lives 12 -> 9, posted). Not reached: 4 courses, game over, title.
  The 4th attempt: autoplay's skip (Minus held 200 of every 240 present frames) showed SMM2's shrinking "Skip!"
  count (3) but never completed in 11 min, Mario left standing. The game ran at ~37 fps (GPU shared with another
  agent's game): likely the hold is shorter than SMM2's count at that speed - a test-harness issue, unconfirmed.
  A rerun (v5) under the same load took 124 s to reach the select and got no further in 330 s.

## Rerun 2026-12-17 afternoon (scratch branch scratch/hc-native-title = this branch + fix/native-title-controls)
- Autoplay hold fix (bridge.c driver): g_test_buttons lease 4 -> 30 frames (b = 0 still releases at the next
  wake). The driver thread woke late on a busy Mac, so held buttons flickered (Right + Y too) and the Minus hold never
  finished SMM2's "Skip!" count. With it: 13 skips in v6. Also mod_shot "finished" after a run ends.
- v6 (LIVES=5, jump, skip 10): Continue after a touch, 14 courses, 4 deaths with retry, 13 skips, game over.
  Every course "384x288 (screen 1.333, area NNNNx432)", low-camera ones too ("1360x432 low camera": the
  native-title branch fills them). Between screens "16:9 no camera 384x216" (cards, SMM2's black, the flow's map /
  select: 16:9 boxed, touch controls in the bars).
- v7: the pause Quit at frame 6050 didn't take: the jump autoplay's A closes SMM2's pause. After the game over the
  screen stayed (no [view] change) with B every 4 s for 8 min.
- v8 (autoplay "run", LIVES=3): the Plus at 6050 landed in the miss demo and A opened Mario's Moves (harness timing,
  B later closed it); then 4+ courses with skips, all 384x288; no game over before the 900 s limit.
- v9 (LIVES=1): game over -> SMM2's black, then Course World ("16:9 no camera 384x216", boxed like every SMM2 menu).
  B every 5 s on Course World did not go to the title.
- v10 (no autoplay, native on): Continue, pause Quit (Save & Quit), select, Continue: course 384x288 low camera both
  times; menus / select 16:9.

## Left
- Nothing for this job (no merge / push). Scratch branch scratch/hc-native-title is local only.
