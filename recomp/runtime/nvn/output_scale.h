// Output resolution (runtime/nvn/output_scale.c), shared by the Metal and Vulkan backends.
#pragma once
#include <stdbool.h>

typedef struct {
    double sx, sy;             // render-target scale (relative to the game's 1920x1080 sizes)
    double shape;              // the image's aspect / 16:9 when the camera is widened (the window's, or the game's
                               // own: widescreen_shape), else 1
    double vx, vy, vw, vh;     // where the whole image lies in the window (pixels; Fill / Zoom: past its edges)
} OutScale;

// dw x dh: the window's drawable size in pixels; now: seconds; gpu_ms: GPU time of the last frame (< 0: unknown)
void output_scale(double dw, double dh, bool reshape_allowed, double now, double gpu_ms, OutScale *o);
double output_scale_dynamic_factor(void);
// The last frame's image shape (o->shape): what the reshaped render targets show, whatever their rounded scales
double output_scale_shape(void);
// The last frame's: the render size (the game's 1920x1080 targets scaled) and the window size, in pixels
void output_scale_last(double *w, double *h, double *dw, double *dh);
// Screen fit Fill / Zoom (g_settings.screen_fit): the image rectangle (vx..vh) reaches past the window. Call after
// the touch mapping took the whole rectangle (input_set_game_rect): clips it to the window and narrows the uv crop
// (origin, size) to the part that shows, so the present pass draws only that, at the same scale (nothing stretched).
// flip: the game image has its origin lower left (renderer_origin_lower_left: the crop's v runs bottom to top)
void output_clip_to_window(double dw, double dh, bool flip, double *vx, double *vy, double *vw, double *vh, float crop[4]);
