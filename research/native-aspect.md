# RESUME NOTE (implementation, branch feat/native-aspect) - keep this block updated

- **Stage:** 1 DONE, 2 DONE (commits 06f07655 3D hooks, daee5fad locks per owner + scene-copy panes). Stage 3
  (effects and course types) next, then 4 (Course Maker), 5 (HUD corners, menus).
- **What stage 1 is:** `recomp/games/smm2/native_view.c` (H write on the game thread via `game_view_tick` from
  `runtime/hle/input.c`; scene/fairness locks; per-axis area clamp; the course camera's own view-size object kept in
  sync; ui2d boxing by vertex-shader hash), `runtime/nvn/output_scale.c` (`widescreen_shape` hook), `renderer.m` /
  `vulkan/exec.c` (`box_16_9`, `widescreen_box_draw`), `settings` (`native_view` ini key), Display tab toggle,
  touchpad overlay while native. Details in "Stage 1 implementation" below.
- **Key addresses (v3.0.3):** see "Stage 1 implementation". Stage 2 leads: field projection aspect store at
  main+0x132f414 (imm 1.7778 -> +0x3b8 of FUN_710132ee70's object, projection at +0x308; zoom +0x468 =
  (Vw/384)*(+0x478)); DV background projection aspect store at main+0x132fee8 (+0x138 of layer obj
  FUN_71008b02c0(10), projection at +0x88; fovy = +0x14c * fVar34). Other 1.7778 stores: 0x1626f30, 0x1626fdc,
  0x162a4b4, 0x162be0c, 0x162c67c (unidentified). Ghidra dumps in /tmp/na_gh/ (cam3d.c, asp.c).
- **How to test:** scratch data `research/native-aspect/data` (gitignored, NEVER commit; links to the shared extracted
  game, never the owner's). Build: `cd recomp && make -s GAME=smm2 GAMELIB_ID=66b5d1bbe46389a7 -j4
  build/smm2/smm2recomp` (exe only, matches the installed game library; stage 2 needs `make gen` + own library and
  the scratch `data/extracted/smm2game.dylib` link replaced by it). Runs: `scripts/matrix.sh`, `scripts/nv.sh`,
  `scripts/sq.sh` (shot sequences; `EXTRA` env adds args); courses `scripts/mkcourse_nv.py`. v0.8.0 reference exe
  `/tmp/smm2recomp-v080` (rebuild from fc27dac6 with the 66b5 id if gone); pixel compare `/tmp/na_tools/imgcmp`;
  GPU ms `/tmp/na_tools/perf.py`.
- **Stage 2 (done):** `recomp/games/smm2/mods/native_view.py` hooks in the 3D camera update main+0x132ee70: zoom
  store 0x132ef3c (field distance = the game's own zoom * h/216, and s4 normalised to the game's own zoom = V.w/H.w
  before it goes to +0x29c for the background), field aspect 0x132f414 (w/h; not hit in 3D World course play - its
  field still comes out right), background aspect 0x132fee8 (w/h), background fov 0x132fec0 (tan(fov/2) * h/216: the
  16:9 picture's scale, more shown). 5 other 16:9 perspective cameras (0x1626f30, 0x1626fdc, 0x162a4b4, 0x162be0c,
  0x162c67c; a class with a vtable, FUN_7101626d00 etc.) are hooked but only changed with RECOMP_NATIVE_VIEW_3D=1:
  never hit in course play, 100 Mario or Course World so far (watch for them in stage 3/4: editor, clear sequences).
  Setting off: the hooks do nothing (generated code runs the original instruction, then returns at once); base build
  without hooks (/tmp/na_base, id 961da227) vs ours: field and HUD identical, the backgrounds differ only by their
  own run-to-run animation (base vs base differs as much). Perf (GPU ms/frame, Duo / 21:9): 3D World 4.00 -> 4.56
  (+14%) / 4.14 -> 4.46 (+8%); NSMBU 2.32 -> 2.37 / 2.27 -> 2.36.
- **Locks per owner 2026-12-16** (see "Locks" below): everything but online multiplayer, recordings/replays/pad
  scripts and the benchmark. Tested: 100 Mario (Easy, autoplay) at 16:9 / Duo / 4:3 / 21:9 + setting off, SMM1
  screens (select, map, card) unchanged (pillarboxed 16:9, host-drawn); co-op (2 players, RECOMP_COOP_TEST=2) at
  21:9; Course World play of a server course at Duo. Found and fixed: a full-screen pane that draws the course itself
  (vs 0x7fa5a6247c63472d with fs 0xdc2faa3b45ad597b; course-in and multiplayer play) was being boxed (k_scene_fs).
- **Test server for 100 Mario / Course World:** `core/target/release/mmk` (main checkout's binary) `server --dir
  research/native-aspect/data/server --addr 127.0.0.1:8661` (300 courses copied from the shared server folder, no
  accounts), account in data/account.txt, `scripts/hundred.sh <tag> <WxH> [secs] [ENV...]`. Kill the server when done.
  zsh: write `${f}:shot` not `$f:shot` (`:s` is a modifier).
- **Build:** gen 40 s `cd recomp && make -s GAME=smm2 DATA=../research/native-aspect/data gen`; `make -s GAME=smm2
  DATA=../research/native-aspect/data -j6 all` (only changed chunks rebuild). tools/venv is a symlink to the main
  checkout's venv. The scratch `data/extracted/smm2game.dylib` link was removed (own lib is next to the exe).
- **Stage 3 progress (2026-12-17):** layouts are boxed by scaling their projection (rows 0/1 of the 4x4 at the
  start of vertex ubo 0, in the draw's own snapshot) and drawn with the whole target's viewport
  (`widescreen_box_ui`, mode 2), so circle/star wipes and panes wider than the screen reach into the rest of the image;
  a pane exactly the 1280x720 screen (rect from ubo +0x210 size/corner and the model-view at +0x40) is not boxed
  (death dimming, pause dimming fill the image); a whole-target scissor stays whole. The pause menu's frosted panel
  (copy program 0x33067840cc99b18a into a 753x1079 target) gets its UV scale (ubo u[24], u[25]) times the box factors
  (`widescreen_box_sample`): checked at Duo and 21:9, the panel shows what is behind it. Tests: title wipe and SMW
  pit death at 21:9, pause at Duo / 21:9. Debug: LARECOMP_TRACE_TARGETS=1 (also dumps vb0/ubo and the MSL to
  /tmp/na_msl_*), NV_DUMP=1 (boxed rects), RECOMP_NATIVE_VIEW_BOXMODE=1 (old viewport boxing).
  `research/native-aspect/scripts/nv.sh` only refuses when *our* exe runs (the owner's app may be open).
  Contact sheets: `/tmp/na_tools/sheet.sh out.png cols width imgs...` (ffmpeg; no PIL here).
- **Stage 3 (done, Mac):** also checked darkness/spotlight (SMB1, NSMBU), night, lava, water, autoscroll, SMB3
  vertical sub-area at Duo, 3D World at 21:9, Bowser (SMB1, NSMBU: wakes earlier, wider view), clear sequences. NSMBU
  and 3D World background camera height: hooks 0x132fddc / 0x133008c (ldr s12, the view's bottom) lowered by
  0.7 * (h - 216) (measured; e9abd0c2) - no black strip at the top, no gap over a pit.
- **Stage 4 (done, Mac, a8c19679):** the Course Maker (scene mode 0) and test play (mode 1 sub 5) are native; boot
  into the editor with RECOMP_BOOT_KIND=3 (boot.c accepts scene mode 1 for kind 3). Any draw with nn::ui2d's
  projection is boxed (palette icons); panes off the screen or barely past it (<160 px) stay clipped at the box.
  Touch (`runtime/hle/touch.c` to_game + `widescreen_touch_map`): over a layout pane (rect registry of this frame's
  boxed panes) a touch maps through the box; elsewhere through the whole image (a part placed at 21:9 lands under
  the finger; box mapping put it 1.9 tiles off); in the strips past the box a touch whose whole-image point is on a
  pane is dropped. Limitation: course parts in the strips in line with a pane can't be touched (use the pad cursor
  or scroll). Touch tests: LARECOMP_HOST_INPUT=frame:touch:x/y:frames (x, y = window fraction * 1280 / 720).
  Screens s4_* in ~/.switchboard/share/native-aspect. Not tested: map view, multi-select, real touch hardware.
- **Stage 5 (Mac, 56114c4d):** `hud_anchor` in native_view.c. Course play and test play (g_play), no menu up: a
  pane within 200 layout px of a screen edge that doesn't reach past the centre line moves with that edge (rows 0/1 of
  its projection: scale f plus (1 - f) * row 3). Glyph/digit draws (vs 0x7fa5a6247c63472d, projection and model-view
  in one) are placed by their origin (u[3]/u[15], u[7]/u[15]). Menu up (the frosted panel was drawn in the last 3
  frames): each pane goes to its side by its centre (|cx| > 64), narrow end caps follow the line they continue, panes
  as tall/wide as the screen fill the image (pause panel at Duo), the frosted copy's UV follows (offset, unscaled
  axis). Touches over moved panes follow them (registry keeps ax/ay; touch.c gets dx/dy back): test play's Make at
  21:9 and Start Over in the pause menu tested. RECOMP_NATIVE_VIEW_ANCHOR=0 turns it off (tests). The Course Maker
  stays boxed (its touch rules). Known: the host touch controls overlay can cover corner HUD items (a real device).
  A crash after a clear in Coursebot play from RECOMP_BOOT_COURSE happens with the setting off too (harness).
- **Final pass (2026-12-17, Mac, hidden windows):** matrix `fin_*` (SMB1, SMB3, SMW, NSMBU, 3D World x 16:9 / Duo
  / 4:3 / 21:9, start + walk): HUD at the corners, courses fill. SMB3's P meter fixed (a pane next to an anchored one
  in a row follows it). A dialog over a dimming (100 Mario's hint, seen split at 21:9) now stays in the box (panes
  after a screen-sized pane in a frame aren't moved) - the fix is NOT re-seen on the hint itself (autoplay didn't
  reach it again in 3 runs). 100 Mario at 21:9: lives/progress row at the corner, consistent with 16:9. Setting off
  vs v0.8.0 (/tmp/smm2recomp-v080 + /tmp/smm2game.dylib, `v08_*` vs `off_*`, NSMBU + SMB1 at 16:9/Duo/21:9): start
  shots identical for SMB1, the rest differ only by timing (timer tick, enemies, NSMBU background animation). Perf
  (GPU ms/frame): NSMBU 16:9 2.19, Duo 2.41, 21:9 2.41 (off 2.13-2.17, v0.8.0 2.20-2.23); 3D World Duo 4.60, 21:9
  4.57. check.sh passes. Co-op (RECOMP_COOP_TEST=2) didn't show player 2 in this run (stage 2 tested it).
- **Title fixes (2026-12-17, branch fix/native-title-controls; owner's iPad 2752x2064):** (1) the play menu's
  labels (Story Mode / Course World / Coursebot) drifted below their buttons: their text program, vs
  0xd761bddf3c7cd949 (fs abb3d2117aa82cfc, as the logo's glyphs), wasn't in `k_ui_vs`, so it drew over the whole
  image while the plates were boxed (offset grows with the distance from the centre line). Added. (2) The title
  course's HUD stayed in the box: `hud_anchor` only ran in course / test play. `title_hud_anchor`: on the title
  (mode 1 sub 6) only panes in a top corner (within 200 of a side and of the top) move to the image's top edge
  (and sides when wider than the box); logo, buttons, copyright, "Ver." stay. RECOMP_NATIVE_VIEW_ANCHOR=0 still
  turns it off. (3) Touch controls: never in the bars while the setting is on
  (`touchpad.mm` layout: `!g_settings.native_view`), so they don't jump between 16:9 screens and native ones.
  (4) Low-camera areas (boundary type 1) are no longer capped at 216 + 16 tall: the rows above are the area's own
  sky / background, so the SMW title and 100 Mario courses fill a 4:3 screen (384x288). Note: in direct-boot runs
  (RECOMP_BOOT_COURSE) the low flag is read from the title course's header, so it flips after the course loads.
  Title styles by seed: SMM2_SEED 1 SMB1, 5/7/11 SMB3, 9/10 SMW, 3/6/8 NSMBU, 4 3D World. Resume note and status:
  research/native-title-controls.md.
- **Left / needs a real device:** Vulkan path only syntax-checked; touch on real hardware (editor, pause, test
  play's Make); Duo display; the host touch controls overlay can cover corner HUD items (Make at 21:9).

# Stage 1 implementation (2026-12-16)

## How it works
- `game_view_tick()` (game thread, once per presented frame) decides on/off: the setting (`native_view` ini key, or
  `RECOMP_NATIVE_VIEW` env), not a locked run, and an allowed scene. Then the wanted view is w = max(384, 216*A),
  h = max(216, 384/A) for the window shape A, clamped per axis to the current area's size (a low-camera area counts
  as 216+16 tall). It writes H+0x70/+0x74 only when they hold the default or our last value, and keeps the course
  camera's own view-size object (`*(cam+0x1f8)` +0x18/+0x1c and +0x20/+0x24) in step: the camera copies H's size into
  it only at a reset (course start, area change), and a stale copy zooms the view (a vertical sub-area at 21:9 showed
  a 504-wide view squeezed into 384).
- The renderer reshapes the 1920x1080 targets to the view's shape (`widescreen_shape`), boxed into the window with bars
  on one axis only when the area is smaller than the screen.
- ui2d layout draws into the reshaped targets are boxed into a centred 16:9 box when their vertex shader is a known UI
  program (`k_ui_vs`: textured panes/text 0x67ef2df8d06d8ed7, logo 0x7fa5a6247c63472d, untextured panes
  0x339c0a26cf48a81c, masked panes 0xf1fcbd6b38454340). NOT 0xe9045d4ac3c81c25 (a full-scene copy).

## Locks (stays 16:9)
Owner, 2026-12-16: "let them have native whenever - its non competitive as its community servers". So every course
play is allowed: My Courses, Story, Super Worlds, Course World and downloaded courses (clears, records), clear checks
and uploads, Endless and 100 Mario (with the SMM1 screens), events, and local co-op on one screen. 16:9 stays only
where a different view breaks something technically. The evidence for all of them: what is active in a course follows
the view rect (stage-1 shots 03 / 14: Goombas 3-5 tiles outside the 16:9 view are drawn and walking), so the same
inputs give a different game at another view size.
- **Online multiplayer** (the course's play mode 2, or Network Play's sub-modes 0xc..0xe, 0x13): each device simulates
  the course; a device with a wider view would wake enemies the others don't, and the devices go out of step.
- **Play recordings, replays and pad scripts** (RECOMP_PLAY_RECORD, RECOMP_PAD_SCRIPT): an input recording replays
  the same game only at the view it was recorded in; kept 16:9 so every recording replays everywhere.
  (RECOMP_NATIVE_VIEW_TEST=1 lets a test's pad script keep the native view.)
- **The benchmark** (RECOMP_BENCH): its numbers are compared between machines, so the work per frame must match.
- **The Course Maker and the menus:** not done yet (stages 4 and 5), not a fairness lock.

## Decisions
- **Screen fit:** while the native view is showing, Fill/Zoom are ignored (the image already fills the window); bars
  remain only on the axis where the area is smaller than the screen. When the view is locked to 16:9, Screen fit works
  as before.
- **Touch controls in the bars:** while the native view is on there are no bars to use, so the controls overlay the
  game (as when the setting "in bars" is off).

## Tests (Mac, hidden windows, scratch data)
- Matrix: SMB1, SMB3, SMW, NSMBU courses and the title at 16:9 / Duo 1335x939 / 4:3 / 16:10 / 21:9 / 32:9. View
  sizes 384x216, 384x270, 384x288, 384x240, 504x216, 768x216. All native, nothing stretched in 2D.
- Area clamp: a 24-tile course and a vertical sub-area at 21:9 show exactly 24 tiles, pillarboxed. Horizontal and
  low sub-areas through a pipe: clamped vertically. The low-camera rule was confirmed on the title course only
  (direct-boot courses read the title course's header buffer; the camera reads the same buffer, so the clamp mirrors
  the game either way).
- Setting off: pixel-identical to v0.8.0 where frames are deterministic (SMB1 Duo); other diffs equal v0.8.0-vs-v0.8.0
  run noise (timer, animation). With the setting off nothing is written and the new renderer branch is unreachable.
- Performance (GPU ms/frame, hidden window, loaded machine about 35 fps): SMB1 2.76 -> 3.32 (Duo, +20%), 2.69 -> 3.36
  (21:9, +25%); NSMBU 2.17 -> 2.46 (Duo, +13%), 2.14 -> 2.45 (21:9, +14%); 16:9 unchanged (2.65 vs 2.63).

## Known defects after stage 1 (owners: later stages)
- NSMBU and 3D World 3D backgrounds stretched; 3D World field distorted (stage 2).
- HUD boxed in a centred 16:9 box, not at the real corners (stage 5).
- Pause menu at Duo: the right frosted panel shows a displaced scene copy (the game copies a scene region into a
  753x1079 texture with unboxed UVs), and the dim panels do not cover the bar areas above and below the box (stage 5).
- Only confirmable on devices: real Duo / iPad display, real touches, phone performance.

# A native non-16:9 view for SMM2 (iPhone Duo #151, ultrawide #123): findings 2026-12-16

Branch `research/native-aspect` (local only, not pushed). Throwaway experiment code is in
`recomp/games/smm2/na_exp.c`, a block marked "NA EXPERIMENT" in `recomp/runtime/nvn/renderer.m`, and a one-line change
in `recomp/games/smm2/mods/boot.c` that lets `RECOMP_BOOT_KIND=3` boot into the editor. Scripts are in
`research/native-aspect/scripts/`. Screenshots are in `~/.switchboard/share/native-aspect/`.
Addresses are SMM2 v3.0.3 offsets in `main` (`MAIN_ADDR`; Ghidra 0x71xxxxxxxx minus 0x7100000000).

## Short answer

It is feasible, and for gameplay it is much cheaper than the earlier "weeks of RE per screen" estimate. The course
camera does not hard-code its size: it reads it from a **runtime field**. If the runtime writes a new view size there
each frame, and turns on the renderer's existing "reshape" path (from LAS), SMB1, SMB3, SMW and NSMBU courses render
natively at 1.42 (iPhone Duo), 4:3 and 21:9. They show more of the course, and nothing is stretched. This needs **no
change to the game code, so no GAMELIB_ID change and no recompile for players**.

What is still missing is all in presentation:
- The HUD and every layout are drawn stretched unless they are boxed.
- 3D World's play field and the 3D backgrounds (NSMBU, 3D World) keep a 16:9 perspective, so they come out distorted.
- Areas narrower or shorter than the new view show past their edges.
- The Course Maker's UI and touch need real work.

## 1. Where 16:9 is fixed

| Layer | What | Evidence |
|---|---|---|
| Renderers (Metal, Vulkan) | `output_scale.c` fits a 1920x1080 image. The reshape path already exists (from LAS): render targets are allocated at `sx = h·shape, sy = h`, the composite fills the window, and 2D draws *into the swapchain image* go in a centred 16:9 box. Today it is off: `widescreen_allowed()` is a weak `false`. | read, and proved: `02_…reshape_only_stretched.png` |
| Game camera | Camera holder `H = *(main+0x2c55080)`: **+0x70 / +0x74 = view width / height (384 / 216)**. The view object `V = *(H+0x88)` holds the rect at +0x0c..+0x18. The course camera, its clamps, the play-field ortho projection, the editor camera, actor visibility (0x139f540) and tile drawing all follow H's size. H is re-created on each scene change, so the value has to be written every frame (or at scene start). | **proved**: writing 384x270, 384x288 or 504x216 there gives a correct native view (`03`, `06`, `13`, `14`) |
| `.rodata` constants | 384.0 at 0x2318acc (32 loads), 216.0 at 0x23190a4 (20), 192.0 at 0x23194ac (31), 108.0 at 0x2318a7c (9). Only H's initial value and some camera maths read them. Patching them alone changes nothing on screen (`02` vs the same run with 216 replaced by 270: identical). One of the 4 runs with this patch hung during the course load; the holder-only runs never hung. **Don't patch these.** Their other users (0xd97…, 0xdc4…, 0xf6d…, 0x1041…, 0x132…/0x1333… editor, 0x16c…) are not audited. | `research/native-aspect/xref_view.tsv` |
| Inline constants | The low-camera top limit `L.top = 216 (+o)` is `mov w8,#0x43580000` at 0x179d948. With a taller view the clamp still works out: the area clamp moves the view back to 0..270. | read, and course start proved |
| 3D World field, 3D backgrounds | A `sead::PerspectiveProjection` whose aspect is fixed at 16:9 (render-3d.md). With a taller H, the 3D World field draws a taller view squeezed into 16:9: Goombas come out about 1.2x too tall (`08a` / `08b`). The NSMBU and 3D World "DV" background cameras are stretched vertically too (`06`, `08`). Writing the one 1.7778 float found from H (H+0x20 → +0x250) had no effect; the projection objects are not found yet. | proved distorted; fix not found |
| Layouts (HUD, menus, editor UI, title, cards, fades) | nn::ui2d layouts on a 1280x720 screen, drawn into the same reshaped scene target before the final copy. That is why LAS's swapchain-only boxing doesn't catch them: they come out stretched (`03`, `10`). | proved |

## 2. Camera and gameplay

The earlier estimate's "fixed 24 x 13.5-tile view" is **corrected**: the view is a 384x216 *default* held in a
runtime field. Every camera stage (dead zone, followers, limits, area clamp) uses it, so the camera behaves correctly
at other sizes.

- **Course start, bottom and left edges:** **proved** at 270 tall and 504 wide. The view starts at the area's
  bottom-left, scrolls only once Mario passes the new centre, and never goes below the area bottom.
- **Top edge:** inferred, not run. The vertical follower clamps the centre to at least 108 and at most top − 108
  (216-based constants). The final area clamp keeps the rect inside, so expect at most a small hitch at the very top.
- **What shows beyond the normal view:** real course content (`03`: the 13.5-tile line, a ledge and a Goomba above it,
  all live). The view can only go past the area when the area is smaller than the view. Then it shows the background
  and empty space, and the ground stops abruptly (`15`, a 24-tile course at 21:9: the view rect is −60..444). This
  needs a runtime rule: per axis, view size = min(wanted, area size), and bars only on that axis. Affected areas:
  - vertical sub-areas, always exactly 24 tiles wide (a problem for ultrawide);
  - short horizontal sub-areas;
  - low-camera areas (boundary type 1: nothing is built above 13.5 tiles, so it shows empty sky only).
- **Spawning and activation:** these follow the view rect.
  - **Proved:** Goombas 3–5 tiles outside the normal 16:9 view are drawn and moving (`14`, `03`).
  - Inferred: enemies wake earlier and despawn later.
- **This changes play:**
  - Setups that depend on timing: kaizo, enemy waves.
  - Autoscroll: the screen edges that push the player move.
  - Vision: more foresight, especially vertically on 4:3 and the Duo.
  - Clear times and difficulty shift a little.
- **Online:** OpenCourse World records and clear-check uploads become non-comparable. 100 Mario and Endless runs are
  easier. **Network Play and local co-op must be 16:9 on every player**, because activation differences would desync
  peers (inferred).
- **Recordings and replays:** play recordings, `tools/play_replay.py` and the benchmark assume 16:9 and must force it.

## 3. HUD, menus, editor, title, effects

- **HUD:** boxing the two ui2d vertex programs into a centred 16:9 box works (`04`, `12`, `13`): correct proportions,
  but the HUD sits in the middle box, not at the real screen corners.
  - The experiment matched shaders by guest code address (stable across runs here, not robust). A real version
    should match them by a hash of the shader code.
  - Untextured layout panes use another program, and were left stretched in the experiment (the grey "Ver." box on
    the title).
  - A HUD at the true corners needs each layout's root pane size and anchors changed. Switch ultrawide mods do this
    with edited BFLYTs in the romfs; see TOTK-Ultrawide below. That is per layout.
- **Title:** the course behind it widens (`12`). The logo and "Press L+R" are fine when boxed.
- **Course Maker:**
  - The editor camera follows H and shows more course (`10`).
  - The palettes and buttons are stretched unless boxed.
  - Boxed UI conflicts with touch. Inferred from title-scene.md: the game converts touches in 1280x720 space to world
    coordinates through the view rect. World taps want the touch mapped over the whole window; UI hits want it mapped
    into the box.
  - Editor zoom-out, scrolling bounds and multi-select: not tested.
- **Full-screen effects:** not tested here. Fades and wipes are layouts, so they would be boxed or stretched.
  Darkness / spotlight, water and lava surfaces, night filters and the 3D World blur use camera-sized quads or
  screen-space maths. Expect some at 16:9 size (needing `widescreen_effect_stretch`-style fixes, as LAS has) and
  some correct.

## 4. Touch, performance, GAMELIB_ID

- **Touch:** with reshape on, `input_set_game_rect` gets the whole window, which matches a stretched UI. A boxed UI
  needs its own mapping, and the editor needs both (above).
- **Performance**, M-series Mac, hidden 1335x939 window, a loaded machine:
  - GPU time per 2 s: SMB1 about 190 → 260 ms (+37%), NSMBU 160 → 195 (+20%), 3D World 315 → 370 (+18%). The frame
    rate was the same (about 35 fps, limited by the load).
  - Pixels: the Duo renders 2670x1878 instead of 2670x1502 (+25%); 4:3 +33%; 21:9 +31%.
  - Active objects rise by roughly the area ratio.
  - On iPad and iPhone, expect Dynamic resolution to step down more often.
- **GAMELIB_ID:**
  - The proved path (a holder write from host code plus renderer changes) does **not** change it.
  - Fixing the 3D perspective, or anchoring layouts by hooking game code, would add hook points to
    `games/smm2/mods/*.py`, which changes it (a 10–20 minute first-launch rebuild). Batch those with a release that
    changes it anyway.
- **Vulkan:** `device.c` and `exec.c` carry the same reshape code; the HUD boxing would have to be ported there too.

## 5. #123 and other mods

- **#123** (32:9): asks that "Aspect ratio: Unlocked" fill the screen. That LAS setting never worked in SMM2 and was
  removed in v0.7.20.
- **Other mods:** no SMM2 widescreen or ultrawide mod was found on GameBanana or in the yuzu/Ryujinx mod lists.
- **TOTK-Ultrawide** (https://github.com/Fruithapje21/TOTK-Ultrawide) is a typical Switch ultrawide mod: exefs
  patches for the camera aspect plus generated romfs layout edits, per aspect ratio. Emulator "21:9" mods for other
  games do the same, with the emulator set to stretch. That is the same split as here (camera size + layouts); we can
  do the camera part at runtime.

## Options (cheapest to fullest)

Estimates are for an AI agent like me working on this repo. They rest on this session: the runtime-only gameplay view
worked after about 3 hours of reading and experiments. Earlier sessions took about a day per new RE subsystem (camera,
quick-retry).

1. **Native view in course play only** (and the title). The editor and menus stay 16:9 Fit; render targets reshape
   per scene (a short hitch at the switch).
   - Contents:
     - holder write;
     - reshape on in play;
     - HUD boxed by shader hash;
     - per-axis clamp to the area size;
     - forced 16:9 in Network Play, co-op, recordings and replays (and maybe in Endless, 100 Mario and uploads);
     - a setting, off by default;
     - Metal and Vulkan.
   - Size: **3–5 agent-days** for 2D styles. Add **2–4 days** to find and fix the 3D World and DV background
     perspectives (likely a GAMELIB_ID change). Add **1–2 days** for the effects pass (darkness, water, night,
     wipes) across 5 styles, about 10 themes and 3 aspects.
2. **+ Course Maker:** boxed UI, a split touch mapping, editor bounds, zoom-out and multi-select. **+5–10 days**, risky
   (touch).
3. **Everything at the true screen edges:**
   - every layout re-anchored (romfs BFLYT edits or hooks);
   - course cards, Course World, Story mode, results, wipes;
   - touch areas per screen.
   - Size: **4–8+ agent-weeks**, plus a large test matrix.

## Risks

- **Gameplay and fairness:** online records, uploads, 100 Mario and Endless, and Network Play desync. Keep it off, or
  force 16:9, there.
- **Unaudited users of the 384/216 assumption:** effects, sounds and particles culled at the old size; pop-in at the
  new edges.
- **Presentation:** 3D World and the 3D backgrounds are distorted until their projections are found. The HUD sits
  boxed in the middle. Areas smaller than the view need bars on one axis.
- **Shader matching** by hash may miss variants: UI pieces left stretched.
- **Performance** on phones (+25–33% pixels).
- **The one hang** came with the `.rodata` constant patch (cause unknown). The proved approach doesn't patch them.

## Recommendation

Do option 1 for 2D styles first, behind an off-by-default setting:
- with the clamp to the area size;
- with HUD boxing;
- off in online and replay paths.
It is runtime-only (no GAMELIB_ID change), and it gives the Duo, iPad 4:3 and ultrawide players a real "more course"
view while playing. Then find the 3D perspective objects (3D World field, DV backgrounds) and batch that hook with the
next GAMELIB_ID-changing release. Leave the editor (option 2) until option 1 has been on players' screens. Option 3 is
not worth it for now.

## Proved vs guessed

**Proved (screenshots in `~/.switchboard/share/native-aspect/`):**
- `01` / `05` / `07` / `09` / `11`: today, Fit at 1335x939.
- `02`: reshape alone stretches the image.
- `03` / `04`: the H write gives a native 384x270 SMB1 view, with the HUD stretched (`03`) and boxed (`04`).
- `06` / `13`: NSMBU at 270 and at 4:3 (288): the field is right, the background is stretched.
- `08`, `08a`, `08b`: 3D World is distorted.
- `10`: the editor shows more course; its UI is stretched.
- `12`: the title.
- `14`: 21:9 (504 wide).
- `15`: a narrow area at 21:9 shows past its edges.
- The performance numbers above.
- The `.rodata` constants alone do nothing.

**Guessed (inferred, not run):**
- the top-edge clamp behaviour;
- full-screen effects;
- editor touch and world mapping;
- autoscroll, vertical areas, multiplayer and desync;
- where the 3D perspective objects are;
- the HUD at real edges via BFLYT anchors.
