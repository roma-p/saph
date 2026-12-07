// The Emboss family: the Source lit as a relief of bumps (the luma of the Bumps input, else
// the Source's), the light at the Light Dir point (src/halide/emboss.h, emboss_generator.cpp):
//   - MS_Emboss: shade = 1 - |d| / (W / 2) - 0.01 x gain x (slope . d), d the light's offset
//     from the frame's centre (pixels), W the frame's width; result = Source x shade x
//     Brightness x Light Color
//   - MS_EmbossShiny: the surface's normal n = normalize(-k slope, 1) (k = gain x W / 200),
//     the light l = normalize(d, W / 4); result = (Source x max(n.l, 0) + Hilight Brightness x
//     max(2 (n.l) n_z - l_z, 0)^(8 / Hilight Size)) x Brightness x Light Color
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
    BLUR_MASK,
    INVERT_MASK,
    MASK_USE,
    SHOW_LIGHT_DIR,
};

// The family's table: Bumps Smooth `smooth` and Hilight Brightness `hilight` by default; the
// highlight's parameters hidden without one (`shiny` 0).
#define EMBOSS_PARAMS(smooth, hilight, shiny)                                                      \
    {                                                                                              \
        [LIGHT_DIR] = {.type = MS_PARAM_POINT,                                                     \
                       .name = "light_dir",                                                        \
                       .label = "Light Dir",                                                       \
                       .hint = "Where the light comes from: its direction and height (at the "     \
                               "centre: straight above).",                                         \
                       .def = 0.25},                                                               \
        [LIGHT_DIR_Y] = {.type = MS_PARAM_POINT_Y, .name = "light_dir_y", .def = 0.740733},        \
        [BRIGHTNESS] = {.type = MS_PARAM_DOUBLE,                                                   \
                        .name = "brightness",                                                      \
                        .label = "Brightness",                                                     \
                        .hint = "Scales the brightness of the result.",                            \
                        .def = 1.0,                                                                \
                        .min = 0.0,                                                                \
                        .max = MS_UNBOUNDED,                                                       \
                        .display_max = 5.0},                                                       \
        MS_COLOUR(LIGHT_COLOR, "light_color", "Light Color", "The color of the light."),           \
        MS_RELATIVE(BUMPS_SCALE, "bumps_scale", "Bumps Scale", "The height of the bumps.", 1.0),   \
        MS_FRACTION(BUMPS_THRESHOLD, "bumps_threshold", "Bumps Threshold",                         \
                    "Bumps darker than this are flattened.", 0.0),                                 \
        MS_WIDTH(BUMPS_SMOOTH, "bumps_smooth", "Bumps Smooth",                                     \
                 "Blurs the bumps: smoother, rounder bumps.", (smooth), 0.1),                      \
        [SUBPIXEL_SMOOTH] = {.type = MS_PARAM_BOOL,                                                \
                             .name = "subpixel_smooth",                                            \
                             .label = "Subpixel Smooth",                                           \
                             .hint = "Bumps Smooth between whole pixels, for smooth animation.",   \
                             .def = 1.0},                                                          \
        [HILIGHT_BRIGHTNESS] = {.type = MS_PARAM_DOUBLE,                                           \
                                .name = "hilight_brightness",                                      \
                                .label = "Hilight Brightness",                                     \
                                .hint = "The brightness of the shiny highlights.",                 \
                                .def = (hilight),                                                  \
                                .min = 0.0,                                                        \
                                .max = MS_UNBOUNDED,                                               \
                                .display_max = 1.0,                                                \
                                .hidden = !(shiny)},                                               \
        [HILIGHT_SIZE] = {.type = MS_PARAM_DOUBLE,                                                 \
                          .name = "hilight_size",                                                  \
                          .label = "Hilight Size",                                                 \
                          .hint = "The size of the highlights (larger: wider, softer).",           \
                          .def = 0.5,                                                              \
                          .min = 0.01,                                                             \
                          .max = MS_UNBOUNDED,                                                     \
                          .display_min = 0.1,                                                      \
                          .display_max = 5.0,                                                      \
                          .hidden = !(shiny)},                                                     \
        [BLUR_MASK] = MS_PARAM_BLUR_MASK(0.0, 0.5),                                                \
        [INVERT_MASK] = MS_PARAM_INVERT_MASK("Use the black areas of the Mask."),                  \
        [MASK_USE] = MS_PARAM_MASK_USE,                                                            \
        MS_SHOW(SHOW_LIGHT_DIR, "ShowLightDir", "Show Light Dir"),                                 \
    }

static const MsParam emboss_params[] = EMBOSS_PARAMS(0.0, 0.8, 0);
static const MsParam shiny_params[] = EMBOSS_PARAMS(0.00125, 0.8, 1);

// One render: images and settings of the kernels (src/halide/emboss_generator.cpp,
// mask_generator.cpp).
typedef struct {
    MsKernel kernel;
    MsImage *source, *bumps, *output;
    MsMask *mask;
    float threshold;
    int nx, ny;
    float fx, fy, gain, dx, dy, frame, colour[3], hilight, exponent;
} Job;

static int run(MsApi api, void *user) {
    const Job *j = user;
    const int status = ms_mask_run(j->mask, api);
    if (status != 0)
        return status;
    return MS_KERNEL(j->kernel, api, MS_IMAGE("source", j->source), MS_IMAGE("bumps", j->bumps),
                     MS_IMAGE("mask_value", &j->mask->value), MS_FLOAT("threshold", j->threshold),
                     MS_INT("nx", j->nx), MS_INT("ny", j->ny), MS_FLOAT("fx", j->fx),
                     MS_FLOAT("fy", j->fy), MS_FLOAT("gain", j->gain), MS_FLOAT("dx", j->dx),
                     MS_FLOAT("dy", j->dy), MS_FLOAT("frame", j->frame),
                     MS_FLOAT("gain_r", j->colour[0]), MS_FLOAT("gain_g", j->colour[1]),
                     MS_FLOAT("gain_b", j->colour[2]), MS_FLOAT("hilight", j->hilight),
                     MS_FLOAT("exponent", j->exponent), MS_IMAGE("output", j->output));
}

static int render_with(const MsRender *r, MsKernel kernel) {
    const double *v = r->values;
    MsImage source, bumps, output;
    ms_input_image(&source, r, SOURCE);
    ms_output_image(&output, r);
    const size_t floats[] = {ms_mask_floats(r, MASK)};
    float *block = malloc(ms_parts_size(floats, ARRAY_SIZE(floats))), *part[ARRAY_SIZE(floats)];
    if (!block)
        return ms_out_of_memory(r);
    ms_parts(block, floats, ARRAY_SIZE(floats), part);
    MsMask mask;
    ms_mask_init(&mask, r, MASK, SOURCE, &source, part[0], v[MASK_USE], v[INVERT_MASK],
                 v[BLUR_MASK]);
    const double smooth = v[BUMPS_SMOOTH] > 0 ? v[BUMPS_SMOOTH] : 0.0;
    const double frame = r->frame_width > 1 ? r->frame_width : 1.0;
    Job j = {.kernel = kernel,
             .source = &source,
             .bumps = ms_input_or(&bumps, r, BUMPS, r->connected[BUMPS], &source, SOURCE),
             .output = &output,
             .mask = &mask,
             .threshold = (float)v[BUMPS_THRESHOLD],
             .gain = (float)(v[BUMPS_SCALE] * (1.0 + 80.0 * smooth / frame)),
             .dx = (float)(v[LIGHT_DIR] - 0.5 * r->frame_width),
             .dy = (float)(v[LIGHT_DIR_Y] - 0.5 * r->frame_height),
             .frame = (float)frame,
             .hilight = (float)v[HILIGHT_BRIGHTNESS],
             .exponent = (float)(8.0 / fmax(v[HILIGHT_SIZE], 0.01))};
    j.nx = j.ny = ms_whole_pixels(smooth, v[SUBPIXEL_SMOOTH] != 0, &j.fx);
    j.fy = j.fx;
    for (int c = 0; c < 3; ++c)
        j.colour[c] = (float)(v[BRIGHTNESS] * v[LIGHT_COLOR + c]);
    // Inputs uploaded to the GPU: the Source, the Bumps (or the Source again: uploaded once),
    // and the Mask or the one mask value.
    MsImage *const inputs[] = {&source, j.bumps, mask.input};
    MsImage *const between[] = {ms_mask_between(&mask)}; // made on the GPU from the Mask
    const int ok = ms_run(run, &j, inputs, ARRAY_SIZE(inputs), between, ARRAY_SIZE(between),
                          &output, r->info, r->err, r->err_size);
    free(block);
    return ok;
}

static int render_emboss(const MsRender *r) { return render_with(r, MS_K_EMBOSS); }
static int render_shiny(const MsRender *r) { return render_with(r, MS_K_EMBOSS_SHINY); }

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
