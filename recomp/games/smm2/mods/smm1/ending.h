// SMM1's 100 Mario Challenge ending (ending.c): the rescue scene, the Thank-you text and the staff credits listing the
// run's courses, as Block.rpx v208 plays them (research/specs/smm1-ending.md).
#pragma once
#include "screens.h"

typedef struct Ending Ending;
Ending *ending_new(int difficulty, int lives, int n, const struct hundred_credit *credits);
// style: the cleared course's game style (0 SMB1 .. 3 NSMBU, 4 SM3DW shows NSMBU's); look: the players at the last goal
// (their power-ups and mounts, the course's theme; NULL: small Mario alone, SMM1's stage)
Ending *ending_new_style(int difficulty, int n, const struct hundred_credit *credits, int style,
                         const struct hundred_look *look);
void ending_free(Ending *e);
int ending_step(Ending *e, const UiIn *in);  // EV_DONE when over
int ending_length(const Ending *e);          // ticks until EV_DONE
void ending_draw(Ending *e, LQuads *out);
// the layout space to fill (centred, the same scale): 1280 x 720 as SMM1, or the screen's shape in Wide view (wider:
// more of the rescue's stage to the sides; taller: more sky above it). The credits and the costume window stay as
// they are, on black.
void ending_set_view(Ending *e, float lw, float lh);
// what the ending wants behind its layouts this frame: a background colour (RGBA) the frame is cleared to
void ending_background(Ending *e, uint8_t rgba[4]);
// Hook for the Mystery Mushroom reward that follows SMM1's ending (the costumes mod, later): called once when the
// credits are over, before the flow closes. Weak: does nothing.
void hundred_costume_reward(int difficulty);
