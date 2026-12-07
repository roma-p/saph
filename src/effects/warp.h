// A Source warped by a shift per pixel (src/halide/distort.h), as MS_Distort and the Emboss
// family's warps do: their parameters (Wrap X / Y, Filter, the Crops), and the Filter's
// reduced copies (distort_generator.cpp's DistortLevels), read where the warp shrinks the
// image.

#pragma once

#include <stddef.h>

#include "common/effect.h"
#include "engine/engine.h"

// Wrap X / Y: what the warp reads beyond an edge (MS_WRAP_*).
enum { MS_WRAP_NO, MS_WRAP_TILE, MS_WRAP_REFLECT };
extern const char *const ms_wrap_entries[3];
// (hide: kept in scripts and presets, not shown; MsParam.hidden)
#define MS_PARAM_WRAP(n, l, h, hide)                                                               \
    {.type = MS_PARAM_CHOICE,                                                                      \
     .name = (n),                                                                                  \
     .label = (l),                                                                                 \
     .hint = (h),                                                                                  \
     .def = MS_WRAP_REFLECT,                                                                       \
     .entries = ms_wrap_entries,                                                                   \
     .entry_count = 3,                                                                             \
     .hidden = (hide)}
#define MS_PARAM_WRAP_X(hide)                                                                      \
    MS_PARAM_WRAP("wrap_x", "Wrap X",                                                              \
                  "What is shown when the warp reads beyond the left or right edge.", hide)
#define MS_PARAM_WRAP_Y(hide)                                                                      \
    MS_PARAM_WRAP("wrap_y", "Wrap Y",                                                              \
                  "What is shown when the warp reads beyond the top or bottom edge.", hide)
#define MS_PARAM_WARP_FILTER(hide)                                                                 \
    {.type = MS_PARAM_BOOL,                                                                        \
     .name = "filter",                                                                             \
     .label = "Filter",                                                                            \
     .hint = "Smooths the Source where the warp shrinks it, to avoid aliasing.",                   \
     .def = 1,                                                                                     \
     .hidden = (hide)}
// A Crop: the part of the Source the warp ignores on side `side` ("left", ...), a WIDTH (left,
// right) or HEIGHT (top, bottom) parameter.
#define MS_PARAM_CROP(type_, n, l, side, hide)                                                     \
    {.type = (type_),                                                                              \
     .name = (n),                                                                                  \
     .label = (l),                                                                                 \
     .hint = "Ignore this part of the Source " side ".",                                           \
     .min = 0.0,                                                                                   \
     .max = 1.0,                                                                                   \
     .display_max = 1.0,                                                                           \
     .hidden = (hide)}
#define MS_PARAM_CROP_LEFT(hide)                                                                   \
    MS_PARAM_CROP(MS_PARAM_WIDTH, "crop_left", "Crop Left", "on the left", hide)
#define MS_PARAM_CROP_RIGHT(hide)                                                                  \
    MS_PARAM_CROP(MS_PARAM_WIDTH, "crop_right", "Crop Right", "on the right", hide)
#define MS_PARAM_CROP_TOP(hide)                                                                    \
    MS_PARAM_CROP(MS_PARAM_HEIGHT, "crop_top", "Crop Top", "at the top", hide)
#define MS_PARAM_CROP_BOTTOM(hide)                                                                 \
    MS_PARAM_CROP(MS_PARAM_HEIGHT, "crop_bottom", "Crop Bottom", "at the bottom", hide)

#define MS_WARP_MAX_LEVELS 16 // reduced copies per axis, at most (distort.h MAX_LEVELS)

// Number of reduced copies along an axis of n pixels (down to 1 pixel).
int ms_warp_max_levels(int n);

// Size along an axis of `length` pixels of the image holding levels 0 to count - 1.
int ms_warp_levels_size(int length, int count);

// Floats of the largest image of levels a width x height Source may need (RGBA).
size_t ms_warp_levels_floats(int width, int height);

// The levels the largest level of detail (lod_x, lod_y) needs, capped by the image size:
// `levels` (floats for ms_warp_levels_floats) sized for them and made from `source` on `api`.
// Returns Halide's status, with the levels made along each axis in levels_x, levels_y.
int ms_warp_make_levels(MsApi api, MsImage *source, MsImage *levels, double lod_x, double lod_y,
                        int width, int height, int *levels_x, int *levels_y);
