"""The benchmark's course and its input (smm2recompBenchmark, recomp/docs/benchmark.md).

Writes, from nothing of the game (the Python standard library only, so it runs from a player package's python/):
  course.dat   the course as RECOMP_BOOT_COURSE boots it: the .bcd's 0x10-byte header and the decrypted 0x5bfc0-byte
               body (docs/formats/smm2-course.md)
  bench.pad    its input, a RECOMP_PAD_SCRIPT on the player-update clock (runtime/padscript.h)
  bench.json   the parts of the course, as ranges of that clock, and what was written (for tools/bench_report.py)
The same version writes the same bytes every time (no dates, no random numbers), so every machine plays the same course
the same way.

    python -I tools/bench_course.py --out <folder>

The course (Super Mario 3D World style: meshes throughout, a perspective camera and many framebuffer copies, the
style hardest on the GPU; tiles of 16 px, y up, the ground 5 tiles high). The input only ever holds Right (and Y, to
run, in the long part), so the run does not depend on timing a jump: nothing on the way can hurt the player, and every
part is walked through whatever the frame rate.
  main area (ground):
    flat       columns 7-43: stand for 2 s, then walk on flat ground (the baseline)
    items      columns 44-57: a row of coins and the first power-up (a Fire Flower): the first pickups
    pipe in    columns 58-59: a pipe the player walks into, to the sub-area (warp 1)
  sub-area (underground):
    busy       columns 3-75: a tunnel; on its roof, out of reach behind walls, 48 enemies walk to and fro
    scroll     columns 76-235: a long run (Y held) under rows of coins and blocks, the screen scrolling fast
    pipe out   columns 236-237: a pipe back to the main area (warp 2)
  main area:
    goal       columns 64-119: out of the pipe, a short run and jumps to the goal pole (the clear ends the run)
The parts' clock ranges are what the game takes for this input (measured, see recomp/docs/benchmark.md): a part is
only a label for the frames it covers, the frames themselves are measured whatever the ranges.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path

VERSION = 1  # (bench.json, the report: a new course or input is a new version, its numbers not comparable)
NAME = "3dworld"  # (bench.json, the report's summary line)

BODY_SIZE = 0x5BFC0
AREA_OFFSETS = (0x200, 0x2E0E0)   # main area, sub-area
OBJECTS, OBJECTS_MAX = 0x48, 2600  # (area-relative) object records, 0x20 bytes each
GROUND_TILES, GROUND_MAX = 0x247A4, 4000  # ground tiles, 4 bytes each
GROUND = 5          # the ground's height in tiles (rows 0-4; the player walks on row 5)
MAIN_COLUMNS = 120
SUB_COLUMNS = 240

# object ids (smmfmt/smm2/enums.py)
GOOMBA, KOOPA, COIN, PIPE, FIRE_FLOWER, ANT_TROOPER = 0, 1, 8, 9, 34, 96
PIPE_RIGHT, PIPE_LEFT = 0, 1  # a pipe's direction, flags bits 5-6

# The input: (player updates, buttons). Measured on the course above: the parts' ranges in PARTS follow from it.
SCRIPT = [
    (120, "-"),           # stand
    (1520, "RIGHT"),      # walk: the flat ground, the pickups, the first pipe, the tunnel
    (1010, "RIGHT Y"),    # run: the long part, the second pipe, out to the goal
] + [(12, "RIGHT Y A"), (28, "RIGHT Y")] * 20  # and jump now and then: the goal pole stands on a block
PARTS = [  # (name, what it is, first update, end update): measured with SCRIPT (player.csv, docs/benchmark.md)
    ("flat", "flat ground: standing 2 s, then walking (the baseline)", 0, 540),
    ("items", "the first pickups: 10 coins and a Fire Flower", 540, 720),
    ("pipe in", "into a pipe, the sub-area loaded, out of its pipe", 720, 890),
    ("busy", "a busy screen: 48 enemies walking", 890, 1640),
    ("scroll", "a long run, the screen scrolling fast", 1640, 2520),
    ("pipe out", "into a pipe, back to the main area, out of its pipe", 2520, 2720),
    ("goal", "the goal pole and the clear (to the end of the run)", 2720, 3450),
]


def tile_id(g: set[tuple[int, int]], x: int, y: int) -> int:
    """A ground tile's id from its neighbours: its top / sides / fill shape (as tools/death_course.py; the ids are
    the same in every game style, which draws them its own way)."""
    up, left, right = (x, y + 1) in g, (x - 1, y) in g, (x + 1, y) in g
    if not up:
        return 59 if left and right else 58 if right else 60 if left else 29
    return 62 if left and right else 61 if right else 63 if left else 29


class Area:
    def __init__(self, theme: int, columns: int):
        self.theme, self.columns = theme, columns
        self.ground: set[tuple[int, int]] = set()
        self.objects: list[bytes] = []
        self.links = 0

    def put(self, obj_id: int, x: int, y: int, w: int = 1, h: int = 1, flags: int = 0x06000040, link: int = -1):
        """An object whose anchor is tile (x, y) (its centre, in 1/160 tiles)."""
        self.objects.append(struct.pack("<iiHBBIIIhhhh", x * 160 + 80, y * 160 + 80, 0, w, h, flags, 0x06000040, 0,
                                        obj_id, -1, link, -1))

    def pipe(self, x: int, y: int, direction: int, warp: int, length: int = 2):
        """A pipe whose base is tile (x, y): bottom-right for one facing left, top-left for one facing right (a pipe's
        stored place is its base: docs/formats/smm2-course.md 2.5); warp id `warp` joins it to the other area's."""
        self.put(PIPE, x, y, 2, length, 0x06000000 | direction << 5 | warp << 20, self.links)
        self.links += 1

    def to_bytes(self) -> bytes:
        assert len(self.objects) <= OBJECTS_MAX and len(self.ground) <= GROUND_MAX
        out = bytearray(0x2DEE0)
        struct.pack_into("<BBBBBBBBiiiiI", out, 0, self.theme, 0, 0, 0, 1, 0, 0, 1, self.columns * 16, 27 * 16, 0, 0, 0)
        struct.pack_into("<i", out, 0x1C, len(self.objects))
        struct.pack_into("<i", out, 0x3C, len(self.ground))
        for i, o in enumerate(self.objects):
            out[OBJECTS + i * 0x20:OBJECTS + (i + 1) * 0x20] = o
        for i, (x, y) in enumerate(sorted(self.ground)):
            struct.pack_into("<BBBB", out, GROUND_TILES + i * 4, x, y, tile_id(self.ground, x, y), 0)
        return bytes(out)


def build() -> bytes:
    """The course body (0x5bfc0 bytes)."""
    main, sub = Area(0, MAIN_COLUMNS), Area(1, SUB_COLUMNS)  # (themes: 0 ground, 1 underground)
    # main area: ground from the start platform (columns 0-6, the game's) to the goal's (the last 10 columns)
    main.ground |= {(x, y) for x in range(7, MAIN_COLUMNS - 10) for y in range(GROUND)}
    for x in range(44, 54):
        main.put(COIN, x, GROUND)
    main.put(FIRE_FLOWER, 55, GROUND)
    main.pipe(59, GROUND, PIPE_LEFT, 1)   # columns 58-59: walked into from the left
    main.pipe(62, GROUND + 1, PIPE_RIGHT, 2)  # columns 62-63: the way back, out to the right
    # sub-area: ground all along
    sub.ground |= {(x, y) for x in range(SUB_COLUMNS) for y in range(GROUND)}
    sub.pipe(1, GROUND + 1, PIPE_RIGHT, 1)    # columns 1-2: out of the first pipe
    sub.pipe(237, GROUND, PIPE_LEFT, 2)       # columns 236-237: into the second
    # the tunnel (columns 6-72): a roof on row 9, walls on it at both ends, and the enemies walking between them
    sub.ground |= {(x, 9) for x in range(6, 73)} | {(x, y) for x in (6, 72) for y in (10, 11, 12)}
    kinds = (GOOMBA, KOOPA, ANT_TROOPER)  # (3D World has its own set of parts: no Spiny, Buzzy Beetle or Dry Bones)
    for i, x in enumerate(range(8, 71, 4)):
        for k, y in enumerate((10, 12, 14)):
            sub.put(kinds[(i + k) % len(kinds)], x + k, y)
    # the long run (columns 76-235): rows of coins and floating blocks above it, out of reach
    for x in range(78, 234, 2):
        sub.put(COIN, x, 10 + (x // 2) % 3)
    sub.ground |= {(x, 13) for x in range(80, 232) if x % 8 < 4}

    head = bytearray(0x200)
    goal_x = (MAIN_COLUMNS * 16 - 152) * 10 // 16
    struct.pack_into("<BBhh", head, 0, GROUND, GROUND, goal_x, 500)       # start / goal row, goal, timer
    struct.pack_into("<hbbbb", head, 0x08, 2026, 11, 20, 12, 0)           # (a fixed date: the same bytes every time)
    struct.pack_into("<III", head, 0x14, 1, 1, 0)                          # game version, management flags
    struct.pack_into("<I", head, 0x20, 0xFFFFFFFF)                        # clear-check time: none
    head[0xF0], head[0xF1:0xF4] = 0xFF, b"3W\0"
    name = "smm2recomp benchmark".encode("utf-16-le")
    head[0xF4:0xF4 + len(name)] = name
    body = bytearray(BODY_SIZE)
    body[:0x200] = head
    for off, area in zip(AREA_OFFSETS, (main, sub)):
        body[off:off + 0x2DEE0] = area.to_bytes()
    return bytes(body)


def course_file(body: bytes) -> bytes:
    """RECOMP_BOOT_COURSE's file: the .bcd header (version 1, 0x10, the body's CRC32, "SCDL") and the body."""
    return struct.pack("<IHHI4s", 1, 0x10, 0, zlib.crc32(body), b"SCDL") + body


def pad_script() -> str:
    lines = ["# smm2recomp benchmark (tools/bench_course.py): one line per player update"]
    lines += [f"{n} {buttons}" for n, buttons in SCRIPT]
    return "\n".join(lines) + "\n"


def write(out: Path) -> dict:
    out.mkdir(parents=True, exist_ok=True)
    course, pad = course_file(build()), pad_script()
    (out / "course.dat").write_bytes(course)
    (out / "bench.pad").write_bytes(pad.encode())
    info = {
        "name": NAME,
        "version": VERSION,
        "course": "course.dat",
        "script": "bench.pad",
        "updates": sum(n for n, _ in SCRIPT),
        "parts": [{"name": n, "what": w, "from": a, "to": b} for n, w, a, b in PARTS],
        "sha256": {"course.dat": hashlib.sha256(course).hexdigest(),
                   "bench.pad": hashlib.sha256(pad.encode()).hexdigest()},
    }
    (out / "bench.json").write_text(json.dumps(info, indent=1) + "\n")
    return info


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", type=Path, required=True,
                    help="the folder to write course.dat, bench.pad and bench.json to")
    a = ap.parse_args()
    info = write(a.out)
    print(f"{a.out}: the benchmark course (version {info['version']}, {info['updates']} updates of input)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
