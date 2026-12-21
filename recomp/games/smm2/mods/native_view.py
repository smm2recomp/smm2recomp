"""Native view: host hooks after single instructions of SMM2 v3.0.3 (merged into games/smm2/patches.py).

The native view (games/smm2/native_view.c) gives the 2D course camera the screen's shape by writing its view size at
run time. The 3D cameras (3D World's play field, and the 3D backgrounds of New Super Mario Bros. U and 3D World) don't
follow that size: their perspective's aspect is a constant 16:9 and their zoom is the view's width over 384. These
points let the host give them the view's shape. Each keeps the game's own instruction and then calls
native_view_after(c, address); with the native view off (or locked to 16:9) nothing changes.

Each point is checked against the instruction word it expects, so another build of the game fails loudly instead of
being hooked in the wrong place. Offsets are from the start of `main`.
"""

MAIN = 0x7000000000

# offset in main -> (expected instruction word, what the host does there while the native view is on)
HOOK_POINTS = {
    # The 3D camera update (main+0x132ee70): its zoom (the view rect's width over 384, times +0x478) is stored to
    # +0x468 (str s4: the play field's camera distance) and then +0x29c (the background's zoom). The host makes the
    # field's distance follow the view's height (times h / 216), so a taller view is seen from further away and a
    # wider one keeps its distance; the background keeps the game's zoom (its field of view is widened below).
    0x132ef3c: (0xBD046A64, '3D camera: the play field\'s zoom'),
    # The same update: the play field's perspective aspect (movk w8: 16 / 9, stored to +0x3b8, the projection at
    # +0x308). The host makes it the view's width over its height.
    0x132f414: (0x72A7FC68, '3D camera: the play field\'s aspect, 16:9'),
    # The same update: the 3D background's perspective aspect (movk w8: 16 / 9, stored to +0x110 of the background
    # layer's camera, the projection at +0x60). The host makes it the view's width over its height.
    0x132fee8: (0x72A7FC68, '3D camera: the background\'s aspect, 16:9'),
    # The same update: the background's vertical field of view, in radians (fmul s0, s0, s11: +0x14c of the layer's
    # camera, in degrees, times pi / 180), just before it is set on the projection. The host widens it so the
    # background is drawn at the 16:9 picture's scale and a taller view shows more of it: tan(fov / 2) * h / 216.
    0x132fec0: (0x1E2B0800, '3D camera: the background\'s field of view'),
    # The same update: the background layer's camera height follows the view rect's bottom (ldr s12, [x8, #0x10]: the
    # bottom, then plus the layer's anchor, times its parallax), so the 16:9 picture's bottom sits on the view's bottom.
    # With a taller view the widened field of view adds as much above as below, so the background was drawn half the
    # extra height too low (a black strip at the top of an area, NSMBU, 3D World). The host subtracts
    # (h - 216) * 0.7 (measured: no strip at the top, no gap at the bottom). Two copies of the code (the layer loop's two paths).
    0x132fddc: (0xBD40110C, '3D camera: the background\'s height (the view\'s bottom)'),
    0x133008c: (0xBD40110C, '3D camera: the background\'s height (the view\'s bottom), second path'),
    # The same update, the 2D styles' path (SMB1, SMB3, SMW: the background manager *(main+0x2a8d580), x22): its
    # camera's position, x = the view's centre (SMW: 192 + (centre - 192) / 2) and y = the view's centre plus the
    # vertical area's offset, stored to +0x190 / +0x194 (eye) and +0x19c / +0x1a0 (target). After the last store the
    # host can move them (Background fill: Zoomed).
    0x132fb54: (0xB901A6C8, '2D background: the camera\'s position'),
    # Its orthographic projection (+0x1b8): top, bottom, left, right loaded into s0..s3 from the play field's
    # (+0x178..+0x184, the view's half sizes) just before the call that sets it. The host can shrink it (Zoomed).
    0x132fc28: (0xBD418663, '2D background: the orthographic projection'),
    # Five more perspective cameras with a 16:9 aspect (movk w8, stored to +0xb8 of x19, then its dirty flag +0x10)
    # in main+0x1626xxx..0x162cxxx. The host gives them the view's shape too (see native_view.c for what they are).
    0x1626f30: (0x72A7FC68, 'perspective camera A: aspect 16:9'),
    0x1626fdc: (0x72A7FC68, 'perspective camera B: aspect 16:9'),
    0x162a4b4: (0x72A7FC68, 'perspective camera C: aspect 16:9'),
    0x162be0c: (0x72A7FC68, 'perspective camera D: aspect 16:9'),
    0x162c67c: (0x72A7FC68, 'perspective camera E: aspect 16:9'),
    # The screen fade's circle (layout Cmn_Fade_00): its Out (main+0x192f1a0) and In (main+0x192f5a0) set the hole's
    # pane N_Pos_00 to the fade controller's (x0) +0x294 / +0x2a0 (layout px). Hooked at their first instruction (sub
    # sp): the host moves the x to the wide view's own centre.
    0x192f1a0: (0xD10143FF, 'screen fade: the circle\'s Out position'),
    0x192f5a0: (0xD10183FF, 'screen fade: the circle\'s In position'),
}


def _hook(word):
    def patch(gen, addr):
        have = gen.words[(addr - gen.lo) // 4]
        if have != word:
            raise SystemExit(f'mods/native_view.py: {addr:#x} is {have:#010x}, not {word:#010x} (not v3.0.3?)')
        orig = ' '.join(gen.render_single(gen.lift(addr), addr, None, set()))
        return f'{orig} {{ extern void native_view_after(Cpu *, uint64_t); native_view_after(c, {addr:#x}ull); }}'
    return patch


PATCHES = {MAIN + off: _hook(word) for off, (word, _) in HOOK_POINTS.items()}
