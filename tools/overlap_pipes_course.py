"""Test courses for the SMM1 extra "Overlapping pipes (SMM1)" (recomp/docs/mods.md, "SMM1 extras", issue #156).

Builds our own small SMB1-style course with pipes that overlap (one layout per --layout) and installs it as all ten
title courses of a mod folder, so the game plays it on its title screen straight away (RECOMP_MOD_DIR), with the
scripted input this file also writes. Nothing of the game goes into the course: it is made from scratch here; only the
title-course archives' wrapping is copied from the player's own RomFS, and the course is encrypted with the key table
found in the player's own executable. The output is private (never commit it).

    python -I tools/overlap_pipes_course.py --romfs recomp/private/smm2/extracted/romfs \\
        --elf <main.elf> | --table <course_table.bin>  --layout <name>  --out <mod folder>

Tiles of 16 px, y up; flat ground 5 tiles high from column 7; Mario starts at the left. In every layout pipe A is a
warp pipe (warp id 1, to the sub area's pipe 1) and pipe B an ordinary pipe; "A first" means A comes first in the
course's object list (placed earlier: SMM1 draws the later one in front).

  side      A up, 2 high, columns 20-21; B up, 4 high, columns 21-22; A first. A's left half shows; Mario jumps onto it,
            pushes against B and presses Down (SMM1's hidden pipe: A drawn behind B, and A can be entered).
  side-b    the same with B first (A drawn in front).
  plain     A alone (a control: an ordinary warp pipe, entered the same way).
  same      A and B the same pipe (up, 3 high, columns 20-21), A first: A wholly hidden behind B; Down on top.
  wall      B up, 4 high, columns 22-23; A faces left, 2 long, its mouth in B's left column at Mario's height
            (rows 5-6), A first: A hidden inside B; Mario walks into B's side and holds Right.
  wall-plain  A of "wall" alone (a control: a sideways warp pipe in plain sight, entered the same way).
  wall-r    B up, 3 high, columns 22-23; A faces right, 2 long, its mouth in B's right column at Mario's height, A
            first; Mario walks into B, jumps over it, walks back and holds Left.
  down      A down, 2 long, columns 20-21, its mouth at row 8; B down, 4 long, columns 21-22, the same mouth row; A
            first (A's left half shows, B drawn in front); Mario stands under A's left half and jumps holding Up.
  down-b    the same with B first (A drawn in front).
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import oead  # noqa: E402

from smmfmt.smm2 import course, crypto  # noqa: E402
from smmfmt.smm2.keyfind import find_table  # noqa: E402

COLUMNS = 60
GROUND = 5
RIGHT, LEFT, UP, DOWN = 0, 1, 2, 3

# one line per player update (RECOMP_PAD_SCRIPT): wait, walk right, jump onto A, keep pushing right, Down
PADS = {
    "side": "60 -\n160 RIGHT\n4 RIGHT A\n16 RIGHT\n30 -\n90 DOWN\n240 -\n",
    "same": "60 -\n132 RIGHT\n24 RIGHT A\n40 -\n90 DOWN\n240 -\n",
    "wall": "60 -\n300 RIGHT\n240 -\n",
}
PADS["wall-r"] = "60 -\n200 RIGHT\n30 RIGHT A\n50 RIGHT\n30 -\n300 LEFT\n240 -\n"
PADS["down"] = "60 -\n172 RIGHT\n40 -\n30 UP A\n60 UP\n240 -\n"
PADS["side-b"] = PADS["plain"] = PADS["side"]
PADS["wall-plain"] = PADS["wall"]
PADS["down-b"] = PADS["down"]


def pipe(col: int, row: int, length: int, d: int, warp: int, link: int) -> course.CourseObject:
    """A pipe whose base tile is (col, row): bottom-left for up, bottom-right for left (docs/formats/smm2-course.md)."""
    o = course.CourseObject()
    o.x, o.y = col * 160 + 80, row * 160 + 80
    o.width, o.height = 2, length
    o.flags = 0x06000000 | (d << 5) | (warp << 20)
    o.child_flags, o.extended_data = 0x06000040, 0
    o.id, o.child_id, o.link_id, o.sound_effect_id = 9, -1, link, -1
    return o


def ground(area, x0: int, x1: int) -> None:
    g = {(x, y) for x in range(x0, x1) for y in range(GROUND)}

    def tile_id(x: int, y: int) -> int:  # the SMB1 ground ids (top / sides / fill), from the neighbours
        up, left, right = (x, y + 1) in g, (x - 1, y) in g, (x + 1, y) in g
        if not up:
            return 59 if left and right else 58 if right else 60 if left else 29
        return 62 if left and right else 61 if right else 63 if left else 29

    for x, y in sorted(g):
        t = course.GroundTile()
        t.x, t.y, t.id, t.background_id = x, y, tile_id(x, y), 0
        area.ground.items.append(t)


def build(layout: str) -> bytes:
    c = course.Course.blank("M1")
    h = c.header
    h.timer, h.game_version, h.management_flags, h.clear_check_time = 500, 1, 1, 0xFFFFFFFF
    h.year, h.month, h.day, h.hour, h.minute = 2026, 12, 16, 12, 0
    h.name = "Overlapping pipes test"
    for area in c.areas:
        area.header.boundary_right, area.header.boundary_top = COLUMNS * 16, 432
        area.header.liquid_start_height = area.header.liquid_end_height = 1
    h.start_y, h.goal_y, h.goal_x = GROUND, GROUND, (COLUMNS - 10) * 10 + 5
    a, sub = c.main, c.areas[1]
    ground(a, 7, COLUMNS - 10)
    ground(sub, 0, COLUMNS)

    if layout in ("side", "side-b"):
        pa, pb = pipe(20, GROUND, 2, UP, 1, 0), pipe(21, GROUND, 4, UP, 0, 1)
        objs = [pa, pb] if layout == "side" else [pb, pa]
    elif layout == "plain":  # (a control: A alone)
        objs = [pipe(20, GROUND, 2, UP, 1, 0)]
    elif layout == "same":
        objs = [pipe(20, GROUND, 3, UP, 1, 0), pipe(20, GROUND, 3, UP, 0, 1)]
    elif layout == "wall":
        objs = [pipe(23, GROUND, 2, LEFT, 1, 0), pipe(22, GROUND, 4, UP, 0, 1)]
    elif layout == "wall-plain":
        objs = [pipe(23, GROUND, 2, LEFT, 1, 0)]
    elif layout == "wall-r":  # (a right pipe's base is its top-left tile)
        objs = [pipe(22, GROUND + 1, 2, RIGHT, 1, 0), pipe(22, GROUND, 3, UP, 0, 1)]
    elif layout in ("down", "down-b"):  # (a down pipe's base is its top-right tile)
        pa, pb = pipe(21, 9, 2, DOWN, 1, 0), pipe(22, 11, 4, DOWN, 0, 1)
        objs = [pa, pb] if layout == "down" else [pb, pa]
    else:
        raise SystemExit(f"unknown layout {layout}")
    a.objects.items.extend(objs)
    sub.objects.items.append(pipe(10, GROUND, 2, UP, 1, 0))  # (the warp's other end)
    return c.to_bytes()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--romfs", type=Path, required=True, help="the game's RomFS (3.0.3), for the title-course archives")
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--elf", type=Path, help="the game's main executable as an ELF (the key table is found in it)")
    src.add_argument("--table", type=Path, help="the course key table (smmfmt.smm2.keyfind output)")
    ap.add_argument("--layout", choices=sorted(PADS), required=True)
    ap.add_argument("--out", type=Path, required=True, help="the mod folder to write (RECOMP_MOD_DIR)")
    args = ap.parse_args()

    names = ["title_course_data_%02d" % n for n in range(10)]
    archives = [oead.Sarc(oead.yaz0.decompress((args.romfs / "Course" / (n + ".szs")).read_bytes())) for n in names]
    if args.table:
        table = crypto.table_from_bytes(args.table.read_bytes())
    else:
        bcd = bytes(next(iter(archives[0].get_files())).data)
        table = crypto.table_from_bytes(find_table(args.elf.read_bytes(), bcd)[1])
    body = build(args.layout)
    out = args.out / "romfs" / "Course"
    out.mkdir(parents=True, exist_ok=True)
    for name, sarc in zip(names, archives):
        w = oead.SarcWriter.from_sarc(sarc)
        w.files[name + ".bcd"] = crypto.encrypt_bcd(body, table, iv=bytes(16), random_state=(1, 2, 3, 4))
        (out / (name + ".szs")).write_bytes(oead.yaz0.compress(w.write()[1]))
    (args.out / "overlap_pipes.pad").write_text(PADS[args.layout])
    # the same course as RECOMP_BOOT_COURSE boots it (RECOMP_BOOT_KIND=3: straight into the Course Maker)
    hdr = struct.pack("<IHHI4s", 1, 0x10, 0, zlib.crc32(body), b"SCDL")
    (args.out / "course.dat").write_bytes(hdr + body)
    print(f"{args.out}: the {args.layout} test course as the ten title courses, course.dat and overlap_pipes.pad")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
