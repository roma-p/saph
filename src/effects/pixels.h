// Widths in pixels for the kernels.

#pragma once

#include <math.h>

// A width `t` in pixels (kept in 0 to 1e7) as whole pixels; with `subpixel` the fraction past
// them in *frac, else rounded (*frac 0).
static inline int ms_whole_pixels(double t, int subpixel, float *frac) {
    t = t > 0 ? (t < 1e7 ? t : 1e7) : 0;
    const double whole = subpixel ? floor(t) : floor(t + 0.5);
    *frac = (float)(subpixel ? t - whole : 0.0);
    return (int)whole;
}

// Rounds of the regions' labelling (glare_generator.cpp ms_glare_label_round) for a w x h
// image's regions to settle: each round follows the labels twice.
static inline int ms_regions_rounds(int w, int h) {
    int rounds = 4;
    for (int n = w > h ? w : h; n > 1; n /= 2)
        rounds += 2;
    return rounds;
}
