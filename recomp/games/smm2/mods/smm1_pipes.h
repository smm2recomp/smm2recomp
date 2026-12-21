// The "Overlapping pipes (SMM1)" setting's geometry and rules (games/smm2/mods/smm1_extras.c), with no game memory,
// so tools/test_smm1_pipes.c (make test-smm1-pipes) checks them. docs/mods.md, "Overlapping pipes".
#ifndef SMM1_PIPES_H
#define SMM1_PIPES_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

// A pipe's tiles as the area's tile builder places them (a BgUnitGroup: w +0x64 x h +0x68 tiles from +0x6c / +0x70,
// i * 16 across and j * 16 along its direction +0x90 / +0x94); a point is in the tile whose 16-px cell holds it.
typedef struct {
    float ox, oy, dx, dy;
    int w, h;
} PipeTiles;

static inline bool pipe_tiles_cover(const PipeTiles *t, float x, float y) {
    int cx = (int)floorf(x / 16), cy = (int)floorf(y / 16);
    for (int j = 0; j < t->h; j++)
        for (int i = 0; i < t->w; i++) {
            float tx = t->ox + t->dy * i * 16 + t->dx * j * 16, ty = t->oy - t->dx * i * 16 + t->dy * j * 16;
            if ((int)floorf(tx / 16) == cx && (int)floorf(ty / 16) == cy) return true;
        }
    return false;
}

// The wall codes the player's side sensors leave at player +0x22d8 (right) / +0x22dc (left): a pipe's ordinary wall,
// and a sideways pipe's mouth (SMM2 tries a side entry only for the mouth's code).
#define PIPE_WALL_CODE 0x16
#define PIPE_MOUTH_CODE 0x116

// The side entry's probe point (main+0x15e7bb0 .. 0x15e7c40): the player's x +- (the size table's half width + 1),
// y + the sensor height (main+0x23194e8; 8 while player +0x494 bit 1 is set).
static inline void pipe_side_probe(float px, float py, float half, float rise, bool right, float *x, float *y) {
    *x = px + (right ? half + 1 : -(half + 1));
    *y = py + rise;
}

// The code the side entry reads, given how many pipes cover the probe point. SMM1 has no such code: its wall sensor
// asks the entrance search whenever the player pushes a wall, so a sideways pipe hidden inside another pipe can be
// entered. With the setting on, a pipe wall where two or more pipes overlap reads as a mouth, and the entrance search
// then decides whether a mouth of the right direction is really there; anything else reads as it is.
static inline uint16_t pipe_wall_code(bool smm1, uint16_t code, int pipes_at_probe) {
    return smm1 && code == PIPE_WALL_CODE && pipes_at_probe >= 2 ? PIPE_MOUTH_CODE : code;
}

// SMM1's pipe z: the pipes of an area, in the order they were placed (the course's object list), each one step in
// front of the one before, starting at the lowest z SMM2 gave any of them (SMM2 numbers them by size: a shorter pipe
// in front of a longer one). z[] holds the pipes' z in placement order and gets SMM1's; a no-op when !smm1. A pipe
// whose group has no z yet (0: the Course Maker sets a part's group up before its z) keeps it and is skipped.
#define PIPE_Z_STEP 1.0f
static inline void pipe_smm1_z_from(bool smm1, float *z, int n, float base) {
    if (!smm1) return;
    if (base <= 0)  // (none given: the lowest pipe z)
        for (int k = 0; k < n; k++)
            if (z[k] > 0 && (base <= 0 || z[k] < base)) base = z[k];
    for (int k = 0, i = 0; k < n; k++)
        if (z[k] > 0) z[k] = base + PIPE_Z_STEP * i++;
}
static inline void pipe_smm1_z(bool smm1, float *z, int n) { pipe_smm1_z_from(smm1, z, n, 0); }

// The Course Maker's edit view renumbers its pipes each time one of them gets SMM2's z again (moved, or set up anew),
// so the lowest z there changes as it goes; it starts at SMM2's first pipe z instead [obs: SMM2 gives pipes 4401,
// 4402, ...], which is also what play's numbering starts at.
#define PIPE_Z_EDIT_BASE 4401.0f

#endif
