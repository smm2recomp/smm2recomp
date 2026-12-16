# Native-view test courses: the benchmark's layout (tools/bench_course.py: walk right into a pipe at columns 58-59 to
# the sub-area) with the areas' sizes and kinds to test the per-axis view limit.
# usage: python3 -I mkcourse_nv.py <style M1|M3|MW|WU|3W> <out.dat> [main_cols=120] [main_low=0] [sub=normal|vertical|
#        short|low] [theme=0]
#   sub: normal (240 x 27 tiles), vertical (24 x 60 tiles, orientation 1), short (40 x 27), low (240 wide, low camera)
#   env (the main area): NIGHT=1 (area flags bit 1), SCROLL=<autoscroll type 1..3>, LIQ=<mode>,<speed>,<start>,<end>
#   (liquid: castle lava, forest water...), NORULER=1 (no ruler column), PIT=1 (a pit at columns 20-22), BOSS=<id>
#   (62: Bowser at column 30)
import importlib.util, os, struct, sys
R = '/Users/adriansmith/Documents/Dev/Mario Maker/.claude/worktrees/agent-a8f0e3d121055f929/recomp/tools/bench_course.py'
spec = importlib.util.spec_from_file_location('bc', R)
bc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bc)
style, out = sys.argv[1], sys.argv[2]
main_cols = int(sys.argv[3]) if len(sys.argv) > 3 else 120
main_low = int(sys.argv[4]) if len(sys.argv) > 4 else 0
sub_kind = sys.argv[5] if len(sys.argv) > 5 else 'normal'
theme = int(sys.argv[6]) if len(sys.argv) > 6 else 0


class Area(bc.Area):
    def __init__(self, theme, columns, rows=27, low=0, vertical=0):
        super().__init__(theme, columns)
        self.rows, self.low, self.vertical = rows, low, vertical

    night = scroll = 0
    liq = None

    def to_bytes(self):
        b = bytearray(super().to_bytes())
        b[2], b[3] = self.low, self.vertical
        b[1] = self.scroll
        if self.liq:
            b[5], b[6], b[7], b[4] = self.liq
        struct.pack_into("<I", b, 0x18, 2 if self.night else 0)
        struct.pack_into("<ii", b, 8, self.columns * 16, self.rows * 16)
        return bytes(b)


main = Area(theme, main_cols, low=main_low)
main.night = int(os.environ.get('NIGHT', '0'))
main.scroll = int(os.environ.get('SCROLL', '0'))
main.liq = tuple(int(v) for v in os.environ['LIQ'].split(',')) if os.environ.get('LIQ') else None
G = bc.GROUND
main.ground |= {(x, y) for x in range(7, main_cols - 10) for y in range(G)}
# a floating ruler at column 16 (rows 8-12, and to 26 when not low camera): walked under
main.ground |= {(16, y) for y in range(G + 3, 13 if main_low else 27) if y < 13 or y % 2 == 0} if main_cols > 20 and not os.environ.get("NORULER") else set()
if os.environ.get('PIT'):  # a 3-column pit at columns 20-22 (the death sequence)
    main.ground -= {(x, y) for x in range(20, 23) for y in range(G)}
if os.environ.get('BOSS'):  # BOSS=<object id> (62 Bowser) at column 30
    main.put(int(os.environ['BOSS']), 30, G, 2, 2)
if main_cols >= 70:
    if not main_low:
        main.ground |= {(x, 15) for x in range(20, 31)}
        for x in (24, 28):
            main.put(bc.COIN, x, 16)
    for x in range(34, 44):
        main.put(bc.COIN, x, 14)
    main.pipe(59, G, bc.PIPE_LEFT, 1)
    main.pipe(62, G + 1, bc.PIPE_RIGHT, 2)
if sub_kind == 'vertical':
    sub = Area(1, 24, rows=60, vertical=1)
    sub.ground |= {(x, y) for x in range(24) for y in range(G)}
    sub.ground |= {(x, y) for x in (0, 23) for y in range(G, 60)}
    for y in range(8, 58, 4):
        sub.ground |= {(x, y) for x in ((3, 4, 5) if y % 8 else (17, 18, 19))}
    sub.pipe(2, G + 1, bc.PIPE_RIGHT, 1)
    sub.pipe(21, G, bc.PIPE_LEFT, 2)
else:
    cols = 40 if sub_kind == 'short' else bc.SUB_COLUMNS
    sub = Area(1, cols, low=1 if sub_kind == 'low' else 0)
    sub.ground |= {(x, y) for x in range(cols) for y in range(G)}
    sub.ground |= {(x, 12) for x in range(10, 20)}
    sub.pipe(1, G + 1, bc.PIPE_RIGHT, 1)
    sub.pipe(cols - 3, G, bc.PIPE_LEFT, 2)
head = bytearray(0x200)
goal_x = (main_cols * 16 - 152) * 10 // 16
struct.pack_into("<BBhh", head, 0, G, G, goal_x, 500)
struct.pack_into("<hbbbb", head, 0x08, 2026, 11, 20, 12, 0)
struct.pack_into("<III", head, 0x14, 1, 1, 0)
struct.pack_into("<I", head, 0x20, 0xFFFFFFFF)
head[0xF0], head[0xF1:0xF4] = 0xFF, style.encode() + b"\0"
name = "native view test".encode("utf-16-le")
head[0xF4:0xF4 + len(name)] = name
body = bytearray(bc.BODY_SIZE)
body[:0x200] = head
for off, area in zip(bc.AREA_OFFSETS, (main, sub)):
    body[off:off + 0x2DEE0] = area.to_bytes()
open(out, 'wb').write(bc.course_file(bytes(body)))
print('wrote', out)
