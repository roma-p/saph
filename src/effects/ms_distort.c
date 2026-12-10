// MS_Distort: warps the Source by the slopes of a Lens image. In Halide
// (src/halide/distort_generator.cpp), on the GPU when possible, on the CPU with Enable GPU
// off:
//   - lens = luma (5/16, 8/16, 3/16) of the Lens input (the Source when it is not
//     connected), blurred by Blur Lens (3-box blur) and then scaled by 1 + 80 x Blur Lens
//     (a fraction of the frame's width)
//   - shift = Amount x 0.005 x W x W x slope of the lens (central difference), W the
//     project width in pixels; Fine divides by 100; Amount Rel X/Y scale each axis,
//     then Rotate Warp Dir turns it counterclockwise; rounded to 1/256 pixel
//   - output pixel p = Source at p + shift; Wrap X/Y: No (transparent), Tile, Reflect,
//     inside the Source minus the Crop margins
//   - Filter: where the warp shrinks the image, the Source is read from box-averaged
//     reduced copies (levels), blending two levels: level = fast log2 of how fast the
//     shift changes per pixel, per axis (both axes reduced, or only one)
//   - Mask: Post-effect mixes Source and result by the mask; Pre-effect uses the mask
//     moved by the same shift; Mask Lens multiplies the lens by the mask

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/defines.h"
#include "common/effect.h"
#include "common/mask.h"
#include "effects/input.h"
#include "effects/mask_input.h"
#include "effects/warp.h"
#include "engine/engine.h"

// Inputs: clip, label in the host, value where there is no image, optional, mask.
static const MsClip clips[] = {
    {"Source", "Source", 0.0f, 0, 0},
    {"Lens", "Lens", 0.0f, 1, 0},
    {"Mask", "Mask", 0.0f, 1, 1},
};
enum { SOURCE, LENS, MASK };

static const char *const apply[] = {"Post-effect", "Pre-effect"};
enum {
    APPLY_MASK,
    MASK_LENS,
    AMOUNT,
    FINE,
    BLUR_LENS,
    ROTATE,
    REL_X,
    REL_Y,
    WRAP_X,
    WRAP_Y,
    FILTER,
    BLUR_MASK,
    INVERT_MASK,
    MASK_USE,
    CROP_LEFT,
    CROP_RIGHT,
    CROP_TOP,
    CROP_BOTTOM,
    ENABLE_GPU,
};
static const MsParam params[] = {
    [APPLY_MASK] =
        {.type = MS_PARAM_CHOICE,
         .name = "apply_mask",
         .label = "Apply Mask",
         .hint =
             "Post-effect mixes the result with the Source by the Mask; Pre-effect moves the Mask "
             "with the image.",
         .entries = apply,
         .entry_count = 2},
    [MASK_LENS] = {.type = MS_PARAM_BOOL,
                   .name = "mask_lens",
                   .label = "Mask Lens",
                   .hint = "Multiply the Lens by the Mask."},
    [AMOUNT] = {.type = MS_PARAM_DOUBLE,
                .name = "amount",
                .label = "Amount",
                .hint = "Scales the amount of distortion.",
                .def = 1.0,
                .display_min = -2.0,
                .display_max = 2.0},
    [FINE] = {.type = MS_PARAM_BOOL,
              .name = "fine",
              .label = "Fine",
              .hint = "Divides the Amount by 100, for subtle distortions."},
    MS_WIDTH(BLUR_LENS, "blur_lens", "Blur Lens", "Blurs the Lens before computing its slopes.",
             0.05, 0.25),
    [ROTATE] = {.type = MS_PARAM_ANGLE,
                .name = "rotate_warp_dir",
                .label = "Rotate Warp Dir",
                .hint = "Rotates the direction of the displacement.",
                .display_min = -360.0,
                .display_max = 360.0},
    MS_RELATIVE(REL_X, "amount_rel_x", "Amount Rel X", "Relative horizontal distortion.", 1.0),
    MS_RELATIVE(REL_Y, "amount_rel_y", "Amount Rel Y", "Relative vertical distortion.", 1.0),
    [WRAP_X] = MS_PARAM_WRAP_X(0),
    [WRAP_Y] = MS_PARAM_WRAP_Y(0),
    [FILTER] = MS_PARAM_WARP_FILTER(0),
    MS_WIDTH(BLUR_MASK, "blur_mask", "Blur Mask", "Blurs the Mask.", 0.0, 0.25),
    [INVERT_MASK] = MS_PARAM_INVERT_MASK("Apply the effect where the Mask is black."),
    [MASK_USE] = MS_PARAM_MASK_USE,
    [CROP_LEFT] = MS_PARAM_CROP_LEFT(0),
    [CROP_RIGHT] = MS_PARAM_CROP_RIGHT(0),
    [CROP_TOP] = MS_PARAM_CROP_TOP(0),
    [CROP_BOTTOM] = MS_PARAM_CROP_BOTTOM(0),
    [ENABLE_GPU] = {.type = MS_PARAM_BOOL,
                    .name = "enable_gpu",
                    .label = "Enable GPU",
                    .hint = "Render on the GPU; off renders on the CPU (same result).",
                    .def = 1},
};

// One render: the images and settings of the kernels (src/halide/distort_generator.cpp,
// mask_generator.cpp).
typedef struct {
    MsImage *source, *lens, *output; // lens: the Source if none
    MsMask *mask;
    MsImage *shift, *largest; // between the kernels
    MsImage *levels;          // Filter: sized by run()
    int width, height;
    double amount; // shift in pixels per unit of lens slope (per pixel)
    double rel_x, rel_y;
    double cos_r, sin_r;                   // Rotate Warp Dir
    double blur_lens;                      // pixels
    double lens_gain;                      // the blurred lens' slope x this
    double crop_l, crop_r, crop_b, crop_t; // pixels
    int wrap_x, wrap_y;
    int filter;
    int mask_lens, pre_effect;
    int blur;               // MS_DistortBlur's (the shift at Amount 1)
    double blur_half, warp; // the segment: (warp -+ blur_half) x the shift
    int subpixel;
    int gpu;
} Job;

static int run_shift(MsApi api, const Job *j) {
    return MS_KERNEL(
        MS_K_DISTORT_SHIFT, api, MS_IMAGE("lens", j->lens), MS_IMAGE("mask_value", &j->mask->value),
        MS_INT("mask_lens", j->mask->has_mask && j->mask_lens),
        MS_INT("blur_lens", floor(j->blur_lens + 0.5)),
        MS_FLOAT("amount", j->amount * j->lens_gain), MS_FLOAT("rel_x", j->rel_x),
        MS_FLOAT("rel_y", j->rel_y), MS_FLOAT("cos_r", j->cos_r), MS_FLOAT("sin_r", j->sin_r),
        MS_IMAGE("shift", j->shift), MS_IMAGE("largest", j->largest));
}

static int run_warp(MsApi api, const Job *j, MsImage *levels, int levels_x, int levels_y) {
    return MS_KERNEL(
        MS_K_DISTORT_WARP, api, MS_IMAGE("source", j->source), MS_IMAGE("shift", j->shift),
        MS_IMAGE("mask_value", &j->mask->value), MS_IMAGE("levels", levels),
        MS_INT("filter", j->filter), MS_INT("levels_x", levels_x), MS_INT("levels_y", levels_y),
        MS_INT("wrap_x", j->wrap_x), MS_INT("wrap_y", j->wrap_y), MS_FLOAT("crop_l", j->crop_l),
        MS_FLOAT("crop_r", j->crop_r), MS_FLOAT("crop_b", j->crop_b), MS_FLOAT("crop_t", j->crop_t),
        MS_INT("has_mask", j->mask->has_mask), MS_INT("pre_effect", j->pre_effect),
        MS_IMAGE("output", j->output));
}

// MS_DistortBlur's average along the shift, `samples` at most per pixel.
static int run_blur(MsApi api, const Job *j, int samples) {
    return MS_KERNEL(
        MS_K_DISTORT_BLUR, api, MS_IMAGE("source", j->source), MS_IMAGE("shift", j->shift),
        MS_IMAGE("mask_value", &j->mask->value), MS_FLOAT("blur", j->blur_half),
        MS_FLOAT("warp", j->warp), MS_INT("subpixel", j->subpixel), MS_INT("samples", samples),
        MS_INT("wrap_x", j->wrap_x), MS_INT("wrap_y", j->wrap_y), MS_FLOAT("crop_l", j->crop_l),
        MS_FLOAT("crop_r", j->crop_r), MS_FLOAT("crop_b", j->crop_b), MS_FLOAT("crop_t", j->crop_t),
        MS_INT("has_mask", j->mask->has_mask), MS_IMAGE("output", j->output));
}

// The kernels on `api`: mask (with a Mask), shift, levels (Filter), warp (or MS_DistortBlur's
// average). With Enable GPU off, only on the CPU.
static int run(MsApi api, void *user) {
    Job *j = user;
    if (!j->gpu && api != MS_API_CPU)
        return MS_RUN_DECLINE;
    int status = ms_mask_run(j->mask, api);
    if (status != 0)
        return status;
    status = run_shift(api, j);
    if (status != 0)
        return status;

    // Filter: the levels the largest level of detail needs, capped by the image size.
    // MS_DistortBlur: the samples the longest segment needs (its major axis: 2 x its half
    // length + 1, and a pixel partly covered at each end).
    MsImage *levels = j->source;
    int levels_x = 1, levels_y = 1;
    if (j->filter || j->blur) {
        status = halide_copy_to_host(NULL, &j->largest->b);
        if (status != 0)
            return status;
    }
    const float *largest = (const float *)j->largest->b.host;
    if (j->blur) {
        const double longest = fabs(j->blur_half) * fmax(largest[2], largest[3]);
        return run_blur(api, j, (int)ceil(2.0 * longest) + 3);
    }
    if (j->filter) {
        levels = j->levels;
        status = ms_warp_make_levels(api, j->source, levels, largest[0], largest[1], j->width,
                                     j->height, &levels_x, &levels_y);
        if (status != 0)
            return status;
    }
    return run_warp(api, j, levels, levels_x, levels_y);
}

// ---------------------------------------------------------------- render

int ms_distort_render(const MsRender *r, const MsDistortSettings *d) {
    const int width = r->width, height = r->height;
    const double w = r->frame_width; // a width of 1.0 in pixels
    const double angle = d->rotate * M_PI / 180.0;
    Job job = {.width = width,
               .height = height,
               // Shift = Amount x 0.005 x W x (lens slope per pixel x W).
               .amount = d->amount * 0.005 * w * w,
               .rel_x = d->rel_x,
               .rel_y = d->rel_y,
               .cos_r = cos(angle),
               .sin_r = sin(angle),
               .blur_lens = d->blur_lens,
               .crop_l = d->crop[0],
               .crop_r = d->crop[1],
               .crop_b = d->crop[2],
               .crop_t = d->crop[3],
               .wrap_x = d->wrap_x,
               .wrap_y = d->wrap_y,
               .filter = d->filter,
               .mask_lens = d->mask_lens,
               .pre_effect = d->pre_effect,
               .blur = d->blur,
               .blur_half = 0.5 * d->blur_amount,
               .warp = d->warp_amount,
               // (no length: a bilinear warp)
               .subpixel = d->subpixel || d->blur_amount == 0.0,
               .gpu = d->gpu};
    if (d->fine)
        job.amount /= 100.0;
    if (d->blur)
        job.filter = job.pre_effect = 0;
    // a blurred lens' slopes x 1 + 80 Blur Lens (a fraction of the width): 1 + blur / 24 at
    // 1920 wide, 1 + blur / 6 at 480 (the reference's, exact on a ramp at 480 and 960)
    job.lens_gain = job.blur_lens > 0 ? 1.0 + 80.0 * job.blur_lens / fmax(w, 1.0) : 1.0;

    // Between the kernels: the shift (4 values per pixel), with the Filter the levels (at most
    // 4 times the image; only the part the levels need is written, the rest never touched),
    // the mask value.
    const size_t levels_floats = job.filter ? ms_warp_levels_floats(width, height) : 0;
    const size_t floats[] = {(size_t)width * height * 4, levels_floats,
                             ms_mask_floats(r, d->mask_clip)};
    float *block = malloc(ms_parts_size(floats, ARRAY_SIZE(floats))), *part[ARRAY_SIZE(floats)];
    if (!block)
        return ms_out_of_memory(r);
    ms_parts(block, floats, ARRAY_SIZE(floats), part);
    float largest[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    MsImage source, lens, output, shift, largest_image, levels;
    ms_input_image(&source, r, SOURCE);
    ms_output_image(&output, r);
    ms_image(&shift, part[0], (ptrdiff_t)width * 4, width, height, 4);
    ms_image(&largest_image, largest, 4, 4, 1, 1);
    largest_image.b.dimensions = 1;
    ms_image(&levels, part[1], 4, 1, 1, 4); // sized by run()
    MsMask mask;
    ms_mask_init(&mask, r, d->mask_clip, SOURCE, &source, part[2], d->mask_use, d->invert_mask,
                 d->blur_mask);
    job.source = &source;
    // Without a Lens, the Source stands in (only read without a Lens); a Lens that is the
    // Source's image itself (the host gives the same pixels): the Source, uploaded once.
    job.lens = d->lens_clip >= 0 ? ms_input_or(&lens, r, d->lens_clip, r->connected[d->lens_clip],
                                               &source, SOURCE)
                                 : &source;
    job.mask = &mask;
    job.output = &output;
    job.shift = &shift;
    job.largest = &largest_image;
    job.levels = &levels;
    // Uploaded: the Source, the Lens and Mask standing in (ms_run uploads an image given
    // twice once); without a mask, its one value (with one, it is made there).
    MsImage *const inputs[] = {&source, job.lens, mask.input};
    MsImage *const between[] = {&shift, ms_mask_between(&mask), &largest_image,
                                job.filter ? &levels : NULL};
    const int ok = ms_run(run, &job, inputs, ARRAY_SIZE(inputs), between, ARRAY_SIZE(between),
                          &output, r->info, r->err, r->err_size);
    free(block);
    return ok;
}

static int render(const MsRender *r) {
    const double *v = r->values;
    const MsDistortSettings d = {.amount = v[AMOUNT],
                                 .fine = v[FINE] != 0,
                                 .rel_x = v[REL_X],
                                 .rel_y = v[REL_Y],
                                 .rotate = v[ROTATE],
                                 .blur_lens = v[BLUR_LENS],
                                 .crop = {v[CROP_LEFT], v[CROP_RIGHT], v[CROP_BOTTOM], v[CROP_TOP]},
                                 .wrap_x = (int)v[WRAP_X],
                                 .wrap_y = (int)v[WRAP_Y],
                                 .filter = (int)v[FILTER],
                                 .mask_lens = (int)v[MASK_LENS],
                                 .pre_effect = v[APPLY_MASK] == 1,
                                 .gpu = (int)v[ENABLE_GPU],
                                 .lens_clip = LENS,
                                 .mask_clip = MASK,
                                 .mask_use = v[MASK_USE],
                                 .invert_mask = v[INVERT_MASK],
                                 .blur_mask = v[BLUR_MASK]};
    return ms_distort_render(r, &d);
}

const MsEffect ms_distort_effect = {
    .id = MS_ID("Distort"),
    .label = "MS_Distort",
    .description =
        "Warps the Source by the slopes of the Lens input, like looking through textured glass.",
    MS_CLIPS(clips),
    MS_PARAMS(params),
    .render = render,
    .presets = "distort",
};

// ---------------------------------------------------------------- MS_DistortBlur

// MS_DistortBlur: the Source blurred along the slopes of the Lens (the shift MS_Distort makes
// at Amount 1, v): each pixel p the mean of the Source along p + (Warp Amount -+ Blur Amount /
// 2) v (ms_distort_render, distort_generator.cpp's DistortBlur). The mask scales v.
enum {
    B_BLUR_AMOUNT,
    B_WARP_AMOUNT,
    B_BLUR_LENS,
    B_ROTATE,
    B_REL_X,
    B_REL_Y,
    B_WRAP_X,
    B_WRAP_Y,
    B_SUBPIXEL,
    B_BLUR_MASK,
    B_INVERT_MASK,
    B_MASK_USE,
    B_CROP_LEFT,
    B_CROP_RIGHT,
    B_CROP_TOP,
    B_CROP_BOTTOM,
    B_ENABLE_GPU,
};
static const MsParam blur_params[] = {
    [B_BLUR_AMOUNT] = {.type = MS_PARAM_DOUBLE,
                       .name = "blur_amount",
                       .label = "Blur Amount",
                       .hint = "Length of the blur along the slopes of the Lens.",
                       .def = 1.0,
                       .min = 0.0,
                       .max = MS_UNBOUNDED,
                       .display_max = 2.0},
    [B_WARP_AMOUNT] = {.type = MS_PARAM_DOUBLE,
                       .name = "warp_amount",
                       .label = "Warp Amount",
                       .hint = "Also moves the image along the slopes of the Lens.",
                       .display_min = -2.0,
                       .display_max = 2.0},
    MS_WIDTH(B_BLUR_LENS, "blur_lens", "Blur Lens", "Blurs the Lens before computing its slopes.",
             0.05, 0.25),
    [B_ROTATE] = {.type = MS_PARAM_ANGLE,
                  .name = "rotate_blur_dir",
                  .label = "Rotate Blur Dir",
                  .hint = "Rotates the direction of the blur.",
                  .display_min = -360.0,
                  .display_max = 360.0},
    MS_RELATIVE(B_REL_X, "amount_rel_x", "Amount Rel X", "Relative horizontal blur.", 1.0),
    MS_RELATIVE(B_REL_Y, "amount_rel_y", "Amount Rel Y", "Relative vertical blur.", 1.0),
    [B_WRAP_X] = MS_PARAM_WRAP_X(0),
    [B_WRAP_Y] = MS_PARAM_WRAP_Y(0),
    [B_SUBPIXEL] = {.type = MS_PARAM_BOOL,
                    .name = "subpixel",
                    .label = "Subpixel",
                    .hint = "Smoother blur, reading between pixels; off reads whole pixels.",
                    .def = 1},
    MS_WIDTH(B_BLUR_MASK, "blur_mask", "Blur Mask", "Blurs the Mask.", 0.0, 0.25),
    [B_INVERT_MASK] = MS_PARAM_INVERT_MASK("Apply the effect where the Mask is black."),
    [B_MASK_USE] = MS_PARAM_MASK_USE,
    [B_CROP_LEFT] = MS_PARAM_CROP_LEFT(0),
    [B_CROP_RIGHT] = MS_PARAM_CROP_RIGHT(0),
    [B_CROP_TOP] = MS_PARAM_CROP_TOP(0),
    [B_CROP_BOTTOM] = MS_PARAM_CROP_BOTTOM(0),
    [B_ENABLE_GPU] = {.type = MS_PARAM_BOOL,
                      .name = "enable_gpu",
                      .label = "Enable GPU",
                      .hint = "Render on the GPU; off renders on the CPU (same result).",
                      .def = 1},
};

static int render_blur(const MsRender *r) {
    const double *v = r->values;
    const MsDistortSettings d = {
        .amount = 1.0,
        .rel_x = v[B_REL_X],
        .rel_y = v[B_REL_Y],
        .rotate = v[B_ROTATE],
        .blur_lens = v[B_BLUR_LENS],
        .blur = 1,
        .blur_amount = v[B_BLUR_AMOUNT],
        .warp_amount = v[B_WARP_AMOUNT],
        .subpixel = v[B_SUBPIXEL] != 0,
        .crop = {v[B_CROP_LEFT], v[B_CROP_RIGHT], v[B_CROP_BOTTOM], v[B_CROP_TOP]},
        .wrap_x = (int)v[B_WRAP_X],
        .wrap_y = (int)v[B_WRAP_Y],
        .gpu = (int)v[B_ENABLE_GPU],
        .lens_clip = LENS,
        .mask_clip = MASK,
        .mask_use = v[B_MASK_USE],
        .invert_mask = v[B_INVERT_MASK],
        .blur_mask = v[B_BLUR_MASK]};
    return ms_distort_render(r, &d);
}

const MsEffect ms_distortblur_effect = {
    .id = MS_ID("DistortBlur"),
    .label = "MS_DistortBlur",
    .description = "Blurs the Source along the slopes of the Lens input, like streaked glass.",
    MS_CLIPS(clips),
    MS_PARAMS(blur_params),
    .render = render_blur,
};
