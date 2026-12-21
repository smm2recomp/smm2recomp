"""SMM1 extras: host hooks after single instructions of SMM2 v3.0.3 (merged into games/smm2/patches.py).

Each entry keeps the game's own instruction and then calls smm1_extras_after(c, address)
(games/smm2/mods/smm1_extras.c), which changes something only while that feature's setting is on. With every setting
off the instruction behaves exactly as before.

Each point is checked against the instruction word it expects, so another build of the game fails loudly instead of
being hooked in the wrong place. Offsets are from the start of `main` (the recomp loads it at 0x7000000000; the
generator rebases them when the guest window moves).
"""

MAIN = 0x7000000000

# offset in main -> (expected instruction word, what the host does there when the setting is on)
HOOK_POINTS = {
    # Mid-air shell jumps (SMM1): the player-on-enemy stomp test. For an ordinary-size target while the player is
    # falling, SMM2 narrows the window by 3 px and widens it by the player's fall this frame (cmp w11, #1 / b.ne:
    # "falling?" before that step); SMM1 has a flat window. On a shell the host makes the compare say "not falling"
    # for that step only, so the SMM1 window applies.
    0x1267ce8: (0x7100057F, 'shell jumps: stomp window, SMM2-only step'),
    # Mid-air shell jumps (SMM1): enemy contact, a kick the shell accepted without writing the kicker's no-hit window
    # (the mid-air wall-assist kick): SMM2 fills it with 16 frames (mov w9, #0x10); SMM1 leaves it empty, so the
    # contact epilogue's 5 frames apply. On a shell the host makes the value 0.
    0x1202c88: (0x321C03E9, 'shell jumps: kick no-hit window 16'),
    # Overlapping pipes (SMM1): the course check's rule for a pipe against another part (the placement analyzer; the
    # course loader rejects a course whose pipes overlap and plays a blank one instead): bl to the "is the other part
    # solid" test, which counts pipes. For a pipe against a pipe the host answers "no".
    0xfe827c: (0x94000085, 'pipes: overlap rule, other part solid?'),
    # Overlapping pipes (SMM1): the area's tile builder after it has made the BgUnitGroups and before it sorts them by
    # z (ldrsw x8, [x21]: the area). SMM1 gives each pipe its own z by its place in the object list (later = in
    # front); SMM2 puts a shorter pipe in front of a longer one. The host gives each pipe group SMM1's order.
    0xdbafd0: (0xB98002A8, 'pipes: tile builder, before the z sort'),
    # Overlapping pipes (SMM1): the entrance search's half box width (ldr s8: 7.85). SMM1's boxes are 16 px wide; the
    # host makes it 8.
    # Overlapping pipes, the Course Maker's edit view (its own setting): a part's group gets the part's z (str w10,
    # [x8, #0x74] in main+0xf76f20, run when a part is placed, moved or loaded, in play and the editor). The edit view
    # never runs the builder above and draws the groups at these z, so SMM2's pipe order (a shorter pipe in front)
    # shows there; with the setting on, the host gives the area's pipes SMM1's order again.
    0xf76f78: (0xB900750A, 'pipes: a part group z (the edit view)'),
    0xe62c40: (0xBD444908, 'pipes: entrance search, box half width'),
    # Overlapping pipes (SMM1): the entrance search's mouth cast (bl: two short lines at the mouth; SMM1 has none).
    # For a pipe whose mouth tiles another pipe covers, the host makes it say "clear".
    0xe6305c: (0x97FC8169, 'pipes: entrance search, mouth cast'),
    # Overlapping pipes (SMM1): the player's pipe checks read the code of the wall touched on each side (ldrh w8,
    # [x19, x8]: +0x22dc left, +0x22d8 right) and try a sideways pipe only for a mouth's code 0x116. A sideways pipe
    # hidden inside another pipe has the other pipe's wall (0x16) over its mouth; for a pipe wall two pipes cover at
    # the probe point the host gives 0x116, and the entrance search decides (SMM1 searches at any wall pushed).
    0x15e7b6c: (0x78686A68, 'pipes: side entry, left wall code (hold count)'),
    0x15e7b7c: (0x78686A68, 'pipes: side entry, right wall code (hold count)'),
    0x15e7bfc: (0x78686A68, 'pipes: side entry, right wall code'),
    0x15e7d70: (0x78686A68, 'pipes: side entry, left wall code'),
    # Fire Flower wall climb (SMM1): the Fire state's exec, past the throw (animation frame 10), stays in Fire while an
    # air twirl runs (player +0x488 bit 2, or +0x283c twirl frames): no wall action there, so no regrab mid-twirl. SMM1
    # goes to Fall regardless. The host makes both tests read "no twirl" (ldrb w8, [x19, #0x488] / ldr w8, [x19,
    # #0x283c]), so cbz goes on to Fall (main+0x15c1c40).
    0x15c1da8: (0x39522268, 'fire climb: twirl flag'),
    0x15c1db0: (0xB9683E68, 'fire climb: twirl frames'),
}


def _hook(word):
    def patch(gen, addr):
        have = gen.words[(addr - gen.lo) // 4]
        if have != word:
            raise SystemExit(f'mods/smm1_extras.py: {addr:#x} is {have:#010x}, not {word:#010x} (not v3.0.3?)')
        ins = gen.lift(addr)
        if ins.kind == 'bl':  # (a call: through the dispatcher, so the host runs after it returns)
            orig = f'c->x[30] = {addr + 4:#x}ull; c->pc = {ins.target:#x}ull; rt_dispatch(c);'
        else:
            orig = ' '.join(gen.render_single(ins, addr, None, set()))
        return f'{orig} {{ extern void smm1_extras_after(Cpu *, uint64_t); smm1_extras_after(c, {addr:#x}ull); }}'
    return patch


PATCHES = {MAIN + off: _hook(word) for off, (word, _) in HOOK_POINTS.items()}
