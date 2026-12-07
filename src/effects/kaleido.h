// What the kaleidoscopes (effects/ms_kaleido.c) and the place warps (effects/ms_warp.c) share:
// a render that reads the Source at a place computed per pixel (src/halide/kaleido_generator.cpp
// KaleidoWarp and its generators), folded into the frame and read as MS_Distort's warp
// (warp.h), mixed over the Source by the Mask (clip 1; the Source: clip 0).

#pragma once

#include "common/effect.h"
#include "common/mask.h"
#include "effects/mask_input.h"
#include "engine/engine.h"

// The kernels (MsKaleidoJob.kind).
enum {
    MS_KALEIDO_POLAR,
    MS_KALEIDO_RADIAL,
    MS_KALEIDO_TILES,
    MS_WARP_POLAR,
    MS_WARP_FISHEYE,
    MS_WARP_WAVES,
    MS_WARP_DROPS
};

// MS_WarpDrops: at most this many drops (Max Centers).
#define MS_DROPS_MAX 100

typedef struct {
    int kind;
    MsImage *source, *levels, *output; // (set by ms_kaleido_render)
    MsMask *mask;
    int filter, wrap_x, wrap_y;
    float crop[4]; // left, right, bottom, top
    float cx, cy, zoom, rotate, amount, repeats, stretch_x, stretch_y, shift_x, shift_y, turn;
    // MS_Kaleido (KaleidoTiles)
    int pattern;
    float cell, scale, origin[2], source_turn, inside_zoom, pivot[2], inside_turn, inside[2];
    // the place warps (PlaceWarp): WarpPolar's radii, WarpFishEye's Amount
    float inner, outer, strength;
    // MS_WarpWaves2: each wave's wave vector (radians per pixel), amplitude (pixels), phase
    float wave[2][5]; // kx, ky, x, y, phase
    // MS_WarpDrops (src/halide/drops_generator.cpp): the Centers' clip (the Mask the next one;
    // the Source stands in for it unconnected), Threshold Cntrs, Max Centers, the drops'
    // amplitude (pixels per weight), wavenumber (radians per pixel), phase, 1 / Rel Height,
    // the radii (inner, outer) and their softnesses; Rotate Rel H in `rotate`, Z Dist in
    // `zoom`
    int centres_clip, slots, rounds;
    float threshold, drop_amp, drop_k, drop_phase, drop_aspect, inner_soft, outer_soft;
    MsImage *centres, *weights, *labels[2], *drops; // (set by ms_kaleido_render)
} MsKaleidoJob;

// The kernels of `j` on `api` (an ms_run function).
int ms_kaleido_run(MsApi api, void *user);

// Renders `r` with `j` (its kind's settings filled in; the images set here) and the mask's
// settings.
int ms_kaleido_render(const MsRender *r, MsKaleidoJob *j, double mask_use, double invert_mask,
                      double blur_mask);
