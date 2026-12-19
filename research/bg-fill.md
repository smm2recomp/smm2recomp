# Wide view: filling the background's extra rows (scratch/bg-fill, 2026-12-18) - comparison only

Owner (iPad build 630, 4:3): "an underground level and the background repeats top and bottom in native view".
Test-only mock-ups on scratch/bg-fill; nothing here goes into a build.

## Cause
- The 2D styles (SMB1, SMB3, SMW) draw their background as flat art made for the Switch's 216-row view. At 4:3
  the view is 384x288, so 72 more rows show; the art is drawn wrapped, so those rows show its other end again (the
  top band shows the art's bottom: SMW underground's stalagmite bottoms above its stalactites).
- Where: with the camera at the area's bottom (standing on the ground) the whole 72 rows are at the top; at the
  area's top they are at the bottom; in between 36 + 36. (The owner saw both.)
- The low-camera fade (native_view.c widescreen_band_fade, g_band) only runs in a low-camera area: area header
  boundary type != 0 (horizontal) and a view taller than 232. A normal, full-height underground area is not one,
  so g_band stays 0 and the repeat shows.
- NSMBU and 3D World backgrounds are 3D (the perspective camera main+0x132ee70; native_view_after widens its field
  of view by h / 216): they show more real scenery, no repeat. 3D World desert shows a black strip at the image's
  top instead (the background camera's height factor at 0x132fddc, -0.7, isn't enough there): separate bug.

Survey (4:3, standing on the ground, ~/smm-work/bg-fill/shots/a_*):
- SMW: clearly visible in underground, castle, ghost house, forest, underwater (rock strips / seaweed cut at the
  top); hardly in ground, sky, airship, snow, desert (sky colour or clouds up there).
- SMB1 / SMB3: mostly a flat colour or a uniform pattern up there (SMB1 forest canopy, SMB3 dots), so the repeat is
  invisible or harmless. SMB1 / SMB3 underground: black / dot pattern, nothing to see.
- NSMBU, 3D World: none (3D). Night versions: same as day.

## Mock-ups (RECOMP_BG_FILL=...)
- native_view.c: each tick, the Switch's 216-row window inside the view (bottom-clamped / top-clamped / centred, as
  our camera is), as shares of the image (g_fill_t, g_fill_b); widescreen_bg_fill() hands them to the renderer once
  a frame. fade forces the existing low-camera fade on with the top band; scale3d skips the 3D background's field
  of view widening and height shift (NSMBU, 3D World).
- renderer.m (Metal only): at the end of the frame's first pass into a reshaped target (the 2D styles' background
  pass), the target is copied and redrawn with a full-screen shader: scale (the window's rows stretched to the full
  height, same factor across, centred: crops the sides), mirror, blur (mirror + blur and darken growing outward),
  tint (mirror fading into the average colour of the art's edge rows), stretch (the edge strip as tall as the band
  stretched x2 over band + strip).
- Limits of the mock-up: the window is computed, not read from the art (where the art reaches further than the
  Switch's window, good art is replaced); a background layer drawn in a later pass is not touched (NSMBU's middle
  layers); 3D World draws background and course in one pass, so the post-pass can't be used there (scale3d only).

Shots: ~/smm-work/bg-fill/shot.sh <tag> <course> [ENV=..] (1376x1032, Wide view on, touch shown, muted, hidden;
700 standing, 960 after walking right). Courses: research/native-aspect/scripts/mkcourse_nv.py <style> <out> 120 0
normal <theme> (NORULER=1, NIGHT=1). Sheets: ~/.switchboard/share/bg-fill/.

## Findings from the shots
- The existing fade is drawn over the finished scene (under the HUD), so in a normal area it also darkens course
  blocks, coins and Mario in the band (SMB1 underground running: the top block row disappears). Forcing it on for
  normal areas is not an option as it stands.
- NSMBU: the 2D post-pass mirror/blur/etc. only replaces real 3D scenery (no repeat to hide); scale3d works (a
  narrower 3D view, crops the sides).
- 3D World: scale3d works; post-pass variants not possible (background and course in one pass).

## Recommendation (effort, risk)
- Zoomed background: best looking (no seam, art stays art). Do it per layer, not as a post-pass: scale each 2D
  background layer's draw (vertex / UV transform for the background pass's programs) by h / 216 around the
  camera, and keep the 3D backgrounds at the Switch's field of view (the scale3d hook, already there).
  ~1-2 days. Risks: parallax drift (the layer's scroll speed relative to the course changes by the zoom factor unless
  the offset is scaled too), the crop hides the art's sides (fine for tiled art), pixel art at a non-integer scale
  (x1.33: uneven pixels, use nearest + note), 3D World's background geometry is in the course pass (only the camera
  route works there).
- Mirrored: cheap (one extra full-screen pass, ~0.5 day for 2D) but a visible seam and upside-down art for anything
  with a direction (stalactites, windows, trees). OK for abstract art only.
- Blurred + darkened mirror: best of the cheap ones; reads as "out of focus", hides the seam. ~1 day; 7x7-13x13
  taps over a 25% band of a 2732x2048 image: measure on the iPad (a two-pass separable blur at half resolution keeps
  it ~1 ms).
- Fade to theme colour: soft and safe, looks like a vignette; good for sky themes, dull in detailed ones. ~0.5 day.
- Stretched end rows: smeared art; poor for pixel art, fine for clouds/sky. Not recommended.
- Fade to black: keep for low-camera areas only; as a general fill it darkens the course.
- All post-pass variants need: the real art edge (read from the background layer's draw rather than computed from
  the Switch's window), animated / moving backgrounds (autoscroll, SMW castle lava light) are fine since the pass
  runs each frame, a later-drawn background layer (NSMBU middle layers, SMW extra layers) is missed, Vulkan port of
  the shader.

## The setting (feat/bg-fill-setting, from integration/ipad-test-7, 2026-12-18)
Screen & Sound > Background fill (shown only while Wide view is on): Repeat (default) / Zoomed / Mirrored; ini
bg_fill = repeat|zoom|mirror; RECOMP_BG_FILL=<same> overrides it (tests). Read each frame: a change in the menu
applies at once (checked: Repeat -> Zoomed -> Mirrored from the menu mid-course, sw_* shots).
- Applies only in course play (and test play) with the course style M1 / M3 / MW (header +0xf1, 0x10 into the
  course copy), never in a low-camera area (its fade stays), never on the title. NSMBU and 3D World: untouched
  (their 3D backgrounds don't repeat). Metal only; Vulkan never asks (widescreen_bg_fill isn't called there) =
  Repeat.
- Renderer: the background pass's rows are copied when it ends (only the rows the redraw reads) and drawn back as the
  first draw of the next pass into the same target, so it costs no extra load / store of the 2688x1944 target (as a
  pass of its own it cost ~1 ms). Frame GPU time at 2752x2064 (SMW underground, walking): Repeat 14.9, Zoomed 14.2,
  Mirrored 14.9 ms (within the run-to-run noise).
- Blurred mirror: left out. A 5 x 5 bilinear-tap blur cost ~0.5 ms more and turned the art's small sprites
  (SMW cave sparkles) into dotted grids; a clean blur needs a separable two-pass blur (two more passes and code).

### Zoomed: what's rough
- Scrolling speed: the background is scaled after it's drawn, so its motion is scaled too: it scrolls x1.33 (at
  4:3) faster against the course than on the Switch (parallax looks stronger). Not cheap to fix as a post-pass (only
  12.5% margin each side to shift into); the real fix scales each background layer's tile size but not its scroll
  offset, in the game's background drawing (RE needed).
- Cropped sides: 12.5% of the background's width each side at 4:3 (the art tiles sideways, so nothing important).
- Pixel evenness: the image is scaled by 1.33 with nearest sampling after the game's own upscale (one game pixel
  ~7 screen pixels at 2752 wide), so pixel widths vary by one screen pixel (7 or 8); hard to see on the iPad.
  (Fixed on feat/zoomed-fill, below.)
- The window is worked out from the Switch's view (bottom / top / centred), not read from the art: art that reaches
  past the Switch's window is cut (zoomed) or replaced (mirrored) all the same.

## Top of low areas (feat/low-area-fill, from integration/ipad-test-9, 2026-12-19)
Screen & Sound > Top of low areas (shown while Wide view is on): Show background (default since 2026-12-19, the owner's pick after build 645) / Fade to black; ini
low_area = fade|show; RECOMP_LOW_AREA=<same> overrides (tests). Read each frame (checked: Fade -> Show + Mirrored
from the menu on the SMW forest title, switch_on_title.png).
- Show background: a low-camera area's band (above the area's bottom + 232) isn't faded; for M1 / M3 / MW its rows
  are filled as Background fill says, from the line (window = line .. image bottom): Repeat = the game's drawing,
  Zoomed = the rows below the line stretched to the full height (x1.24 at 4:3), Mirrored = mirrored at the line.
  NSMBU and 3D World: no fade, the game's own 3D background (fills don't apply; 3D World draws background and course
  in one pass). Only where the renderer can fill (renderer_bg_fill_supported: Metal; a weak false elsewhere, so
  Vulkan keeps the fade).
- Background fill now also applies on the title screen (normal areas too), not only in course play.
- Shots (4:3, touch shown): SMW forest title SMM2_SEED=9, NSMBU underwater title SMM2_SEED=18, 3D World low course
  (mkcourse_nv.py 3W .. 120 1), SMW low forest course (MW .. 120 1 normal 9); sheets ~/.switchboard/share/bg-fill/low-area/.
- Seen: Show + Repeat on SMW shows the art's other end (a canopy lobe hanging at the top of the forest title);
  Zoomed / Mirrored hide it. No course tiles or objects in the band (none are built above the line). The HUD stays
  readable over the art (outlined text). NSMBU underwater: coral of the middle layers shows above the ceiling,
  looks like scenery. 3D World: sky and scenery, fine. The SMB3 desert title (SMM2_SEED=5) logs "low camera" on its
  first frame, then not (area_size's low flips): it gets the normal-area fill, not the low-area one.

## Zoomed: even pixels, the default (feat/zoomed-fill, from integration/ipad-test-11 = 7362ed32, 2026-12-19)
Owner picked Zoomed; it is now the default (settings.c initializer + parse fallback BGFILL_ZOOM, menu default, hint,
test_settings_ini: no bg_fill = zoom, a saved repeat / mirror is written back). With Top of low areas on Show
background the band is Zoomed too.
- The game's targets: output_scale.c rounds the render scale down to a multiple of 0.2 on each axis, so a reshaped
  target's pixels per world unit (= per art pixel: flat art is 1 unit per pixel) are whole or near it and not always
  square: 1376x1032 window -> 1152x864 target, 3 x 3 per unit (384x288 view); the Duo's 1335x939 -> 1152x864 for a
  384x270 view, 3 x 3.2; a 2752x2064 window (the iPad 13"'s size) -> 2688x1944, 7 x 6.75. The window is then filled from the target
  with a linear stretch (1.19x at 1376x1032), so "screen pixel" evenness is the target's; the course's own tiles are
  no more even than that.
- Zoomed now reads the view (H+0x88: left, bottom, right, top) with the window and picks whole target pixels per art
  pixel: down, the fewest that fill the height with the Switch's window (ceil(ppu_y / window share)); across, the
  nearest to the same scale. Each pixel reads its art pixel's centre (world position snapped to .5): every art pixel
  is n x n (4 x 4 at 1152x864 4:3, 5 x 5 at 1536x1080 Duo shape, 9 x 9 on the iPad), where the old 4/3 nearest
  scale gave 3/4/5 runs that shifted as the camera moved (measured: runs.py / even.py on window-sized targets).
- Side crop: (1 - ppu_x / n_x) / 2 = 12.5% at 4:3 on the Mac, 11.1% at 2752x2064 (7 -> 9), 12.5% at the Duo's
  shape (3 -> 4 across; down 3.2 -> 4 = 1.25, so the art is ~7% wider than tall there - a whole 3.75 isn't possible).
- Scrolling speed: unchanged (x n / ppu against the course, 1.33 at 4:3). The per-layer fix is more than half a day
  of RE (each theme's background programs; per-draw view-projection patch through widescreen_patch_ubo), reported
  2026-12-19 with options; the post-pass stays until the owner picks.
- 21:9: the view is 504x216 there, no extra rows, no fill.
- Checks: SMB1 / SMB3 / SMW x underground, castle, ghost house, forest, underwater; stair courses (STAIRS=1 in a
  copy of mkcourse_nv.py: steps every 2 columns, 14 high) walked with B jumps so the camera scrolls both ways;
  4:3 1376x1032 touch shown, Duo 1335x939, 21:9 1680x720; sheets ~/.switchboard/share/bg-fill/zoomed/.
