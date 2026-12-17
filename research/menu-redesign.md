# RESUME NOTE: overlay menu redesign (branch feat/menu-redesign, worktree worktrees/menu-redesign) - keep current

Brief: Mods tab first (grouped, plain names, one-line hints, 100 Mario / quick retry / SMM1 / co-op first, technical
ones to Advanced), then a separate Online tab with ONE service choice (Domain / Token under it), then the rest of
~/.switchboard/share/menu-review/proposal.md (Game, Screen & Sound, Controls, Advanced, Resume / Restart bar, touch:
tap text = help, only the control changes the value, Restart tags). Native view: keep key + behaviour, relabel only.
Small screens: iPhone 667x375 pt @2x, Duo outer 1350x1800 / inner 2700x1800 px, iPad 2752x2064, 960x540 desktop.
No merge / push / iPad installs (coordinator does those). Send before/after Mods + Online shots (iPhone + iPad
sizes) to "main" before polishing the rest.

## How to test
- Build (exe only, runtime + mods code; the installed game library is reused):
  `cd recomp && make -s GAME=smm2 GAMELIB_ID=bed0b317fdb76e1f -j6 build/smm2/smm2recomp` (~10 s incremental).
- Scratch data root: `~/smm-work/menu-review/data` (links to the shared extracted game; copies of save / sysdata /
  cache). Never the owner's App Support.
- Shots: `~/smm-work/menu-review/shot.sh <exe> <out.png> <WxH> <tab id> [scroll] [ENV=val...]` (hidden, muted, one
  run at a time). This Mac's displays are 1x, so the window size is the pixel size.
- Baseline exe (origin/main d56734bd): `~/smm-work/menu-review/exe/smm2recomp-before`.
- Shots go to `~/smm-work/menu-review/build/`, key ones copied to `~/.switchboard/share/menu-review/build/`.

## Status
- [x] baseline exe, before shots of Mods / Online at 1334x750 and 2752x2064
- [x] option rows: single column, hint line, tap text = help, switches / segments, tags, wrapping (no cut-off)
      (runtime/ui/option_rows.mm row(): measure, then draw; opt_hint / opt_tag before a row)
- [x] Mods tab regrouped (game_mod_items hook in game_rows.h, table ITEMS in games/smm2/mods/settings.c;
      GMI_ADVANCED ones drawn by mods_page.mm mods_advanced_rows on the Advanced tab)
- [x] Online tab: one service choice (online_rules.c os_service_*, test `service_row` in tools/test_online_setup.c;
      game side online_setup.c game_online_service_*; OCW Address on Advanced)
- [x] tabs Game(5) / Screen & Sound(0) / Controls(8) / Online(3) / Mods(2) / Advanced(6) + bottom bar (menu.mm
      tabs_body, bottom_bar); old ids 1 -> 0, 9 -> 6. Scale: min(h/1080, w/1600), 15..24 pt (touch), rows >= 44 pt
- Test env: LARECOMP_MENU_TOUCH=1 (touch layout), LARECOMP_UI_DENSITY=2 (px per pt); MODINI=<ini> for shot.sh;
  OCW state: data/smm2mods-ocw.ini + RECOMP_OCW_CONFIG=data/ocw-test.json. Run the exe copy exe/smm2recomp-after
  (build.sh copies it): perl's exec of a path with spaces went through the shell and exited at once.
- [x] send Mods + Online before/after to main
- [x] Game / Screen & Sound / Controls / Advanced tabs, bottom bar, smm2.ini leftover keys (test-settings-ini)
- [x] controller / keyboard checked with LARECOMP_HOST_INPUT (sdlpad:dpad_down, sdlkey:E/Down/Up/Left): rows,
  right flips a switch, help under the focused row, Q/E tabs, Up lands on the open tab, Down reaches Resume (b915c0a9)
- [x] all tabs x all sizes shots: ~/smm-work/menu-review/build/final_* and sheet_final_*.png
  (share copy ~/.switchboard/share/menu-review/build/final/); sent to main
- DONE; left for main: merge (native-title helper touched the controls-in-bars row, here in tab_screen), push, iPad
