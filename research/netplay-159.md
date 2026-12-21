# #159 Network Play: a plain message instead of a bare error 2306-0116 - resume note

Branch fix/159-netplay-message (worktree worktrees/netplay-159). Runtime + mod only (no `make gen`): recomp/generated
linked to the main checkout's (GAMELIB_ID 608304bca44f2c4b), build/ -> /Volumes/SSD/smm-work/netplay-159/build with a
copy of that game library. Scratch data, scripts and runs outside the repo: /Volumes/SSD/smm-work/netplay-159/data,
~/smm-work/netplay-159/scripts/run.sh <tag> <secs> [ENV..] (takes / releases a game slot; INPUT=, EVERY= / FROM= /
UPTO= window shots via LARECOMP_HOST_INPUT "shot", MODINI=, WIN=).

Menu path (frames, scratch save, skip_intro): 2500 L+R (title -> Make / Play), 2800 Right, 2900 A (Play: Story /
Course World / Coursebot), 3300 Down, 3400 A (Course World), 3800 Down, 3900 A (Network Play: Co-op / Versus /
Play with Friends / Nearby Play), then 4400 A = Co-op, or 4300 Down + 4400 A = Play with Friends.

## What happens (before the fix)
- ocw (the reporter): the game's own NEX client is logged in to OCW; Network Play's search fails and the game opens
  the error applet with 2306-0116 (am.c showed "The game reports error 2306-0116. If it's an online error ...").
- ours (built-in / own server): the mod answers the enl session; a matchmaking command (enl +0xe4 = 3..7) was dropped
  silently: Play with Friends showed "Searching for a room..." for good (no error at all). Co-op (and Versus) show the
  game's own "This service is not active right now" (the mod's application config leaves Network Play's switches 0):
  no code, left as it is.
- local-nex: a developer's test server with its own matchmaking: unchanged.

## Fix
- online_rules.c/.h: os_netplay_notice(module, desc, netplay, backend) / os_netplay_text - the message; true for a
  NEX error (2306-xxxx) after a matchmaking command, and for 2306-0116 itself, with ours / ocw only.
  Test: make test-online-setup (case netplay_notice).
- online.c: enl_login notes a matchmaking command (every backend, before the game's own cLogIn runs); ours: the
  dropped command shows the notice (no code). game_online_error(module, desc, ...) (hook signature now carries the
  code; runtime/game_hooks.c weak default, am.c passes it) shows the notice instead of the bare code.
- Message: "Online multiplayer (Network Play) isn't available: it found other players through Nextendo Network,
  which has shut down. Course World and the Endless Challenge still work online, and co-op works locally."
  (+ " (Error 2306-0116)" when the game gave a code).

## Status (2026-12-21, done)
- Tested on the Mac (scratch data, built-in server): Play with Friends shows the notice over "Searching for a room..."
  (log: "enl command 7: Network Play asks for a match", "[mod] notice: ..."); Co-op shows the game's own "This service
  is not active right now" (no code), unchanged. Shots: ~/.switchboard/share/159-netplay-*.png.
- OCW not run live (needs the owner's sign-in); its path (error applet 2306-0116 -> notice) is covered by
  make test-online-setup (netplay_notice), which passes. scripts/check.sh passed.
- Committed on fix/159-netplay-message; not merged or pushed.
