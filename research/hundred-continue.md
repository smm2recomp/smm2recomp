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

## Left
- check.sh + proper commits (replace WIP 2a1697c5).
- Four-course native-view run (death+retry, skip, game over, title, Continue): report [view] lines.
