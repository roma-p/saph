// The Emboss family: the Source lit as a relief of bumps (the luma of the Bumps input, else
// the Source's), the light at the Light Dir point (src/halide/emboss.h, emboss_generator.cpp):
//   - MS_Emboss: shade = 1 - |d| / (W / 2) - 0.01 x gain x (slope . d), d the light's offset
//     from the frame's centre (pixels), W the frame's width; result = Source x shade x
//     Brightness x Light Color
//   - MS_EmbossShiny: the surface's normal n = normalize(-k slope, 1) (k = gain x W / 200),
//     the light l = normalize(d, W / 4); result = (Source x max(n.l, 0) + Hilight Brightness x
//     max(2 (n.l) n_z - l_z, 0)^(8 / Hilight Size)) x Brightness x Light Color
//   - MS_EmbossDistort: EmbossShiny's light on the Source warped by the bumps (as MS_Distort
//     by its Lens: warp.h, Wrap X / Y, Filter, the Crops), read at p + Distort Amount x gain x
//     W^2 / 400 x slope (2 pixels apart), rounded to 1/256 pixel; the Filter's level of
//     detail: of 1 + the footprint (MS_Distort's: of the footprint)
//   - MS_EmbossGlass: the same, the warp in Steps colours from red to blue: step i (p = i /
//     (Steps - 1)) at -Warp Red x (1 - p) + Warp Blue x p times the shift (rounded to 1/256
//     pixel), in the unit colour (sqrt((1 - 2p) / (1 - p)), sqrt(p / (1 - p)), 0) up to p =
//     1/2, its mirror (green to blue) after; each channel's weights summing to 1
// gain = Bumps Scale x (1 + 80 x Bumps Smooth / W). The mask scales the bumps and mixes the
// result over the Source; alpha unchanged.
//
// The effects share one parameter table (the family's, in the reference's order), each
// hiding those it has not: their values stay where every render reads them.

#include <math.h>
#include <stdlib.h>

#include "common/defines.h"
#include "common/effect.h"
#include "common/mask.h"
#include "effects/input.h"
#include "effects/mask_input.h"
#include "effects/pixels.h"
#include "effects/warp.h"
#include "engine/engine.h"

// Inputs: clip, label in the host, value where there is no image, optional, mask.
static const MsClip clips[] = {
    {"Source", "Source", 0.0f, 0, 0},
    {"Bumps", "Bumps", 0.0f, 1, 0},
    {"Mask", "Mask", 0.0f, 1, 1},
};
enum { SOURCE, BUMPS, MASK };

enum {
    LIGHT_DIR,
    LIGHT_DIR_Y,
    BRIGHTNESS,
    LIGHT_COLOR, // and its green and blue
    BUMPS_SCALE = LIGHT_COLOR + 3,
    BUMPS_THRESHOLD,
    BUMPS_SMOOTH,
    SUBPIXEL_SMOOTH,
    HILIGHT_BRIGHTNESS,
    HILIGHT_SIZE,
    DISTORT_AMOUNT,
    FILTER,
    WRAP_X,
    WRAP_Y,
    WARP_RED,
    WARP_BLUE,
    STEPS,
    BLUR_MASK,
    INVERT_MASK,
    MASK_USE,
    CROP_LEFT,
    CROP_RIGHT,
    CROP_TOP,
    CROP_BOTTOM,
    SHOW_LIGHT_DIR,
};

// The effects of the family: what each has.
enum { KIND_EMBOSS, KIND_SHINY, KIND_DISTORT, KIND_GLASS };
#define MAX_STEPS 64 // Glass's Steps, at most

// The parameters the family's effects share (MsParam initializers at index `id`).
#define LIGHT_DIR_PARAM(id, x, y)                                                                  \
    [id] = {.type = MS_PARAM_POINT,                                                                \
            .name = "light_dir",                                                                   \
            .label = "Light Dir",                                                                  \
            .hint = "Where the light comes from: its direction and height (at the centre: "        \
                    "straight above).",                                                            \
            .def = (x)},                                                                           \
    [(id) + 1] = {.type = MS_PARAM_POINT_Y, .name = "light_dir_y", .def = (y)}
#define BRIGHTNESS_PARAM(id)                                                                       \
    [id] = {.type = MS_PARAM_DOUBLE,                                                               \
            .name = "brightness",                                                                  \
            .label = "Brightness",                                                                 \
            .hint = "Scales the brightness of the result.",                                        \
            .def = 1.0,                                                                            \
            .min = 0.0,                                                                            \
            .max = MS_UNBOUNDED,                                                                   \
            .display_max = 5.0}
#define LIGHT_COLOR_PARAM(id) MS_COLOUR(id, "light_color", "Light Color", "The color of the light.")
#define BUMPS_SCALE_PARAM(id, def_, dm)                                                            \
    [id] = {.type = MS_PARAM_DOUBLE,                                                               \
            .name = "bumps_scale",                                                                 \
            .label = "Bumps Scale",                                                                \
            .hint = "The height of the bumps.",                                                    \
            .def = (def_),                                                                         \
            .min = 0.0,                                                                            \
            .max = MS_UNBOUNDED,                                                                   \
            .display_max = (dm)}
#define BUMPS_THRESHOLD_PARAM(id)                                                                  \
    MS_FRACTION(id, "bumps_threshold", "Bumps Threshold", "Lower bumps than this are flattened.",  \
                0.0)
#define BUMPS_SMOOTH_PARAM(id, def_, dm)                                                           \
    MS_WIDTH(id, "bumps_smooth", "Bumps Smooth", "Blurs the bumps: smoother, rounder bumps.",      \
             (def_), (dm))
#define HILIGHT_BRIGHTNESS_PARAM(id, def_, hide)                                                   \
    [id] = {.type = MS_PARAM_DOUBLE,                                                               \
            .name = "hilight_brightness",                                                          \
            .label = "Hilight Brightness",                                                         \
            .hint = "The brightness of the shiny highlights.",                                     \
            .def = (def_),                                                                         \
            .min = 0.0,                                                                            \
            .max = MS_UNBOUNDED,                                                                   \
            .display_max = 1.0,                                                                    \
            .hidden = (hide)}
#define HILIGHT_SIZE_PARAM(id, hide)                                                               \
    [id] = {.type = MS_PARAM_DOUBLE,                                                               \
            .name = "hilight_size",                                                                \
            .label = "Hilight Size",                                                               \
            .hint = "The size of the highlights (larger: wider, softer).",                         \
            .def = 0.5,                                                                            \
            .min = 0.01,                                                                           \
            .max = MS_UNBOUNDED,                                                                   \
            .display_min = 0.1,                                                                    \
            .display_max = 5.0,                                                                    \
            .hidden = (hide)}

// The family's table for effect `kind` (KIND_*): Bumps Smooth `smooth` and Hilight Brightness
// `hilight` by default; what it has not hidden.
#define EMBOSS_PARAMS(kind, smooth, hilight)                                                       \
    {                                                                                              \
        LIGHT_DIR_PARAM(LIGHT_DIR, 0.25, 0.740733),                                                \
        BRIGHTNESS_PARAM(BRIGHTNESS),                                                              \
        LIGHT_COLOR_PARAM(LIGHT_COLOR),                                                            \
        BUMPS_SCALE_PARAM(BUMPS_SCALE, 1.0, 5.0),                                                  \
        BUMPS_THRESHOLD_PARAM(BUMPS_THRESHOLD),                                                    \
        BUMPS_SMOOTH_PARAM(BUMPS_SMOOTH, (smooth), 0.1),                                           \
        [SUBPIXEL_SMOOTH] = {.type = MS_PARAM_BOOL,                                                \
                             .name = "subpixel_smooth",                                            \
                             .label = "Subpixel Smooth",                                           \
                             .hint = "Bumps Smooth between whole pixels, for smooth animation.",   \
                             .def = 1.0},                                                          \
        HILIGHT_BRIGHTNESS_PARAM(HILIGHT_BRIGHTNESS, (hilight), (kind) == KIND_EMBOSS),            \
        HILIGHT_SIZE_PARAM(HILIGHT_SIZE, (kind) == KIND_EMBOSS),                                   \
        [DISTORT_AMOUNT] = {.type = MS_PARAM_DOUBLE,                                               \
                            .name = "distort_amount",                                              \
                            .label = "Distort Amount",                                             \
                            .hint =                                                                \
                                "How far the bumps move the Source (negative: the other way).",    \
                            .def = 1.0,                                                            \
                            .display_min = -2.0,                                                   \
                            .display_max = 2.0,                                                    \
                            .hidden = (kind) < KIND_DISTORT},                                      \
        [FILTER] = MS_PARAM_WARP_FILTER((kind) < KIND_DISTORT),                                    \
        [WRAP_X] = MS_PARAM_WRAP_X((kind) < KIND_DISTORT),                                         \
        [WRAP_Y] = MS_PARAM_WRAP_Y((kind) < KIND_DISTORT),                                         \
        [WARP_RED] = {.type = MS_PARAM_DOUBLE,                                                     \
                      .name = "warp_red",                                                          \
                      .label = "Warp Red",                                                         \
                      .hint = "How far red moves the other way: the colours' spread.",             \
                      .def = 0.5,                                                                  \
                      .display_min = -5.0,                                                         \
                      .display_max = 5.0,                                                          \
                      .hidden = (kind) != KIND_GLASS},                                             \
        [WARP_BLUE] = {.type = MS_PARAM_DOUBLE,                                                    \
                       .name = "warp_blue",                                                        \
                       .label = "Warp Blue",                                                       \
                       .hint = "How far blue moves.",                                              \
                       .def = 1.0,                                                                 \
                       .display_min = -5.0,                                                        \
                       .display_max = 5.0,                                                         \
                       .hidden = (kind) != KIND_GLASS},                                            \
        [STEPS] = {.type = MS_PARAM_DOUBLE,                                                        \
                   .name = "steps",                                                                \
                   .label = "Steps",                                                               \
                   .hint = "How many colours from red to blue (more: smoother, slower).",          \
                   .def = 5.0,                                                                     \
                   .min = 3.0,                                                                     \
                   .max = MAX_STEPS,                                                               \
                   .display_min = 3.0,                                                             \
                   .display_max = 20.0,                                                            \
                   .hidden = (kind) != KIND_GLASS},                                                \
        [BLUR_MASK] = MS_PARAM_BLUR_MASK(0.0, 0.5),                                                \
        [INVERT_MASK] = MS_PARAM_INVERT_MASK("Use the black areas of the Mask."),                  \
        [MASK_USE] = MS_PARAM_MASK_USE,                                                            \
        [CROP_LEFT] = MS_PARAM_CROP_LEFT((kind) < KIND_DISTORT),                                   \
        [CROP_RIGHT] = MS_PARAM_CROP_RIGHT((kind) < KIND_DISTORT),                                 \
        [CROP_TOP] = MS_PARAM_CROP_TOP((kind) < KIND_DISTORT),                                     \
        [CROP_BOTTOM] = MS_PARAM_CROP_BOTTOM((kind) < KIND_DISTORT),                               \
        MS_SHOW(SHOW_LIGHT_DIR, "ShowLightDir", "Show Light Dir"),                                 \
    }

static const MsParam emboss_params[] = EMBOSS_PARAMS(KIND_EMBOSS, 0.0, 0.8);
static const MsParam shiny_params[] = EMBOSS_PARAMS(KIND_SHINY, 0.00125, 0.8);
static const MsParam distort_params[] = EMBOSS_PARAMS(KIND_DISTORT, 0.0125, 0.5);
static const MsParam glass_params[] = EMBOSS_PARAMS(KIND_GLASS, 0.0125, 0.5);

// One render: images and settings of the kernels (src/halide/emboss_generator.cpp,
// mask_generator.cpp; the warps': distort_generator.cpp's levels).
typedef struct {
    int kind; // KIND_*
    MsImage *source, *bumps, *output;
    MsMask *mask;
    float threshold;
    int nx, ny;
    float fx, fy, gain, dx, dy, frame, colour[3], hilight, exponent;
    // The warps (KIND_DISTORT, KIND_GLASS): the shift, the largest footprints, the Filter's
    // levels, the warped Source; the steps (f and RGB weights each, ms_emboss_warp)
    MsImage *shift, *largest, *levels, *warped, *steps;
    int step_count, filter, wrap_x, wrap_y;
    float amount, largest_f, crop_l, crop_r, crop_b, crop_t;
} Job;

// The Source warped by the bumps (the warps): their shift, the Filter's levels, the steps.
static int run_warp(MsApi api, const Job *j) {
    int status =
        MS_KERNEL(MS_K_EMBOSS_SHIFT, api, MS_IMAGE("bumps", j->bumps),
                  MS_IMAGE("mask_value", &j->mask->value), MS_FLOAT("threshold", j->threshold),
                  MS_INT("nx", j->nx), MS_INT("ny", j->ny), MS_FLOAT("fx", j->fx),
                  MS_FLOAT("fy", j->fy), MS_FLOAT("amount", j->amount), MS_IMAGE("shift", j->shift),
                  MS_IMAGE("largest", j->largest));
    MsImage *levels = j->source;
    int levels_x = 1, levels_y = 1;
    if (status == 0 && j->filter) {
        // (the largest footprints x the largest step: its levels of detail, distort.h)
        status = halide_copy_to_host(NULL, &j->largest->b);
        const float *largest = (const float *)j->largest->b.host;
        if (status == 0)
            status = ms_warp_make_levels(
                api, j->source, j->levels, log2(1.0 + j->largest_f * largest[0]),
                log2(1.0 + j->largest_f * largest[1]), (int)j->source->b.dim[0].extent,
                (int)j->source->b.dim[1].extent, &levels_x, &levels_y);
        levels = j->levels;
    }
    if (status != 0)
        return status;
    return MS_KERNEL(
        MS_K_EMBOSS_WARP, api, MS_IMAGE("source", j->source), MS_IMAGE("shift", j->shift),
        MS_IMAGE("levels", levels), MS_IMAGE("steps", j->steps), MS_INT("count", j->step_count),
        MS_INT("filter", j->filter), MS_INT("levels_x", levels_x), MS_INT("levels_y", levels_y),
        MS_INT("wrap_x", j->wrap_x), MS_INT("wrap_y", j->wrap_y), MS_FLOAT("crop_l", j->crop_l),
        MS_FLOAT("crop_r", j->crop_r), MS_FLOAT("crop_b", j->crop_b), MS_FLOAT("crop_t", j->crop_t),
        MS_IMAGE("output", j->warped));
}

static int run(MsApi api, void *user) {
    const Job *j = user;
    int status = ms_mask_run(j->mask, api);
    if (status == 0 && j->kind >= KIND_DISTORT)
        status = run_warp(api, j);
    if (status != 0)
        return status;
    return MS_KERNEL(j->kind == KIND_EMBOSS ? MS_K_EMBOSS : MS_K_EMBOSS_SHINY, api,
                     MS_IMAGE("source", j->kind >= KIND_DISTORT ? j->warped : j->source),
                     MS_IMAGE("base", j->source), MS_IMAGE("bumps", j->bumps),
                     MS_IMAGE("mask_value", &j->mask->value), MS_FLOAT("threshold", j->threshold),
                     MS_INT("nx", j->nx), MS_INT("ny", j->ny), MS_FLOAT("fx", j->fx),
                     MS_FLOAT("fy", j->fy), MS_FLOAT("gain", j->gain), MS_FLOAT("dx", j->dx),
                     MS_FLOAT("dy", j->dy), MS_FLOAT("frame", j->frame),
                     MS_FLOAT("gain_r", j->colour[0]), MS_FLOAT("gain_g", j->colour[1]),
                     MS_FLOAT("gain_b", j->colour[2]), MS_FLOAT("hilight", j->hilight),
                     MS_FLOAT("exponent", j->exponent), MS_IMAGE("output", j->output));
}

// The warp's steps (4 floats each: f, then the red, green and blue weights): Distort, one,
// the shift itself; Glass, `count` from red to blue (see the top). Returns the largest |f|.
static float make_steps(int kind, const double *v, int count, float *steps) {
    if (kind == KIND_DISTORT) {
        steps[0] = steps[1] = steps[2] = steps[3] = 1.0f;
        return 1.0f;
    }
    double sum[3] = {0.0, 0.0, 0.0}, colour[MAX_STEPS][3], largest = 0.0;
    for (int i = 0; i < count; ++i) {
        const double p = (double)i / (count - 1);
        // (unit colours: red to green up to p = 1/2, green to blue after)
        const double lo = p <= 0.5 ? sqrt(fmax(1.0 - 2.0 * p, 0.0) / (1.0 - p)) : 0.0;
        const double mid = p <= 0.5 ? sqrt(p / (1.0 - p)) : sqrt((1.0 - p) / p);
        const double hi = p <= 0.5 ? 0.0 : sqrt(fmax(2.0 * p - 1.0, 0.0) / p);
        colour[i][0] = lo, colour[i][1] = mid, colour[i][2] = hi;
        const double f = -v[WARP_RED] * (1.0 - p) + v[WARP_BLUE] * p;
        steps[4 * i] = (float)f;
        largest = fmax(largest, fabs(f));
        for (int c = 0; c < 3; ++c)
            sum[c] += colour[i][c];
    }
    for (int i = 0; i < count; ++i)
        for (int c = 0; c < 3; ++c)
            steps[4 * i + 1 + c] = (float)(colour[i][c] / sum[c]);
    return (float)largest;
}

static int render_with(const MsRender *r, int kind) {
    const double *v = r->values;
    const int width = r->width, height = r->height;
    const int warps = kind >= KIND_DISTORT;
    const int count =
        kind == KIND_GLASS ? (int)fmin(fmax(floor(v[STEPS]), 3.0), (double)MAX_STEPS) : 1;
    const int filter = warps && v[FILTER] != 0;
    MsImage source, bumps, output, shift, largest, levels, warped, steps;
    ms_input_image(&source, r, SOURCE);
    ms_output_image(&output, r);
    // Between the kernels: the mask value; the warps' shift (4 values per pixel), warped
    // Source, steps, the Filter's levels (at most 4 times the image, sized by run_warp).
    const size_t pixels = (size_t)width * height * 4;
    const size_t floats[] = {ms_mask_floats(r, MASK), warps ? pixels : 0, warps ? pixels : 0,
                             (size_t)count * 4, filter ? ms_warp_levels_floats(width, height) : 0};
    float *block = malloc(ms_parts_size(floats, ARRAY_SIZE(floats))), *part[ARRAY_SIZE(floats)];
    if (!block)
        return ms_out_of_memory(r);
    ms_parts(block, floats, ARRAY_SIZE(floats), part);
    float largest_footprints[2] = {0.0f, 0.0f};
    MsMask mask;
    ms_mask_init(&mask, r, MASK, SOURCE, &source, part[0], v[MASK_USE], v[INVERT_MASK],
                 v[BLUR_MASK]);
    const double smooth = v[BUMPS_SMOOTH] > 0 ? v[BUMPS_SMOOTH] : 0.0;
    const double frame = r->frame_width > 1 ? r->frame_width : 1.0;
    const double gain = v[BUMPS_SCALE] * (1.0 + 80.0 * smooth / frame);
    Job j = {.kind = kind,
             .source = &source,
             .bumps = ms_input_or(&bumps, r, BUMPS, r->connected[BUMPS], &source, SOURCE),
             .output = &output,
             .mask = &mask,
             .threshold = (float)v[BUMPS_THRESHOLD],
             .gain = (float)gain,
             .dx = (float)(v[LIGHT_DIR] - 0.5 * r->frame_width),
             .dy = (float)(v[LIGHT_DIR_Y] - 0.5 * r->frame_height),
             .frame = (float)frame,
             .hilight = (float)v[HILIGHT_BRIGHTNESS],
             .exponent = (float)(8.0 / fmax(v[HILIGHT_SIZE], 0.01)),
             .shift = &shift,
             .largest = &largest,
             .levels = &levels,
             .warped = &warped,
             .steps = &steps,
             .step_count = count,
             .filter = filter,
             .wrap_x = (int)v[WRAP_X],
             .wrap_y = (int)v[WRAP_Y],
             // (pixels of shift per unit of slope, 2 pixels apart)
             .amount = (float)(v[DISTORT_AMOUNT] * gain * frame * frame / 400.0),
             .crop_l = (float)v[CROP_LEFT],
             .crop_r = (float)v[CROP_RIGHT],
             .crop_b = (float)v[CROP_BOTTOM],
             .crop_t = (float)v[CROP_TOP]};
    j.nx = j.ny = ms_whole_pixels(smooth, v[SUBPIXEL_SMOOTH] != 0, &j.fx);
    j.fy = j.fx;
    for (int c = 0; c < 3; ++c)
        j.colour[c] = (float)(v[BRIGHTNESS] * v[LIGHT_COLOR + c]);
    if (warps) {
        ms_image(&shift, part[1], (ptrdiff_t)width * 4, width, height, 4);
        ms_image(&warped, part[2], (ptrdiff_t)width * 4, width, height, 4);
        ms_image(&steps, part[3], 4, 4, count, 1);
        ms_image(&levels, part[4], 4, 1, 1, 4); // sized by run_warp
        ms_image(&largest, largest_footprints, 2, 2, 1, 1);
        largest.b.dimensions = 1;
        j.largest_f = make_steps(kind, v, count, part[3]);
    }
    // Inputs uploaded to the GPU: the Source, the Bumps (or the Source again: uploaded once),
    // the Mask or the one mask value, the steps.
    MsImage *const inputs[] = {&source, j.bumps, mask.input, warps ? &steps : NULL};
    MsImage *const between[] = {ms_mask_between(&mask), warps ? &shift : NULL,
                                warps ? &largest : NULL, warps ? &warped : NULL,
                                filter ? &levels : NULL};
    const int ok = ms_run(run, &j, inputs, ARRAY_SIZE(inputs), between, ARRAY_SIZE(between),
                          &output, r->info, r->err, r->err_size);
    free(block);
    return ok;
}

static int render_emboss(const MsRender *r) { return render_with(r, KIND_EMBOSS); }
static int render_shiny(const MsRender *r) { return render_with(r, KIND_SHINY); }
static int render_distort(const MsRender *r) { return render_with(r, KIND_DISTORT); }
static int render_glass(const MsRender *r) { return render_with(r, KIND_GLASS); }

// ---------------------------------------------------------------- MS_TextureNoiseEmboss

// A relief of noise lit as EmbossShiny's in the Surface Color, combined with the Bg:
// heights 0.5 + 0.5 x fbm of Perlin noise (persistence 1/2), its lattice W / (2 Frequency)
// pixels apart (W / (2 Frequency x Frequency Rel X) along x), the octaves down to a lattice
// FINEST pixels apart at least; the bumps those heights x HEIGHT / (Frequency x Frequency Rel
// X) (its slopes the same at every frequency and size); their slope's gain Bumps Scale alone
// (Bumps Smooth does not raise it, unlike the other effects').
#define HEIGHT 18.24
#define FINEST 3.0
static const MsClip texture_clips[] = {
    {"Bg", "Bg", 0.0f, 0, 0},
    {"Mask", "Mask", 0.0f, 1, 1},
};
enum { BG, TEXTURE_MASK };
static const char *const combines[] = {"Texture Only", "Mult",       "Add",
                                       "Screen",       "Difference", "Overlay"};
enum {
    T_FREQUENCY,
    T_FREQUENCY_REL_X,
    T_OCTAVES,
    T_SEED,
    T_BUMPS_SCALE,
    T_BUMPS_THRESHOLD,
    T_BUMPS_SMOOTH,
    T_SHIFT_X,
    T_SHIFT_Y,
    T_LIGHT_DIR,
    T_LIGHT_DIR_Y,
    T_HILIGHT_BRIGHTNESS,
    T_HILIGHT_SIZE,
    T_BRIGHTNESS,
    T_SURFACE_COLOR, // and its green and blue
    T_LIGHT_COLOR = T_SURFACE_COLOR + 3,
    T_BG_BRIGHTNESS = T_LIGHT_COLOR + 3,
    T_COMBINE,
    T_MASK_USE,
    T_BLUR_MASK,
    T_INVERT_MASK,
    T_SHOW_LIGHT_DIR,
};
static const MsParam texture_params[] = {
    [T_FREQUENCY] = {.type = MS_PARAM_DOUBLE,
                     .name = "frequency",
                     .label = "Frequency",
                     .hint = "How many bumps across the frame (higher: smaller).",
                     .def = 2.0,
                     .min = 0.01,
                     .max = MS_UNBOUNDED,
                     .display_min = 0.5,
                     .display_max = 50.0},
    [T_FREQUENCY_REL_X] = {.type = MS_PARAM_DOUBLE,
                           .name = "frequency_rel_x",
                           .label = "Frequency Rel X",
                           .hint = "Scales the horizontal frequency.",
                           .def = 1.5,
                           .min = 0.01,
                           .max = MS_UNBOUNDED,
                           .display_min = 0.1,
                           .display_max = 10.0},
    [T_OCTAVES] = {.type = MS_PARAM_DOUBLE,
                   .name = "octaves",
                   .label = "Octaves",
                   .hint = "How many layers of finer bumps.",
                   .def = 5.0,
                   .min = 1.0,
                   .max = 10.0,
                   .display_min = 1.0,
                   .display_max = 10.0},
    [T_SEED] = {.type = MS_PARAM_DOUBLE,
                .name = "seed",
                .label = "Seed",
                .hint = "Another pattern of bumps for each value.",
                .def = 0.23,
                .display_max = 5.0},
    BUMPS_SCALE_PARAM(T_BUMPS_SCALE, 2.5, 10.0),
    BUMPS_THRESHOLD_PARAM(T_BUMPS_THRESHOLD),
    BUMPS_SMOOTH_PARAM(T_BUMPS_SMOOTH, 0.0, 0.05),
    [T_SHIFT_X] = {.type = MS_PARAM_WIDTH,
                   .name = "shift_x",
                   .label = "Shift X",
                   .hint = "Moves the bumps horizontally.",
                   .min = -MS_UNBOUNDED,
                   .max = MS_UNBOUNDED,
                   .display_min = -0.5,
                   .display_max = 0.5},
    [T_SHIFT_Y] = {.type = MS_PARAM_HEIGHT,
                   .name = "shift_y",
                   .label = "Shift Y",
                   .hint = "Moves the bumps vertically.",
                   .min = -MS_UNBOUNDED,
                   .max = MS_UNBOUNDED,
                   .display_min = -0.5,
                   .display_max = 0.5},
    LIGHT_DIR_PARAM(T_LIGHT_DIR, 0.694450, 0.720133),
    HILIGHT_BRIGHTNESS_PARAM(T_HILIGHT_BRIGHTNESS, 0.5, 0),
    HILIGHT_SIZE_PARAM(T_HILIGHT_SIZE, 0),
    BRIGHTNESS_PARAM(T_BRIGHTNESS),
    MS_COLOUR_OF(T_SURFACE_COLOR, "surface_color", "Surface Color", "The color of the surface.",
                 0.75),
    LIGHT_COLOR_PARAM(T_LIGHT_COLOR),
    MS_FRACTION(T_BG_BRIGHTNESS, "bg_brightness", "Bg Brightness",
                "Scales the Bg before the texture is combined with it.", 1.0),
    [T_COMBINE] = {.type = MS_PARAM_CHOICE,
                   .name = "combine",
                   .label = "Combine",
                   .hint = "How the texture is combined with the Bg.",
                   .def = 3,
                   .entries = combines,
                   .entry_count = ARRAY_SIZE(combines)},
    [T_MASK_USE] = MS_PARAM_MASK_USE,
    [T_BLUR_MASK] = MS_PARAM_BLUR_MASK(0.00625, 0.5),
    [T_INVERT_MASK] = MS_PARAM_INVERT_MASK("Use the black areas of the Mask."),
    MS_SHOW(T_SHOW_LIGHT_DIR, "ShowLightDir", "Show Light Dir"),
};

typedef struct {
    MsImage *bg, *output;
    MsMask *mask;
    const double *v;
    double frame, frame_height;
} TextureJob;

static int run_texture(MsApi api, void *user) {
    const TextureJob *j = user;
    const double *v = j->v;
    const int status = ms_mask_run(j->mask, api);
    if (status != 0)
        return status;
    const double w = j->frame, f = fmax(v[T_FREQUENCY], 0.01),
                 rel = fmax(v[T_FREQUENCY_REL_X], 0.01);
    const double smooth = v[T_BUMPS_SMOOTH] > 0 ? v[T_BUMPS_SMOOTH] : 0.0;
    float frac;
    const int whole = ms_whole_pixels(smooth, 1, &frac);
    // (the lattice along x and y: the finer one decides the octaves)
    const double cell = fmin(w / (2.0 * f * rel), w / (2.0 * f));
    const double finest = cell >= FINEST ? floor(log2(cell / FINEST)) + 1.0 : 1.0;
    const double octaves = fmin(fmin(fmax(floor(v[T_OCTAVES] + 0.5), 1.0), 10.0), finest);
    return MS_KERNEL(MS_K_TEXTURE_NOISE_EMBOSS, api, MS_IMAGE("bg", j->bg),
                     MS_IMAGE("mask_value", &j->mask->value), MS_FLOAT("freq_x", 2.0 * f * rel / w),
                     MS_FLOAT("freq_y", 2.0 * f / w), MS_FLOAT("shift_x", v[T_SHIFT_X]),
                     MS_FLOAT("shift_y", v[T_SHIFT_Y]), MS_FLOAT("seed", v[T_SEED]),
                     MS_INT("octaves", (int)octaves), MS_FLOAT("height", HEIGHT / (f * rel)),
                     MS_FLOAT("threshold", v[T_BUMPS_THRESHOLD]), MS_INT("nx", whole),
                     MS_INT("ny", whole), MS_FLOAT("fx", frac), MS_FLOAT("fy", frac),
                     MS_FLOAT("gain", v[T_BUMPS_SCALE]), MS_FLOAT("dx", v[T_LIGHT_DIR] - 0.5 * w),
                     MS_FLOAT("dy", v[T_LIGHT_DIR_Y] - 0.5 * j->frame_height), MS_FLOAT("frame", w),
                     MS_FLOAT("surface_r", v[T_SURFACE_COLOR]),
                     MS_FLOAT("surface_g", v[T_SURFACE_COLOR + 1]),
                     MS_FLOAT("surface_b", v[T_SURFACE_COLOR + 2]),
                     MS_FLOAT("gain_r", v[T_BRIGHTNESS] * v[T_LIGHT_COLOR]),
                     MS_FLOAT("gain_g", v[T_BRIGHTNESS] * v[T_LIGHT_COLOR + 1]),
                     MS_FLOAT("gain_b", v[T_BRIGHTNESS] * v[T_LIGHT_COLOR + 2]),
                     MS_FLOAT("hilight", v[T_HILIGHT_BRIGHTNESS]),
                     MS_FLOAT("exponent", 8.0 / fmax(v[T_HILIGHT_SIZE], 0.01)),
                     MS_FLOAT("bg_brightness", v[T_BG_BRIGHTNESS]),
                     MS_INT("combine", (int)v[T_COMBINE]), MS_IMAGE("output", j->output));
}

static int render_texture(const MsRender *r) {
    const double *v = r->values;
    MsImage bg, output;
    ms_input_image(&bg, r, BG);
    ms_output_image(&output, r);
    const size_t floats[] = {ms_mask_floats(r, TEXTURE_MASK)};
    float *block = malloc(ms_parts_size(floats, ARRAY_SIZE(floats))), *part[ARRAY_SIZE(floats)];
    if (!block)
        return ms_out_of_memory(r);
    ms_parts(block, floats, ARRAY_SIZE(floats), part);
    MsMask mask;
    ms_mask_init(&mask, r, TEXTURE_MASK, BG, &bg, part[0], v[T_MASK_USE], v[T_INVERT_MASK],
                 v[T_BLUR_MASK]);
    TextureJob j = {
        &bg, &output, &mask, v, r->frame_width > 1 ? r->frame_width : 1.0, r->frame_height};
    MsImage *const inputs[] = {&bg, mask.input};
    MsImage *const between[] = {ms_mask_between(&mask)};
    const int ok = ms_run(run_texture, &j, inputs, ARRAY_SIZE(inputs), between, ARRAY_SIZE(between),
                          &output, r->info, r->err, r->err_size);
    free(block);
    return ok;
}

// The viewer: the light, a sun at Light Dir.
static const MsOverlay overlay[] = {
    {.kind = MS_OVERLAY_SUN,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowLightDir",
     .point = "light_dir"},
};

const MsEffect ms_emboss_effect = {
    .id = MS_ID("Emboss"),
    .label = "MS_Emboss",
    .description = "Emboss: the Source as a relief lit from the side, its bumps its own luma "
                   "or another image's.",
    MS_CLIPS(clips),
    MS_PARAMS(emboss_params),
    .render = render_emboss,
    MS_OVERLAYS(overlay),
};

const MsEffect ms_embossshiny_effect = {
    .id = MS_ID("EmbossShiny"),
    .label = "MS_EmbossShiny",
    .description = "Shiny emboss: the Source as a relief lit from the side, with highlights.",
    MS_CLIPS(clips),
    MS_PARAMS(shiny_params),
    .render = render_shiny,
    MS_OVERLAYS(overlay),
};

const MsEffect ms_embossdistort_effect = {
    .id = MS_ID("EmbossDistort"),
    .label = "MS_EmbossDistort",
    .description = "Distorting emboss: the Source moved by its relief, lit, with highlights.",
    MS_CLIPS(clips),
    MS_PARAMS(distort_params),
    .render = render_distort,
    MS_OVERLAYS(overlay),
};

const MsEffect ms_embossglass_effect = {
    .id = MS_ID("EmbossGlass"),
    .label = "MS_EmbossGlass",
    .description = "Glass emboss: the Source seen through a relief of glass, its colours "
                   "spread from red to blue, lit, with highlights.",
    MS_CLIPS(clips),
    MS_PARAMS(glass_params),
    .render = render_glass,
    MS_OVERLAYS(overlay),
};

const MsEffect ms_texturenoiseemboss_effect = {
    .id = MS_ID("TextureNoiseEmboss"),
    .label = "MS_TextureNoiseEmboss",
    .description = "Texture noise emboss: a relief of noise, lit, with highlights, over the Bg.",
    MS_CLIPS(texture_clips),
    MS_PARAMS(texture_params),
    .render = render_texture,
    MS_OVERLAYS(overlay),
};
