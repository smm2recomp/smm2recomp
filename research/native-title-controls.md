# RESUME NOTE: branch fix/native-title-controls (Native view fixes, 2026-12-17) - keep updated

Worktree: `worktrees/native-title` (from origin/main d56734bd). No merge / push / tag / iPad from this job.

## Done (committed, check.sh passed before each)
1. 5d9cda8b title play-menu labels on their buttons (text vs 0xd761bddf3c7cd949 added to `k_ui_vs`).
2. fa5fea88 title HUD to the image's top edge (`title_hud_anchor`; top-corner panes + row neighbours, e.g. SMB3 P).
3. b5dbe0a1 touch controls always over the picture while `g_settings.native_view` is on (touchpad.mm layout()).
4. 1a3eab6d low-camera areas not capped at 232 tall (native_view.c game_view_tick).
5. (iPad build 597 finding) top HUD keeps clear of the touch controls' top row while they're shown
   (`touchpad_top_inset()` in touchpad.mm, `top_shift()` in native_view.c; also at 21:9 where the HUD only moves
   sideways into the corners under the buttons). Touch hits on moved panes now store the real vertical move (layout
   px). Verified with LARECOMP_TOUCHPAD_SHOW=1: title (SMW) + course (c_m3) at 4:3 / Duo / 21:9 (`TP_after_*`,
   `TP_sheet_after.png`), and without it the HUD is back at the top (`TP_sheet_controls_off.png`). 16:9 unchanged
   (box = image; HUD under the controls as on main).

6. (owner decision, iPad) low-camera band fades to black: native_view.c widescreen_band_fade + g_band (game thread:
   band = (view top - (area bottom + 232)) / view height, only when low && h > 232); renderers mark the frame's first
   pass into a reshaped target and blend a black ramp over it when that pass ends (renderer.m band_mark /
   band_fade_end; vulkan/exec.c band_pass / band_fade_end, shaders.c band.frag). That pass is the background's own in
   SMB1 / SMB3 / SMW / NSMBU (per-draw targets logged), so Mario, the course and layouts stay unfaded; 3D World draws
   everything in one pass, so there the fade covers the scene in the band (still under the HUD). area_size's low now
   also reads the course copies at +0x40 / +0x48 (the game zeroes +0x28's main-area boundary type ~12 frames into
   play). Vulkan: syntax-checked + band.frag compiled with glslangValidator, not run (no Vulkan on the Mac).

## Verified (Mac, hidden muted runs; shots in ~/smm-work/native-title-shots/)
- Title, every style (SMM2_SEED 1 SMB1, 5 SMB3, 9 SMW, 3 NSMBU, 4 3D World) x 4:3 2752x2064 / Duo 1335x939 /
  21:9 1680x720 / 16:9 1280x720, Wait screen and play menu: `before_*` (main) vs `after_*` (fixes 1-3),
  `A_after_*` (fix 4, 4:3 / Duo / 21:9). Labels on buttons everywhere; HUD at the image top (and sides at 21:9).
- Setting off (RECOMP_NATIVE_VIEW=0) at 4:3 and 16:9, SMB1 + NSMBU titles: `off_before_*` vs `off_after_*` differ
  only by animation (cheep cheeps, NSMBU background).
- Courses at 4:3 (SMB1, NSMBU, 3D World): start, walk, pause menu: `before_course_*` vs `after_course_*`, identical
  layout (pause menu text unchanged).
- Low-camera courses in all five styles at 4:3 / Duo / 21:9 (`A_nocap_course_*`): sky and 3D backgrounds fill.
- Return to the title recomputes the view: Course Maker -> door -> title, test play -> Maker -> title, Course World
  -> menu -> Back to Title (`A_return_*`, logs ret3 / ret4 / ret5).
- NOT tested: touch controls (no touch input on the Mac runs; code path reasoned only); 100 Mario course at 4:3.
- Pre-existing, not fixed: SMB1 title at 21:9 draws the course only over the left ~3/4 (black on the right), same
  on main.

7. 33ec03fa wipes as one item (B-wip4: ui_item clustering, glyph origins never join a wipe, static panes keep last
   frame's anchor). 3D World pipe wipe 4:3 / Duo / 21:9 matches setting off.

## Current job (2026-12-17, second helper): 1 transition sweep -> 2 split 1-Up cards -> 3 SMB1 title at 21:9
(status lines below are updated after each step)
- Tooling added in ~/smm-work/native-title/: transit_course.py (c_t<door|pit|goal|warp|cpipe>_<style>.dat in data/),
  sweep.sh <kind> <style> <shape> <nv> (burst + contact sheet to ~/smm-work/native-title-shots/T/), sweepall.sh
  (skips sheets already made: just re-run it), sheet.sh, set_queue.py <code> (100 Mario queue head). burst.sh now
  stops the run once the last shot is saved. Boot-course goal crashes ~1550 after the clear with nv 0 too (harness,
  not ours): goal/results beyond the celebration only in 100 Mario. Clear pipe: generated one isn't enterable (skip).
- 1a: fix: area_size read low camera from +0x28 first; after a low-camera title course, +0x28 said low for a normal
  course -> band faded the top of an SMW course black. Now +0x40/+0x48 (matching rt/top) first. Committed (below).
- (2) sweep DONE: nv1 at 43s / duo / 219 all styles + 3w warp, nv0 43s for m3 wu 3w (m1 mw nv0 skipped). Only
  finding left OPEN: 1c below. Door test near left edge: c_tdoorL_m1 (DA=12 DB=8 transit_course.py door): circle
  centred ~28 world px right of Mario (DL_m1_988.png) = game's camera centre clamped with 384 half-widths (camera
  target 224.5 vs real view centre 252); no field with it found in V / camera / view-size dumps -> needs RE of the
  wipe's centre (hook it to use the real view). Mid-area wipes are centred.
- 1c (open): circle iris at 21:9 opens right of Mario when he's near the area's left edge (all 5 styles, pipe sheets
  T_pipe_*_219_1): the wipe's layout position looks measured from the view's left edge at 384 scale; boxed, it lands
  (1-fx)*640 layout px right. Wipe panes (fs 66f9cabbd22f0557, vs 67ef2df8...): hole rect e.g. -742,-264..-294,184
  with 4 big black panes round it (RECOMP_NATIVE_VIEW_RECTS log data/R_pipe_m1.log f1478). 4:3: looked right.
- (1) DONE (commit below): band fade now drawn once, over the finished scene, right before the frame's first layout
  draw (Metal + Vulkan draw it at once; Vulkan untested), black over the band's top half. Shots native-title-shots/band/.
  Water title = SMM2_SEED=18 (2912x432 low camera).
- Coordinator order now: (1) iPad NSMBU underwater low-camera title shows no band fade (shot
  ~/smm-work/native-title-shots/IPAD_602_nsmbu_water_lowcam_title.png), (2) finish sweep (nv0 43s runs left: re-run
  sweepall.sh), (3) 1-Up cards, (4) SMB1 title 21:9.
- 1b: sweep 4:3 nv1 done for m1 m3 mw wu (+3w pipe/door); all fine apart from 1a. Next: rest of sweepall.sh.
- (3) 1-Up cards DONE (commit below): cause at 21:9 (4:3 is fine, fx = 1): the cards come out of the HUD's 1-Up box
  touching it, so ui_item joined them to the box (moved left the margin); once they no longer touched it (or one card
  still did) they jumped the margin at once, one by one. Fix: rect records 9 floats (+ still: frames the rect has been
  the same, + decided); moving panes (still < UI_STILL=4) also join moving panes within 32 (ui_link), and slide from
  the item's moving panes' mean side of the last frame (ANCHOR_SLIDE 0.15 of the margin a frame); a new pane's item
  also uses panes drawn earlier in this frame (UI_THIS_FRAME: the HUD's first frame); values forced by a dimming / a
  wipe don't seed a slide. Verified 21:9: 3W (3, 1, 0 cards), SMB1, SMW, NSMBU 3 cards fly out together; SMB3 not
  reached (autoplay can't hit its roulette box; same panes). 4:3 3W unchanged. Wipe sweeps pipe m1/3w, door 3w, goal
  wu at 21:9 match the earlier sheets (T/R_*). The end-of-award spread of the cards is the game's own (symmetric).
  Shots ~/smm-work/native-title-shots/cards/ (K_*), H8 crops. Repro: ~/smm-work/native-title/cards.sh <tag> <code>
  [WxH first step n] (100 Mario continued run via RECOMP_MOD_FLOW_TEST=0 + _CONTINUE=1; set_queue.py restores a run
  from endless.json.bak, sets clears 1 + a history entry so SMM2's menu offers Continue - else A makes a New Game and
  the queue head is lost). Cards ~frame 6300-6750 depending on style. The mod's skip hint ("3 Skip!", the picture
  shrinks) stays whole.
- (5) iris RE so far (v3.0.3 Ghidra /Volumes/SSD/smm-work/ghidra SMM2v303; JAVA_HOME=/opt/homebrew/opt/openjdk@21 needed
  for analyzeHeadless; extra scripts /tmp/tc/gs Xrefs.java, StoreOff.java): the circle is layout Cmn_Fade_00 (anims
  OutCircleB/InCircleB, pane N_Pos_00 = the hole's position). FUN_710192e480 (fade layout init) keeps N_Pos_00's pane
  at layout+0xa08. Fade controller (param_1, layout at +0x280): +0x294 out-position, +0x2a0 in-position, +0x2ac the
  pane's default (vec3, layout px); FUN_710192f1a0 (out) / FUN_710192f5a0 (in) / FUN_710192f470 apply them to
  N_Pos_00 (pane vtbl +0x98 SetTranslate). Not found yet: who writes +0x294 / +0x2a0 (no 8-byte store with that
  offset; float stores at 0x294 are actor code). Idea: hook FUN_710192f1a0 / f5a0 entry (like bridge.c's exec hooks)
  and move the x by the view's offset (needs Mario's real screen x, or the game's camera-centre error).
- (4) SMB1 title 21:9 DONE: romfs title_course_data_02 (M1 underground, SMM2_SEED=1) is built on columns 0-23 only,
  24-71 empty, black background: not a draw bug (main shows the same). f1aac13a capped the title view at 384; then
  (coordinator) width only: title_built_w() cuts the view's width back to the last built column from the view's left
  (never below 384); height untouched, so 4:3 / Duo fill the screen (384x288 / 384x270, no bars), 21:9 gets side bars
  (a 384-wide course can't fill 21:9 without showing the empty part). SMB3 title 21:9 still 504 wide. Shots
  native-title-shots/smb1title/ (smb1_title_43_and_219.png, S3_*, S2_after_smb1_duo_*).
- (1b) coordinator 2026-12-17 night: iPad (4:3, 3D World) "if you get any the cards are split at first". Repro at
  1376x1032 (iPad ratio), every frame 6700-6789, nv1 / nv1 + LARECOMP_TOUCHPAD_SHOW=1 / nv0, 3 and 1 cards:
  /tmp/cards43.sh -> sheets ~/smm-work/native-title-shots/cards/Q_*. Then the 21:9 iris (time box ~90 min).
  Overnight: Mac only, never the iPad. First window (6700+) was too late: the cards come out of the HUD at ~6520
  and settle by ~6545 at 1376x1032 (Q2_* runs: /tmp/cards43b.sh, frames 6505-6574 every frame, SECS=900 needed;
  per-frame shots slow the run). Q2_3_touch (nv1, touch shown, 3 cards): cards leave the 1-Up box as one piece and
  fly to the middle whole, every frame (zoom sheet cards/Q2_3_touch_zoom.png). RESULT: not reproduced. Every
  frame 6505-6574 whole in Q2_3_touch, Q2_3_nv1 (exit frames one by one: Q2_3_nv1_zoom_exit.png), Q2_1_touch,
  Q2_1_nv1, same path as Q2_3_nv0 (bars). iPad build 617 (integration c33911dc, 21:40) has d0bb42b8's
  native_view.c (no 8d43e1cf): built that as build/smm2/smm2recomp_old617 (EXE=build/smm2/smm2recomp_old617) and
  ran Q2_3_old_touch: also whole every frame (Q2_3_old_touch_zoom_exit.png). So on the Mac neither the iPad's code
  nor the branch splits the cards at 4:3; no code change. Needs an iPad recording / screenshot of the split to go
  further (could be the iPad's real touch inset / safe area, or a style other than 3D World).
  zoom.sh <tag> <first> <last> [step] [cols] makes the top-left crop sheets.
- (5) iris, more: mid-course the iris is centred on Mario at 21:9 (T_door_m1_219_1): the game's hole position is
  relative to a camera centre; only where the wide view is clamped at an area edge (centre L+252 vs a 16:9 camera's
  L+192) does it miss, by that difference (60 world px = 200 layout px at 21:9). writer of +0x294 still not found
  (no add/str #0x294 outside f1a0/f470/adb0; tried OpOff.java in /tmp/tc/gs). Next: find the game's own camera
  centre at runtime (RECOMP_NATIVE_VIEW_LOG=3 dumps at the wipe) and shift the wipe item by the difference.
- (5) iris TIME BOX ENDED 2026-12-18 ~01:15, not fixed, no code change. Findings:
  - Run I_pipe_m1_219 (burst.sh, EXTRA="RECOMP_NATIVE_VIEW_LOG=3 RECOMP_NATIVE_VIEW_RECTS=1"): in the sub-area the
    view is 0..504 (V +0x1c centre 252); no 192 anywhere in V, the camera, its view-size object or H. Hole centre
    layout -518 (box) = world ~97 in the image, Mario ~32-37: the game placed it as if the view's centre were 192
    (a 16:9 camera clamped at the area's left edge), i.e. 60 world px (200 layout) right. Mid-course (door, 21:9)
    the iris is centred on Mario, so the game's position is centre-relative, not left-edge-relative; one point can't
    tell its scale (1280/384 vs 1280/w) apart - a pipe exit off-centre mid-course would.
  - Writer of the fade controller's +0x294 (out) / +0x2a0 (in) still unknown. Ruled out: immediate stores of
    s/w regs at #0x294/#0x298/#0x29c together (14 functions, none the fade's: 7101937bd0, 71018de610/870 are other
    objects), q/stp stores at 0x290/0x2a0 (other modules), add #0x294/#0x28c (only f1a0/f470/f5a0/f930/adb0
    themselves). So it is written through another base (the controller embedded at an offset in a bigger object,
    or a memcpy). Next options: (a) a hook at FUN_710192f1a0 / f5a0 entry (needs the game library regenerated: a
    HOOK_POINTS entry like mods/native_view.py) that logs +0x294 with V and the player's x, to fix the formula, then
    shift x there by (game centre - view centre); (b) find the player->fade request through the pipe/door exit
    code (string refs of the scene change) instead of the controller.
  - Scripts: /tmp/tc/gs OpOff.java (add with an immediate), StoreOff.java; outputs /tmp/tc/add294.tsv, st290.tsv,
    st28c.tsv, st298.tsv; decompiles /tmp/tc/dc5..dc7, dr/. (copied to ~/smm-work/native-title/iris/.)

- (6) course clear screen (iPad build 626, Adrian: "stretched, bars above and below the text"). Reproduced at
  1376x1032 nv1 + touch (cards/C1_3w_touch.png vs C1_3w_nv0.png). Cause (RECOMP_NATIVE_VIEW_RECTS log C2_rects.log
  f6790): the clear layout draws its yellow strips (layout y -360..-226, 226..360) and the "COURSE CLEAR!" text with
  vs d064ca8d82f2204f (ortho projection 2/1280, 2/720): not in k_ui_vs and not ui2d's perspective projection, so
  drawn on the whole image - text stretched to the image's shape, strips at the image's edges while the middle band
  (vs 67ef, -226..226) is boxed; the stretched navy background (whole-screen pane) showed in the gaps. Fix: d064 in
  k_ui_vs; full_width_pane(): a pane as wide as the screen is drawn as wide as the image, and one reaching the
  screen's top / bottom reaches the image's (other edge stays in the box). Easy to undo: both are separate lines in
  box_ui / k_ui_vs. Before/after: native-title-shots/clear/B_clear_43_off_before_after.png, cards/C3_*.
  - 21:9 exception (decision, easy to undo: one line in box_ui): the text composite (vs d064 fs a953ae8cc9f27762,
    ntex 2, t0 1920x1080; texture coordinates from its texture matrices, not the screen) boxed at 21:9 showed navy
    pieces of the text beside it and white gaps (C4/C9/C11 *_6800 crops). Not from: its viewport vs projection
    boxing (identical), the 33067840 strip copy's side shift (cx 1622: removing it, or not scaling the copy, left
    the pieces), d064's whole-screen pane, the 7fa5 glyphs. Likely the texture it reads holds the text laid out for
    the whole image. So at fx < 1 it stays on the whole image (stretched wider, as before the fix, clean); taller
    screens box it (4:3: a thin white fringe under the letters remains, C3_3w_touch_6790 vs C1_3w_nv0_6790).
  - Results panel at 21:9 (pre-existing, same before the fix, C6_before_219): its pieces near the sides go to the
    image's sides and the Quit button's caps come apart from it: the strip copy (vs 33067840) marks menu_up()
    every frame, so hud_anchor's menu rule (each side of a pane to its side) applies to the whole results screen.
    Not fixed (separate item).
  set_queue.py now takes PASSED= / LIVES= (PASSED=7: the next clear ends an 8-course 100 Mario run).
  - 4:3 white fringe under "COURSE CLEAR!" (2026-12-18, ~90 min box, NOT fixed; all experiments reverted). It is the
    same in every 72fce086 run, frame for frame (white offset bits under C, S, E, A, !), and absent with Wide view off
    and before 72fce086 (text on the whole image). Ruled out, each with no pixel change at 6800-6840 (E1..E6 runs,
    data/build/na/E*_43_*.png): (a) vs 8add2a357e13b02b, a plain-target draw reading the reshaped scene (a 3D mesh
    with screen-projected UVs, not a strip copy); (b) copy_texture of a reshaped image into a plain one (never
    happens there: no log hit); (c) the text composite's capture texture coordinates (fs a953 = t1*(1-a0) + t0*a0,
    alpha max; t0 by nn::ui2d texture projection, rows u[72..79], flag u[137], capture rect u[132..135] = 1024x180
    at -512,90; scaling them into the box changed nothing); (d) render resolution (same at 2752x2064, scale
    1.4x1.8); (e) RECOMP_NATIVE_VIEW_BOXMODE=1 (viewport boxing for every UI draw). MSL of the programs:
    LARECOMP_SAVE_MSL=1 plus a temporary hash-named dump (data/build/msl/h_<vs>_<fs>.metal, kept). Next suspects: the
    7fa5 glyph draws (fs c9ee00d78a0873ea / dc2faa3b45ad597b, two projections 1.391 and 1.545 in one frame) that
    draw into the reshaped scene beside the composite, and what fills a953's t1 (a 1920x1080 plain target):
    RECOMP_DUMP_TEX=<frame> (data/build/tex_06820_*.png) shows the 1920x1080 f0x25 images already holding the fringe.
  - 21:9 (item 2): the quick try (boxing a953 with its capture coordinates mapped into the box) had no effect, as
    above; the 21:9 exception (text on the whole image) stays.
  - Regression check of 72fce086 (2026-12-18, 4:3 1376x1032, touch controls shown; sheets in
    native-title-shots/cards/G2_on, G3_on, R1_on and T/TP_goal_*):
    game over (LIVES=1 on the pit course MC1-7D0-QNG, made by ~/smm-work/native-title/pit_course.py and uploaded
    to the local server): ok (death, fade, "GAME OVER" centred and unstretched on black, back to the Endless menu).
    100 Mario run clear (PASSED=7): ok as far as reached (results panel, then the ending scene with Toad, drawn as a
    16:9 strip with black above and below: the course image, not a layout, so not from 72fce086; the SMM2-style run
    clear screen after it was not reached in the shots). Test play goal (c_tgoal_3w / m1, on and off): ok (no clear
    layout in test play: flag, fade back). Endless results, world clear, Super Expert: not reached.
  - Fringe, round 2 (not fixed, reverted): the vs 7fa5 glyph draws in the clear frames are the results panel's
    header (x about -560, y 244..285), not "COURSE CLEAR!". Turning off the 33067840 strip copy's box mapping
    (NV_TEST_NOSAMPLE) changed nothing either. No change of any of a953's inputs moved a pixel of the text: the text
    seen is likely not drawn by the a953 draw that RECOMP_NATIVE_VIEW_RECTS lists, or comes from a target filled
    earlier. Next: RECOMP_DUMP_TEX at a frame mid-animation and LARECOMP_DEBUG_FRAME to list every draw into each
    target in that frame, to find which draw puts the white pixels there.
  - Fringe, round 3 (2026-12-18, not fixed, all debug code reverted). LARECOMP_DEBUG_FRAME=6820 (+
    LARECOMP_LOG_FSHASH=1 for the hashes) lists the clear's draws: (1) a plain 1920x180 target ("strip") gets the
    navy glyphs (vs 7fa5, fs abb3d2117aa82cfc, atlas 1024x4096) and a 67ef/66f9 pane with a 1024x180 R8 texture;
    (2) in the scene (1152x864 reshaped at 4:3), a 67ef/66f9 pane at -410,-72..410,72 draws a static CPU-uploaded
    1024x180 texture: "COURSE CLEAR!" in white with grey shading (clear/fringe_white_text_texture_alpha.png) - the
    white of the slivers - then d064/a953 draws the navy text over it from the strip. Both scene panes are boxed by
    the viewport (mode 1) with the same rect, so the navy no longer covers the white: the navy, from the strip,
    comes back smaller or higher than the white. The scene layer already has the slivers before the final copy
    (clear/fringe_layer_vs_final.png). LARECOMP_SKIP_FSHASH=c9ee00d78a0873ea / dc2faa3b45ad597b change nothing (not
    these glyphs). Next: compare the strip's contents with Wide view off (dump its alpha: renderer_save_texture_alpha
    skips this format) and log the a953 draw's ub0[56..79] with Wide view off vs on; and try mode 2 for both panes.
  - FIXED (round 4, 2026-12-18): the slivers came from a second d064 / a953 draw that samples a reshaped texture
    (t0 1920x1080 at scale 0.6x0.8: the screen-sized layer the navy letters are drawn into; t1 the 1024x180 white
    lettering). The renderers never box a draw that reads a reshaped texture, so it stayed on the whole image: its
    white (t1) came out taller than the boxed white pane's under it. Found with a temporary per-draw log of fs a953 /
    66f9 (render target, pass scale, vp_s / vp_o, texture sizes and scales, ub0): Wide view on vs off. (The "double
    boxing" idea was checked first: the 1920x180 strip is a plain target, its draws never reach box_ui.) Fix: a new
    hook widescreen_box_scene_pane (runtime/game_hooks.c weak 0; renderer.m and vulkan/exec.c call it instead of
    keeping 0 for draws that read a reshaped texture); native_view.c boxes only vs d064 + fs a953 by its projection
    and maps its ui2d texture projection rows (u[56..63] / u[72..79] when u[136] / u[137]) into the box's part of
    the layer. With that, the 21:9 exception (a953 on the whole image when fx < 1) is gone: 21:9 is boxed and clean
    now, no longer stretched wide. Easy to undo: RECOMP_NATIVE_VIEW_NO_SCENE_PANE=1 turns the hook off (tests).
    Sheets: clear/slivers_fixed_43_off_old_new.png (Wide view off, 72fce086, new x3), clear/after2_43_touch.png,
    after2_219.png, after2_duo_touch.png. Title / HUD: not rerun - the change only touches the d064 + a953 pair.
  - Results panel at 21:9, split Quit caps: FIXED (round 5). The panel's frosted pieces (33067840 copies with small S)
    mark menu_up(), so the menu rule places each pane by its centre; the Quit button's caps (16 and 26 px wide, its
    shadow's too) took the side of the image while the button itself (centred, anchor 0) stayed: ui_neighbour_anchor
    only counted neighbours that had moved. Now a cap (<= 32 px) next to a pane 4x wider takes that pane's anchor,
    also 0 (ui_neighbour_anchor_found). Menu rule only (fx < 1): 4:3 / Duo unaffected. 21:9 pause menu compared
    before / after: same (clear/pause_219_before_after.png). Sheets: clear/results_219_quit_crop_before.png /
    _after.png, results_219_fixed.png, results_43_touch_after.png. (Checked and left: the clear's band copy also
    marks menu_up(); not the cause.)
  - Super Expert (round 5): ok at 4:3 touch, Wide view on (clear/super_expert_43_touch_on.png): its clear and results
    as Easy's, then the ending with Peach - the same 16:9 strip as the Easy ending (no course camera, Wide view off
    there; see below). Reached with DIFF=super_expert PASSED=5 (set_queue.py now takes DIFF=) and
    RECOMP_MOD_FLOW_TEST=3 after cards.sh's own =0. SMM2's own Endless results and the world clear: not reached
    (SMM2 rules need the server's "runs" entries and 5 deaths; the world clear needs a Super World or Story save).
  - Endless results, world clear, Super Expert: not reached (set_queue.py edits only the easy run; Super Expert
    needs its own menu inputs). The ruleset-hundred game over goes straight back to the Endless menu.
  - 100 Mario ending (Toad / Peach castle scene after a run clear): a 16:9 strip with black above and below at 4:3,
    the same with Wide view off (clear/ending_100mario_43_off.png vs cards/R1_on.png). The view log says "16:9 no
    camera" from frame 6978: the scene has no course camera (CAMERAS pointer), so the native view is off there.
    Filling it would mean widening that scene's own camera - a separate item, not a regression.

## Leftovers job (2026-12-18 evening, third helper): 1 3D World desert top strip -> 2 NSMBU castle band -> 3 SMM2
Endless results / world clear with touch shown
- Tooling: ~/smm-work/native-title/lshot.sh <tag> <course> [ENV=..] (copy of ~/smm-work/bg-fill/shot.sh for this
  worktree: 1376x1032, NV=0 for Wide view off, TP=0 for touch hidden, SH2=0 standing shot only; shots to
  ~/smm-work/native-title-shots/leftovers/). Courses c_t<theme>_<style>.dat copied from the bg-fill worktree's data
  (theme 2 castle, 7 desert; mkcourse_nv.py). lsurvey.sh: the 3D World themes, fix on / off.
- (1) desert strip: CAUSE. Not the background camera (an off-axis frustum on the bg layer camera, proj +0xb8 offset
  y, moved the NSMBU background but nothing in 3D World). 3D World renders its background into its own target
  (DTA[37] -> DTA[34], 1360x765, already the view's shape and full height), then draws it into the field
  (DTA[38] 1600x900) with one 16:9 quad (vertices +-228.25 x +-129, vs 25c497585c9b8f56 / fs d62a3ec183b67ed4)
  placed behind the field at z -737.7 and scaled by the game to the field camera's width there (uniform scale, ubo 1
  of the vertex stage: sx 1.31493 at 4:3 vs 1.47254 at 16:9 = distance x aspect). In a taller view its height falls
  short: the top 36 of 288 rows stay the target's clear (black); the bottom's gap is under the ground. Found with
  LARECOMP_DEBUG_FRAME=690 + RECOMP_DUMP_TEX=690 (pass dumps) and a temporary full-ubo log. Desert shows it most (a
  bright sky). The castle (t2) had the same black strip: same vs, its own fragment program (62a7d1be44bfb0d7), so the
  hook matches the vertex program only (one such draw a frame in both), plus a check that the matrix scales x and y
  alike. Survey of all ten 3D World themes before / after (leftovers/sheet_3dworld_themes_43_touch.png): desert and
  castle fixed, underwater's thin seam line at the top gone, the rest unchanged. Before / after sheet:
  leftovers/sheet_3dworld_castle_desert_43.png. Pit / low-camera courses (tpit_3w, tpit_wu, 3wl, wul) unchanged
  (leftovers/sheet_bgquad_pits_lowcam_43.png): no gap at the bottom now that the background maps 1:1.
- (2) NSMBU castle band: CAUSE, the same kind of quad. Not a darkening: a seam at row 36 of 288, fixed on the screen
  (it stayed put when the background was moved). NSMBU draws its 3D background into the scene target (DTA[12]),
  copies it to DTA[3] (vs 8add), and the castle redraws that copy over the scene with the same 16:9 quad mesh
  (+-228.25 x +-129) and a model matrix in ubo 1 (vs 60032645f7288802 / fs c12b694655d11b65, scale 0.842 across):
  covering only the lower 7/8 and drawing the copy shifted / scaled there, so the top 36 rows showed the unshifted
  scene: the pillars and arches jumped at the line. Found by skipping programs (LARECOMP_SKIP_FSHASH=c12b.. removes
  the seam) after brightening the pass dumps. FIX: vs 6003.. added to widescreen_patch_ubo's list. NSMBU survey
  (leftovers/sheet_nsmbu_themes_43_touch.png): castle fixed, underwater's similar seam near the top gone, sky, ghost
  house, underground unchanged. (Decision, easy to undo: the background now maps 1:1 from its target in both styles;
  RECOMP_NATIVE_VIEW_NO_BG_QUAD=1 gives the old look.)
- (3) SMM2's own Endless results and a world clear with touch shown: NOT reached (time box spent on 1 and 2; same
  blockers as before: SMM2 rules need the server's runs entries and 5 deaths, a world clear needs a Super World or
  Story save).
  FIX: new renderer hook widescreen_patch_ubo (runtime/game_hooks.c weak false; renderer.m patches the ring copy,
  vulkan/exec.c asks with u NULL first, then patches a copy - Vulkan untested); native_view.c scales that quad's y
  column by (16/9) / (w/h) when > 1. Easy to undo: RECOMP_NATIVE_VIEW_NO_BG_QUAD=1 (tests) or drop the function.
  The background now maps 1:1 from its target (as the target's own pass shows); before, its top rows were cut.
## Round iris-toad (2026-12-18, worktree worktrees/iris-toad, branch fix/iris-toad from fc868162)
- (1) 100 Mario Toad / Peach ending, Wide view: NOT done (report only). It is not the game's scene: it is the
  mod's own SMM1 scene (mods/smm1/ending.c + rescue.c), drawn by the layout rasteriser into one fixed 1280 x 720
  RGBA overlay (flow.c W / H, worker double buffers) that runtime/ui/menu.mm game_overlay_draw fits into the window
  as 16:9 with black around it. So there is no game camera to widen ("16:9 no camera" is just SMM2's hidden frame).
  Filling it needs: flow.c images of a per-frame width (buffers at the widest size, the worker rastering at the
  job's width, lyt_raster's layout width 720 * A); rescue.c's VIEW_W / VIEW_H from the screen shape (camera clamp
  still inside x 0-1152, y 0-432: fine up to 21:9 / 4:3), every +-640 / 0..720 band, sky tile and the WU gradient
  rows rescaled (draw_sky2d, band, draw_sky_wu, the theme view), fade_quad and the balloon anchor; menu.mm placing
  it over the game's image (touch-control insets) rather than the whole window; the credits half stays 16:9.
  Estimate 2-3 h plus checks on 4 styles x sky kinds x 3 shapes; touches the overlay path every flow screen uses.
- (2) 21:9 iris near an area's edge: FIXED. Hooks at the fade's Out / In entry (mods/native_view.py
  0x192f1a0 / 0x192f5a0, sub sp; game library regenerated: GAMELIB_ID 608304bca44f2c4b). Logged the controller:
  the In position is (Mario - view centre) * 1280 / w in x, i.e. already over the whole wide image (21:9 pipe exit,
  view 0-504, Mario x 48 (player +0x230) -> -518.1), but the fade layout is boxed to the 16:9 middle, so it landed
  at x / fx. native_view_after now multiplies x by the shape (w/h over 16:9) when wider than 16:9; y untouched
  (dividing y by fy at 4:3 put the hole below the pipe: I1_pipe_m1_43_1; the game's y is already right there).
  A value the hook wrote isn't scaled again (f5a0 runs every frame of the In). Sheets ~/smm-work/iris-toad-shots/T/
  I0_* (before), I2_pipe_<style>_219_1 (after), I2_pipe_m1_43_1 (4:3 unchanged).
  Build note: generated/ copied from the main checkout (cp -Rp, gen stamp 5e1a...) + build/smm2/obj, touch -r
  runtime/cpu.h to main's so only main_681 recompiles; `make GAME=smm2 PY=../../../recomp/tools/venv/bin/python
  DATA=../../../recomp/private/smm2 gen` then `make -s GAME=smm2 -j6 all`.

## Next (coordinator's queue, older notes)
- (DONE, 33ec03fa) B (wipes as one item, score/time glyph origins never join a wipe, static panes keep last frame's anchor) is
  ready as ~/smm-work/native-title/states/B-wip4.patch (verified: 3D World pipe wipe 4:3 / Duo / 21:9 matches setting
  off, NSMBU + SMB1/SMB3/SMW at 4:3; shots ~/smm-work/native-title-shots/B/). Re-apply after the fade commit,
  re-run check, commit. Older:
- B work in progress saved as ~/smm-work/native-title/states/B-wip.patch (item clustering ui_item/ui_touch/ui_big,
  RECOMP_NATIVE_VIEW_RECTS logger); made before fix 5: re-apply by hand (ui_rect_note / hud_anchor changed).
- B: 3D World circle wipe (warp boxes; also pipes, doors, clear pipes) at 4:3 vs setting off, NSMBU as reference.
  Test courses: research/native-aspect/data/c_p_<style>.dat (mkcourse_nv.py, NORULER=1, 70 cols: side pipe at
  column 59 into the sub-area). Burst script ~/smm-work/native-title/burst.sh <tag> <course> <shape> <nv> <first>
  <step> <n>. Then sweep pipes / doors / clear pipes / death / goal / results, 5 styles x 4:3 / Duo / 21:9.
- C: 1-Up "cards" (HUD N_1UP_00, L_1UPL/C/R pieces, Move1UP at the goal) split while animating: hud_anchor decides
  per pane. Idea: decide per cluster of touching panes (last frame's rect registry), so an item moves as one.
  Reproduce in 100 Mario (~/smm-work/native-title/hundred.sh; server: core/target/release/mmk server --dir
  research/native-aspect/data/server --addr 127.0.0.1:8661) with 0 / 1 / several 1-Ups; check the hint dialog.

## Test tooling
- Exe-only build: `cd recomp && make -s GAME=smm2 GAMELIB_ID=5e1a7d805630ac7b -j6 build/smm2/smm2recomp` (game
  library copied into build/smm2; main's exe kept as build/smm2/smm2recomp-base for "before" shots).
- Scratch data root research/native-aspect/data (gitignored, never commit). Runners in ~/smm-work/native-title/
  (run.sh, matrix.sh, course.sh, burst.sh, hundred.sh). zsh: write `${f}:shot`, not `$f:shot`.
