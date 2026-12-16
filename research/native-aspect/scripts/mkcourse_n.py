# Test courses for the native-aspect experiment: tools/bench_course.py's course in another style, plus markers:
# a column of blocks every 4 tiles up to the ceiling at x=20 (a ruler: rows 5..26), Goombas standing on a ledge at
# row 15 (above the normal 13.5-tile view) and a coin row at row 14.
# usage: python3 -I mkcourse.py <style M1|M3|MW|WU|3W> <out.dat>
import importlib.util, struct, sys, zlib
R = '/Users/adriansmith/Documents/Dev/Mario Maker/.claude/worktrees/agent-a8f0e3d121055f929/recomp/tools/bench_course.py'
spec = importlib.util.spec_from_file_location('bc', R)
bc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bc)

orig_build = bc.build
NCOL = int(sys.argv[3]) if len(sys.argv) > 3 else bc.MAIN_COLUMNS


def build():
    main_ref = {}
    OrigArea = bc.Area

    class Area(OrigArea):
        def __init__(self, theme, columns):
            super().__init__(theme, columns)
            main_ref.setdefault('main', self)
    bc.Area = Area
    try:
        # rebuild with our extras in the main area
        main, sub = Area(0, NCOL), Area(1, bc.SUB_COLUMNS)
        main.ground |= {(x, y) for x in range(7, NCOL - 10) for y in range(bc.GROUND)}
        # ruler: a column of ground at x=16 from row 5 to row 26, with gaps every other row above 12
        main.ground |= {(16, y) for y in range(bc.GROUND, 27) if y < 13 or y % 2 == 0}
        # a ledge at row 15 from x=20..30 with goombas on it, coins at row 14 below the ledge... (ledge on row 15)
        main.ground |= {(x, 15) for x in range(20, min(31, NCOL))}
        if NCOL > 60:
            for x in (22, 25, 28):
                main.put(bc.GOOMBA, x, 16)
            for x in range(34, 44):
                main.put(bc.COIN, x, 14)
            main.pipe(59, bc.GROUND, bc.PIPE_LEFT, 1)
            main.pipe(62, bc.GROUND + 1, bc.PIPE_RIGHT, 2)
        sub.ground |= {(x, y) for x in range(bc.SUB_COLUMNS) for y in range(bc.GROUND)}
        sub.pipe(1, bc.GROUND + 1, bc.PIPE_RIGHT, 1)
        sub.pipe(237, bc.GROUND, bc.PIPE_LEFT, 2)
        head = bytearray(0x200)
        goal_x = (NCOL * 16 - 152) * 10 // 16
        struct.pack_into("<BBhh", head, 0, bc.GROUND, bc.GROUND, goal_x, 500)
        struct.pack_into("<hbbbb", head, 0x08, 2026, 11, 20, 12, 0)
        struct.pack_into("<III", head, 0x14, 1, 1, 0)
        struct.pack_into("<I", head, 0x20, 0xFFFFFFFF)
        head[0xF0], head[0xF1:0xF4] = 0xFF, sys.argv[1].encode() + b"\0"
        name = "native aspect test".encode("utf-16-le")
        head[0xF4:0xF4 + len(name)] = name
        body = bytearray(bc.BODY_SIZE)
        body[:0x200] = head
        for off, area in zip(bc.AREA_OFFSETS, (main, sub)):
            body[off:off + 0x2DEE0] = area.to_bytes()
        return bytes(body)
    finally:
        bc.Area = OrigArea


open(sys.argv[2], 'wb').write(bc.course_file(build()))
print('wrote', sys.argv[2])
