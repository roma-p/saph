// MS_SoftFocus: a soft, glowing focus:
//   - B = the Source blurred: 3 box blurs (horizontal then vertical), mirrored borders, of
//     total radius Soft Width x Width Rel X / Y in pixels (Subpixel: the fraction kept, else
//     rounded; blur.h blur3_subpixel)
//   - v = sqrt(Source x B), towards B by Mix With Blurred, then towards the Source by Mix
//     With Source
//   - result = Brightness x v + Offset Darks x (1 - v), mixed over the Source through the
//     (blurred) Mask; alpha unchanged
// The widths are "normalised X" values, so hosts show them in pixels.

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
    {"Mask", "Mask", 0.0f, 1, 1},
};
enum { SOURCE, MASK };

enum {
    SOFT_WIDTH,
    REL_X,
    REL_Y,
    MIX_BLURRED,
    MIX_SOURCE,
    BRIGHTNESS,
    OFFSET_DARKS,
    SUBPIXEL,
    MASK_USE,
    BLUR_MASK,
    INVERT_MASK,
    SHOW_SOFT_WIDTH,
};
static const MsParam params[] = {
    MS_WIDTH(SOFT_WIDTH, "soft_width", "Soft Width", "The width of the softening blur.", 0.028,
             0.5),
    MS_RELATIVE(REL_X, "width_rel_x", "Width Rel X", "Scales the horizontal soft width.", 1.0),
    MS_RELATIVE(REL_Y, "width_rel_y", "Width Rel Y", "Scales the vertical soft width.", 1.0),
    MS_FRACTION(MIX_BLURRED, "mix_with_blurred", "Mix With Blurred",
                "Mixes the result towards the blurred Source.", 0.0),
    MS_FRACTION(MIX_SOURCE, "mix_with_source", "Mix With Source",
                "Mixes the result towards the Source.", 0.0),
    [BRIGHTNESS] = {.type = MS_PARAM_DOUBLE,
                    .name = "brightness",
                    .label = "Brightness",
                    .hint = "Scales the brightness of the result.",
                    .def = 1.0,
                    .min = 0.0,
                    .max = MS_UNBOUNDED,
                    .display_max = 5.0},
    [OFFSET_DARKS] = {.type = MS_PARAM_DOUBLE,
                      .name = "offset_darks",
                      .label = "Offset Darks",
                      .hint = "Adds this gray value to the darker regions of the result.",
                      .def = 0.0,
                      .min = -MS_UNBOUNDED,
                      .max = 1.0,
                      .display_min = -5.0,
                      .display_max = 1.0},
    [SUBPIXEL] = {.type = MS_PARAM_BOOL,
                  .name = "subpixel",
                  .label = "Subpixel",
                  .hint = "Soft widths between whole pixels, for smooth animation.",
                  .def = 1.0},
    [MASK_USE] = MS_PARAM_MASK_USE,
    [BLUR_MASK] = MS_PARAM_BLUR_MASK(0.00625, 0.5),
    [INVERT_MASK] = MS_PARAM_INVERT_MASK("Use the black areas of the Mask."),
    MS_SHOW(SHOW_SOFT_WIDTH, "ShowSoftWidth", "Show Soft Width"),
};

// One render: images and settings of the kernels (src/halide/softfocus_generator.cpp,
// mask_generator.cpp).
typedef struct {
    MsImage *source, *output;
    MsMask *mask;
    int nx, ny;   // the blur's total radii, whole pixels
    float fx, fy; // and the fraction past them
    float mix_blurred, mix_source, brightness, offset_darks;
} Job;

// The mask value (with a Mask), then the effect, on `api`.
static int run(MsApi api, void *user) {
    const Job *j = user;
    const int status = ms_mask_run(j->mask, api);
    if (status != 0)
        return status;
    return MS_KERNEL(MS_K_SOFTFOCUS, api, MS_IMAGE("source", j->source),
                     MS_IMAGE("mask_value", &j->mask->value), MS_INT("nx", j->nx),
                     MS_INT("ny", j->ny), MS_FLOAT("fx", j->fx), MS_FLOAT("fy", j->fy),
                     MS_FLOAT("mix_blurred", j->mix_blurred), MS_FLOAT("mix_source", j->mix_source),
                     MS_FLOAT("brightness", j->brightness),
                     MS_FLOAT("offset_darks", j->offset_darks), MS_IMAGE("output", j->output));
}

static int render(const MsRender *r) {
    const double *v = r->values;
    MsImage source, output;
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
    Job j = {.source = &source,
             .output = &output,
             .mask = &mask,
             .mix_blurred = (float)v[MIX_BLURRED],
             .mix_source = (float)v[MIX_SOURCE],
             .brightness = (float)v[BRIGHTNESS],
             .offset_darks = (float)v[OFFSET_DARKS]};
    j.nx = ms_whole_pixels(v[SOFT_WIDTH] * v[REL_X], v[SUBPIXEL] != 0, &j.fx);
    j.ny = ms_whole_pixels(v[SOFT_WIDTH] * v[REL_Y], v[SUBPIXEL] != 0, &j.fy);
    // Inputs uploaded to the GPU: the Source, and the Mask or the one mask value.
    MsImage *const inputs[] = {&source, mask.input};
    MsImage *const between[] = {ms_mask_between(&mask)}; // made on the GPU from the Mask
    const int ok = ms_run(run, &j, inputs, ARRAY_SIZE(inputs), between, ARRAY_SIZE(between),
                          &output, r->info, r->err, r->err_size);
    free(block);
    return ok;
}

// The viewer: Soft Width and Width Rel X and Y (its arrows).
static const MsOverlay overlay[] = {
    MS_OVERLAY_SIZED(MS_OVERLAY_ELLIPSE, "ShowSoftWidth", "soft_width", NULL, "width_rel_x",
                     "width_rel_y", 0.0, MS_OVERLAY_ORANGE),
    MS_OVERLAY_ARROWS("ShowSoftWidth", "soft_width", "width_rel_x", "width_rel_y", 0.0,
                      MS_OVERLAY_ORANGE),
};

const MsEffect ms_softfocus_effect = {
    .id = MS_ID("SoftFocus"),
    .label = "MS_SoftFocus",
    .description = "Soft focus: the Source with a soft glow from its own blur, darks kept.",
    MS_CLIPS(clips),
    MS_PARAMS(params),
    .render = render,
    MS_OVERLAYS(overlay),
};
