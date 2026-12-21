// Unit tests for the "Overlapping pipes (SMM1)" setting's geometry and side-entry rule (games/smm2/mods/smm1_pipes.h),
// on the layouts of tools/overlap_pipes_course.py (issue #156). usage: make test-smm1-pipes
#include <stdio.h>

#include "../games/smm2/mods/smm1_pipes.h"

static int failures;
#define CHECK(name, cond) \
    do { if (!(cond)) { printf("FAIL %s: %s (line %d)\n", name, #cond, __LINE__); failures++; return; } } while (0)

// Pipe tiles as the game's tile builder gave them in the test courses (RECOMP_SMM1_LOG "pipe N: group type 7 at ...":
// the base tile's corner, w x h, the direction): columns / rows of 16 px, y up, the ground's top at row 5.
static PipeTiles up_pipe(int col, int row, int len) { return (PipeTiles){col * 16.0f, row * 16.0f, 0, 1, 2, len}; }
static PipeTiles left_pipe(int col, int row, int len) {  // (base: the bottom-right tile, going left)
    return (PipeTiles){col * 16.0f, row * 16.0f, -1, 0, 2, len};
}
static PipeTiles right_pipe(int col, int row, int len) {  // (base: the top-left tile, going right)
    return (PipeTiles){col * 16.0f, row * 16.0f, 1, 0, 2, len};
}

static int count(const PipeTiles *p, int n, float x, float y) {
    int k = 0;
    for (int i = 0; i < n; i++) k += pipe_tiles_cover(&p[i], x, y);
    return k;
}

static void test_tiles(void) {
    PipeTiles up = up_pipe(22, 5, 4);
    for (int r = 5; r < 9; r++)
        for (int c = 22; c < 24; c++) CHECK("up tiles", pipe_tiles_cover(&up, c * 16 + 8.0f, r * 16 + 8.0f));
    CHECK("up above", !pipe_tiles_cover(&up, 22 * 16 + 8.0f, 9 * 16 + 8.0f));
    CHECK("up left", !pipe_tiles_cover(&up, 21 * 16 + 15.9f, 6 * 16 + 8.0f));
    PipeTiles left = left_pipe(23, 5, 2);  // columns 22-23, rows 5-6 (its mouth in column 22)
    CHECK("left base", pipe_tiles_cover(&left, 23 * 16 + 8.0f, 5 * 16 + 8.0f));
    CHECK("left mouth", pipe_tiles_cover(&left, 22 * 16 + 1.0f, 6 * 16 + 8.0f));
    CHECK("left beyond", !pipe_tiles_cover(&left, 21 * 16 + 8.0f, 5 * 16 + 8.0f));
    printf("ok tiles\n");
}

// "wall": a left-facing warp pipe wholly inside a taller up pipe, Mario (small, on the ground) pushing it from the
// left, stopped by its wall (x = the wall - his half width): the probe, half width + 1 ahead, is just inside the tall
// pipe's left column, at his sensor height.
static void test_wall(void) {
    PipeTiles p[2] = {left_pipe(23, 5, 2), up_pipe(22, 5, 4)};
    float x, y;
    pipe_side_probe(22 * 16 - 5.0f, 5 * 16.0f, 5.0f, 8.0f, true, &x, &y);
    int n = count(p, 2, x, y);
    CHECK("wall: two pipes at the probe", n == 2);
    CHECK("wall on: a mouth", pipe_wall_code(true, PIPE_WALL_CODE, n) == PIPE_MOUTH_CODE);
    CHECK("wall off: SMM2's wall", pipe_wall_code(false, PIPE_WALL_CODE, n) == PIPE_WALL_CODE);
    // higher up the tall pipe (rows 7-8) only one pipe: its wall stays a wall
    pipe_side_probe(22 * 16 - 5.0f, 7 * 16.0f, 5.0f, 8.0f, true, &x, &y);
    n = count(p, 2, x, y);
    CHECK("wall above the hidden pipe", n == 1 && pipe_wall_code(true, PIPE_WALL_CODE, n) == PIPE_WALL_CODE);
    printf("ok wall\n");
}

// "wall-r": a right-facing warp pipe inside a 3-high up pipe, pushed from the right
static void test_wall_right(void) {
    PipeTiles p[2] = {right_pipe(22, 6, 2), up_pipe(22, 5, 3)};
    float x, y;
    pipe_side_probe(24 * 16 + 5.0f, 5 * 16.0f, 5.0f, 8.0f, false, &x, &y);
    int n = count(p, 2, x, y);
    CHECK("wall-r: two pipes at the probe", n == 2);
    CHECK("wall-r on: a mouth", pipe_wall_code(true, PIPE_WALL_CODE, n) == PIPE_MOUTH_CODE);
    CHECK("wall-r off", pipe_wall_code(false, PIPE_WALL_CODE, n) == PIPE_WALL_CODE);
    printf("ok wall-r\n");
}

// An ordinary pipe wall, a visible mouth and other walls are never changed, setting on or off.
static void test_unchanged(void) {
    PipeTiles p[1] = {up_pipe(22, 5, 4)};
    float x, y;
    pipe_side_probe(22 * 16 - 5.0f, 5 * 16.0f, 5.0f, 8.0f, true, &x, &y);
    int n = count(p, 1, x, y);
    CHECK("lone pipe", n == 1);
    for (int on = 0; on < 2; on++) {
        CHECK("lone pipe wall", pipe_wall_code(on, PIPE_WALL_CODE, n) == PIPE_WALL_CODE);
        CHECK("visible mouth", pipe_wall_code(on, PIPE_MOUTH_CODE, 2) == PIPE_MOUTH_CODE);
        CHECK("ground", pipe_wall_code(on, 0x1, 2) == 0x1);
        CHECK("nothing", pipe_wall_code(on, 0, 3) == 0);
    }
    printf("ok unchanged\n");
}

// The pipes' z by placement order (pipe_smm1_z: play's builder hook and, with "Course Maker shows SMM1 pipe order",
// the edit view's): SMM2's z from the "down" test course (a 2-long pipe placed first got 4402, the 4-long one placed
// after it 4401; "down-b", the other order, 4401 / 4402: the shorter pipe in front either way).
static void test_order(void) {
    float down[2] = {4402, 4401}, downb[2] = {4401, 4402};
    pipe_smm1_z(true, down, 2);
    pipe_smm1_z(true, downb, 2);
    CHECK("down: later in front", down[1] > down[0] && down[0] == 4401);
    CHECK("down-b: later in front", downb[1] > downb[0] && downb[0] == 4401);
    float off[2] = {4402, 4401};  // setting off: SMM2's z untouched (the editor as before)
    pipe_smm1_z(false, off, 2);
    CHECK("off unchanged", off[0] == 4402 && off[1] == 4401);
    float three[3] = {4403, 4401, 4402};  // (run again, as each edit does: the same numbers)
    pipe_smm1_z(true, three, 3);
    CHECK("three", three[0] == 4401 && three[1] == 4402 && three[2] == 4403);
    pipe_smm1_z(true, three, 3);
    CHECK("stable", three[0] == 4401 && three[1] == 4402 && three[2] == 4403);
    float moved[3] = {4401, 4402, 4401};  // the last pipe moved: SMM2 gave it its own z again
    pipe_smm1_z(true, moved, 3);
    CHECK("moved", moved[0] == 4401 && moved[1] == 4402 && moved[2] == 4403);
    float unset[4] = {0, 4402, 0, 4401};  // (the editor: groups set up before their z, still 0)
    pipe_smm1_z(true, unset, 4);
    CHECK("unset skipped", unset[0] == 0 && unset[1] == 4401 && unset[2] == 0 && unset[3] == 4402);
    float none[2] = {0, 0};
    pipe_smm1_z(true, none, 2);
    CHECK("none", none[0] == 0 && none[1] == 0);
    pipe_smm1_z(true, NULL, 0);
    // the edit view, as it went in the "down" course: pipe 0 got 4402, then pipe 1 4401 (pipe 0 renumbered and set up
    // again, so it gets SMM2's 4402 once more): the numbers stay put
    float ed[2] = {4402, 0};
    pipe_smm1_z_from(true, ed, 2, PIPE_Z_EDIT_BASE);
    ed[1] = 4401;
    pipe_smm1_z_from(true, ed, 2, PIPE_Z_EDIT_BASE);
    CHECK("edit", ed[0] == 4401 && ed[1] == 4402);
    ed[0] = 4402;
    pipe_smm1_z_from(true, ed, 2, PIPE_Z_EDIT_BASE);
    CHECK("edit again", ed[0] == 4401 && ed[1] == 4402);
    printf("ok order\n");
}

int main(void) {
    test_order();
    test_tiles();
    test_wall();
    test_wall_right();
    test_unchanged();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("all smm1 pipe tests passed\n");
    return 0;
}
