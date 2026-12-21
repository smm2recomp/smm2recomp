# 100 Mario ending fills the screen in Wide view (resume note)

Branch feat/hundred-ending-wide (worktree worktrees/toad-ending, from origin/main = v0.8.1). Not merged, not pushed.

## How the ending is drawn
- 100 Mario's SMM1 screens are host-drawn: mods/smm1/flow.c builds a quad list per frame (select, map/card, game
  over, ending), a worker rasterises it (lyt_raster) into one RGBA image, and the renderers draw it over the game
  (runtime/ui/menu.mm game_overlay_draw, via game_overlay_image), fitted into the window by the image's own shape.
  Before: always 1280 x 720, so 16:9 with bars.
- The ending (mods/smm1/ending.c): the rescue scene (rescue.c: SMM1's models drawn in software through an
  orthographic camera, 384 x 216 course units = 1280 x 720 layout units, clamped to the stage x 0-1152, y 0-432),
  the Thank-you balloon (Play_EndingText_00), then the staff credits on black with SMM2 course cards, then the
  optional costume window.

## What changed (commit 241732ad + follow-ups)
- flow.c view_extent(): while the state is S_ENDING and native_view_screen_shape() > 0 (Wide view on, not a
  locked run; shape = window w/h, clamped 1:1 .. 32:9), the image is the window's shape at the same scale: wider =
  (720 * A) x 720, taller = 1280 x (1280 / A). Every other state: 1280 x 720 exactly as before. Buffers are
  calloc'd for the largest (2560 x 720 px; untouched pages stay unmapped). The front image carries its own size.
  The flow's veil uses the extent; the block wipe (Cmn_Fade_00) is scaled about the centre to cover it.
- ending.c ending_set_view(): passes the extent to the rescue, re-places the balloon, its fades cover the extent;
  credits and costume window: black_outside() masks everything outside SMM1's 1280 x 720 (the roll parks rows just
  above its frame - they showed at 4:3).
- rescue.c rescue_set_view(): camera view vw x vh = 384 x 216 scaled by the extent (so the stage shows more around
  the same picture; at the end the camera is on Mario at 384 either way, so the end composition is the same, more
  on the sides / above). SMB3/SMW sky texture spans the view; NSMBU gradient: SMM1's frame sits at the foot of a
  taller view, its top colour above; NSMBU theme pictures continue upwards mirrored (repeat showed a seam: water).
- native_view.c native_view_screen_shape() (strong; flow.c has a weak one reading RECOMP_HUNDRED_WIDE for
  tools/test_smm1ui).
- Vulkan: vk_imgui_texture_stream keeps the largest size asked for and returns the UV share (it leaked an image and
  a descriptor set from a 64-set pool per size change). Metal recreates the texture on a size change (as before).

## Tests
- Standalone (no game): `RECOMP_HUNDRED_WIDE=<shape> build/test_smm1ui --flow out_%04d.png ending:<d>:<n>:<style>[:<players>[:<theme>]] first last step`
  from a data folder (scratch: ~/smm-work/toad-ending/data). 16:9 (no env) output byte-identical to origin/main's
  tool for 156 ending frames (4 styles, themes, co-op); select / newgame / resume / afterclear / card / gameover with
  RECOMP_HUNDRED_WIDE=2.333 and 1.333: byte-identical to origin/main (the clear:last run differs only once the
  ending is up).
- In game: ~/smm-work/toad-ending/scripts/run.sh <tag> <WxH> <secs> RECOMP_NATIVE_VIEW=0/1
  RECOMP_HUNDRED_FLOW_TEST=ending:1:16:0@600 (shots: data/build/<tag>_hs/, the flow's own at walk / text / credits).

## Status (2026-12-21): done, waiting for review
- Built the game (`make -s -j10 DATA=../research/native-aspect/data all`; plain `make` only builds the gamelib-id
  stamp). In-game runs (run.sh, ending:1:16:0@600) at 960x720, 1680x720 and 1280x720 with RECOMP_NATIVE_VIEW=0/1:
  Wide view off = letter/pillarboxed 16:9 as before; on = the ending fills 4:3 and 21:9; 16:9 on and off give the
  same walk shot byte for byte.
- Found and fixed (a294ae5a): at 4:3 a black diagonal line crossed the SMB1 sky during the walk. SMB1's sky is
  triangles of the ground model over black; a pixel centre exactly on a shared 45-degree edge was dropped by both
  triangles (lyt_raster.c LQ_TRI). Triangles now also draw pixels on / 1e-4 outside their edges when the result is
  fully opaque (blended/translucent triangles keep the strict rule, e.g. NSMBU's lit pass). Old vs new
  test_smm1ui, 6 cases x 3 shapes x 60 frames: SMB3/SMW identical; SMB1 changes only pixels that were black cracks
  (4 at 16:9, 105 at 21:9, 2457 at 4:3); NSMBU 33-40 pixels off by <= 2 levels. Only rescue.c uses LQ_TRI, so
  the other 100 Mario screens are untouched.
- check.sh passed at a294ae5a. Shots: ~/.switchboard/share/hundred-ending-wide_{walk,thank-you,credits}.png.
- Next: owner review; merge to main is not this helper's call.
