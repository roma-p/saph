// The Kaleido family: each pixel reads the Source at a place folded from its own
// (src/halide/kaleido_generator.cpp), as the reference's renders show (p: the pixel's centre
// less Center; tri: a mirror fold into [0, 1]; angles in degrees in [0, 360)):
//   - MS_KaleidoPolar: q = p / (Stretch X, Stretch Y); the Source at x = W tri(a Angle
//     Repeats / 360), a = the angle of q less Rotate, and y = 2 Z Dist |q| - Inside Shift Y
//     (mirrored into the frame)
//   - MS_KaleidoRadial: Slices mirrored wedges round Center: the angle of p less Rotate (and
//     Rotate Kaleido) folded into a half wedge, turned by Rotate Kaleido - Rotate Inside -
//     Rotate Inside Speed x seconds; the Source at 2 Z Dist |p| that way from the frame's
//     centre mirrored about Center and Shift Inside; Wrap: Reflect, Tile or No
//   - MS_Kaleido: the plane tiled by mirrors round Center (Pattern: equilateral triangles,
//     squares, diamonds, or squares cut into right isosceles triangles: Oct), turned by Rotate,
//     2 / Z Dist times their size at Z 2; the pixel folded into the tile at Center, the Source
//     at an origin + a scale x Z x the folded place (see tiles()), zoomed by Inside Z Dist,
//     turned by -Inside Rotate, less Inside Shift; Wrap X / Y
// Kaleido Amount blends the unfolded place with the pixel's own before the fold; the mask
// mixes the result over the Source; the Filter reads the reduced copies of warp.h where the
// place changes fast.

#include <math.h>
#include <stdlib.h>

#include "common/defines.h"
#include "common/effect.h"
#include "common/mask.h"
#include "effects/input.h"
#include "effects/kaleido.h"
#include "effects/mask_input.h"
#include "effects/warp.h"
#include "engine/engine.h"

static const MsClip clips[] = {
    {"Source", "Source", 0.0f, 0, 0},
    {"Mask", "Mask", 0.0f, 1, 1},
};
enum { SOURCE, MASK };

static const char *const apply[] = {"Post-effect", "Pre-effect"};
enum {
    PATTERN,
    APPLY_MASK,
    CENTER,
    CENTER_Y,
    Z_DIST,
    ROTATE,
    // kaleido
    INSIDE_SHIFT_X,
    INSIDE_Z_DIST,
    INSIDE_ROTATE,
    // polar
    STRETCH_X,
    STRETCH_Y,
    INSIDE_SHIFT_Y,
    ANGLE_REPEATS,
    // radial
    SLICES,
    ROTATE_KALEIDO,
    ROTATE_INSIDE,
    ROTATE_INSIDE_SPEED,
    SHIFT_INSIDE,
    SHIFT_INSIDE_Y,
    KALEIDO_AMOUNT,
    WRAP,
    WRAP_X,
    WRAP_Y,
    FILTER,
    MASK_USE,
    BLUR_MASK,
    INVERT_MASK,
    CROP_LEFT,
    CROP_RIGHT,
    CROP_TOP,
    CROP_BOTTOM,
    SHOW_CENTER,
};
enum {
    KIND_POLAR = MS_KALEIDO_POLAR,
    KIND_RADIAL = MS_KALEIDO_RADIAL,
    KIND_TILES = MS_KALEIDO_TILES
};
static const char *const patterns[] = {"Kaleido Triangles", "Kaleido Squares", "Kaleido Diamonds",
                                       "Kaleido Oct"};
enum { TRIANGLES, SQUARES, DIAMONDS, OCT };

#define ANGLE_PARAM(id, n, l, h, hide)                                                             \
    [id] = {.type = MS_PARAM_ANGLE,                                                                \
            .name = (n),                                                                           \
            .label = (l),                                                                          \
            .hint = (h),                                                                           \
            .display_min = -360.0,                                                                 \
            .display_max = 360.0,                                                                  \
            .hidden = (hide)}

// The family's table for effect `kind` (KIND_*), what it has not hidden.
#define KALEIDO_PARAMS(kind)                                                                       \
    {                                                                                              \
        [PATTERN] = {.type = MS_PARAM_CHOICE,                                                      \
                     .name = "Pattern",                                                            \
                     .label = "Pattern",                                                           \
                     .hint = "The shape of the mirrors.",                                          \
                     .entries = patterns,                                                          \
                     .entry_count = 4,                                                             \
                     .hidden = (kind) != KIND_TILES},                                              \
        [APPLY_MASK] = {.type = MS_PARAM_CHOICE,                                                   \
                        .name = "apply_mask",                                                      \
                        .label = "Apply Mask",                                                     \
                        .hint = "Post-effect mixes the result with the Source by the Mask.",       \
                        .entries = apply,                                                          \
                        .entry_count = 2},                                                         \
        [CENTER] = {.type = MS_PARAM_POINT,                                                        \
                    .name = "center",                                                              \
                    .label = "Center",                                                             \
                    .hint = "The kaleidoscope's centre.",                                          \
                    .def = 0.5},                                                                   \
        [CENTER_Y] = {.type = MS_PARAM_POINT_Y, .name = "center_y", .def = 0.5},                   \
        [Z_DIST] = {.type = MS_PARAM_DOUBLE,                                                       \
                    .name = "z_dist",                                                              \
                    .label = "Z Dist",                                                             \
                    .hint = "Zooms out of the Source (larger: more of it in each piece).",         \
                    .def = (kind) == KIND_TILES ? 2.0 : 1.0,                                       \
                    .min = 0.01,                                                                   \
                    .max = MS_UNBOUNDED,                                                           \
                    .display_min = 0.1,                                                            \
                    .display_max = 10.0},                                                          \
        ANGLE_PARAM(ROTATE, "rotate", "Rotate", "Turns the pattern.", 0),                          \
        [INSIDE_SHIFT_X] = {.type = MS_PARAM_WIDTH,                                                \
                            .name = "inside_shift_x",                                              \
                            .label = "Inside Shift X",                                             \
                            .hint = "Moves the Source inside the mirrors horizontally.",           \
                            .min = -MS_UNBOUNDED,                                                  \
                            .max = MS_UNBOUNDED,                                                   \
                            .display_min = -0.5,                                                   \
                            .display_max = 0.5,                                                    \
                            .hidden = (kind) != KIND_TILES},                                       \
        [INSIDE_Z_DIST] = {.type = MS_PARAM_DOUBLE,                                                \
                           .name = "inside_z_dist",                                                \
                           .label = "Inside Z Dist",                                               \
                           .hint = "Zooms out of the Source inside the mirrors.",                  \
                           .def = 1.0,                                                             \
                           .min = 0.01,                                                            \
                           .max = MS_UNBOUNDED,                                                    \
                           .display_min = 0.1,                                                     \
                           .display_max = 5.0,                                                     \
                           .hidden = (kind) != KIND_TILES},                                        \
        ANGLE_PARAM(INSIDE_ROTATE, "inside_rotate", "Inside Rotate",                               \
                    "Turns the Source inside the mirrors.", (kind) != KIND_TILES),                 \
        MS_RELATIVE(STRETCH_X, "stretch_x", "Stretch X", "Stretches the pattern horizontally.",    \
                    1.0),                                                                          \
        MS_RELATIVE(STRETCH_Y, "stretch_y", "Stretch Y", "Stretches the pattern vertically.",      \
                    1.0),                                                                          \
        [INSIDE_SHIFT_Y] = {.type = (kind) == KIND_POLAR ? MS_PARAM_WIDTH : MS_PARAM_HEIGHT,       \
                            .name = "inside_shift_y",                                              \
                            .label = "Inside Shift Y",                                             \
                            .hint = "Moves the Source inside the pattern vertically.",             \
                            .min = -MS_UNBOUNDED,                                                  \
                            .max = MS_UNBOUNDED,                                                   \
                            .display_min = -1.0,                                                   \
                            .display_max = 1.0,                                                    \
                            .hidden = (kind) == KIND_RADIAL},                                      \
        [ANGLE_REPEATS] = {.type = MS_PARAM_DOUBLE,                                                \
                           .name = "angle_repeats",                                                \
                           .label = "Angle Repeats",                                               \
                           .hint = "How many times the Source repeats round the centre.",          \
                           .def = 6.0,                                                             \
                           .min = 0.01,                                                            \
                           .max = MS_UNBOUNDED,                                                    \
                           .display_min = 0.01,                                                    \
                           .display_max = 24.0,                                                    \
                           .hidden = (kind) != KIND_POLAR},                                        \
        [SLICES] = {.type = MS_PARAM_DOUBLE,                                                       \
                    .name = "slices",                                                              \
                    .label = "Slices",                                                             \
                    .hint = "How many mirrored wedges round the centre.",                          \
                    .def = 6.0,                                                                    \
                    .min = 0.01,                                                                   \
                    .max = MS_UNBOUNDED,                                                           \
                    .display_min = 0.01,                                                           \
                    .display_max = 24.0,                                                           \
                    .hidden = (kind) != KIND_RADIAL},                                              \
        ANGLE_PARAM(ROTATE_KALEIDO, "rotate_kaleido", "Rotate Kaleido",                            \
                    "Turns the wedges, the Source with them.", (kind) != KIND_RADIAL),             \
        ANGLE_PARAM(ROTATE_INSIDE, "rotate_inside", "Rotate Inside",                               \
                    "Turns the Source inside the wedges.", (kind) != KIND_RADIAL),                 \
        [ROTATE_INSIDE_SPEED] = {.type = MS_PARAM_DOUBLE,                                          \
                                 .name = "rotate_inside_speed",                                    \
                                 .label = "Rotate Inside Speed",                                   \
                                 .hint = "Turns the Source inside the wedges over time "           \
                                         "(degrees per second).",                                  \
                                 .def = 30.0,                                                      \
                                 .display_min = -60.0,                                             \
                                 .display_max = 60.0,                                              \
                                 .hidden = (kind) != KIND_RADIAL},                                 \
        [SHIFT_INSIDE] = {.type = MS_PARAM_POINT,                                                  \
                          .name = "shift_inside",                                                  \
                          .label = "Shift Inside",                                                 \
                          .hint = "Moves the Source inside the wedges.",                           \
                          .def = 0.5,                                                              \
                          .hidden = (kind) != KIND_RADIAL},                                        \
        [SHIFT_INSIDE_Y] = {.type = MS_PARAM_POINT_Y, .name = "shift_inside_y", .def = 0.5},       \
        [KALEIDO_AMOUNT] = {.type = MS_PARAM_DOUBLE,                                               \
                            .name = "kaleido_amount",                                              \
                            .label = "Kaleido Amount",                                             \
                            .hint = "0: the Source as it is; 1: the full kaleidoscope.",           \
                            .def = 1.0,                                                            \
                            .display_max = 2.0},                                                   \
        [WRAP] = MS_PARAM_WRAP("wrap", "Wrap", "What is shown beyond the Source's edges.",         \
                               (kind) != KIND_RADIAL),                                             \
        [WRAP_X] = MS_PARAM_WRAP_X((kind) != KIND_TILES),                                          \
        [WRAP_Y] = MS_PARAM_WRAP_Y((kind) != KIND_TILES),                                          \
        [FILTER] = MS_PARAM_WARP_FILTER(0),                                                        \
        [MASK_USE] = MS_PARAM_MASK_USE,                                                            \
        [BLUR_MASK] = MS_PARAM_BLUR_MASK(0.00625, 0.5),                                            \
        [INVERT_MASK] = MS_PARAM_INVERT_MASK("Use the black areas of the Mask."),                  \
        [CROP_LEFT] = MS_PARAM_CROP_LEFT((kind) == KIND_RADIAL),                                   \
        [CROP_RIGHT] = MS_PARAM_CROP_RIGHT((kind) == KIND_RADIAL),                                 \
        [CROP_TOP] = MS_PARAM_CROP_TOP((kind) == KIND_RADIAL),                                     \
        [CROP_BOTTOM] = MS_PARAM_CROP_BOTTOM((kind) == KIND_RADIAL),                               \
        MS_SHOW(SHOW_CENTER, "ShowCenter", "Show Center"),                                         \
    }

static const MsParam polar_params[] = KALEIDO_PARAMS(KIND_POLAR);
static const MsParam radial_params[] = KALEIDO_PARAMS(KIND_RADIAL);
static const MsParam tiles_params[] = KALEIDO_PARAMS(KIND_TILES);

int ms_kaleido_run(MsApi api, void *user) {
    const MsKaleidoJob *j = user;
    int status = ms_mask_run(j->mask, api);
    MsImage *levels = j->source;
    int levels_x = 1, levels_y = 1;
    if (status == 0 && j->filter) {
        const int w = (int)j->source->dim[0].extent, h = (int)j->source->dim[1].extent;
        status =
            ms_warp_make_levels(api, j->source, j->levels, 64.0, 64.0, w, h, &levels_x, &levels_y);
        levels = j->levels;
    }
    if (status != 0)
        return status;
// (the arguments every kaleidoscope's kernel takes first)
#define WARP_ARGS(j, levels, levels_x, levels_y)                                                   \
    MS_IMAGE("source", (j)->source), MS_IMAGE("mask_value", &(j)->mask->value),                    \
        MS_IMAGE("levels", (levels)), MS_INT("filter", (j)->filter),                               \
        MS_INT("levels_x", (levels_x)), MS_INT("levels_y", (levels_y)),                            \
        MS_INT("wrap_x", (j)->wrap_x), MS_INT("wrap_y", (j)->wrap_y),                              \
        MS_FLOAT("crop_l", (j)->crop[0]), MS_FLOAT("crop_r", (j)->crop[1]),                        \
        MS_FLOAT("crop_b", (j)->crop[2]), MS_FLOAT("crop_t", (j)->crop[3]),                        \
        MS_FLOAT("cx", (j)->cx), MS_FLOAT("cy", (j)->cy), MS_FLOAT("rotate", (j)->rotate),         \
        MS_FLOAT("amount", (j)->amount)
    if (j->kind == KIND_TILES)
        return MS_KERNEL(
            MS_K_KALEIDO_TILES, api, WARP_ARGS(j, levels, levels_x, levels_y),
            MS_INT("pattern", j->pattern), MS_FLOAT("cell", j->cell), MS_FLOAT("scale", j->scale),
            MS_FLOAT("origin_x", j->origin[0]), MS_FLOAT("origin_y", j->origin[1]),
            MS_FLOAT("source_turn", j->source_turn), MS_FLOAT("inside_zoom", j->inside_zoom),
            MS_FLOAT("pivot_x", j->pivot[0]), MS_FLOAT("pivot_y", j->pivot[1]),
            MS_FLOAT("inside_turn", j->inside_turn), MS_FLOAT("inside_x", j->inside[0]),
            MS_FLOAT("inside_y", j->inside[1]), MS_IMAGE("output", j->output));
    // MS_WarpDrops: the drops' list from the Centers first (Glare's regions, 4 neighbours).
    if (j->kind == MS_WARP_DROPS) {
        status = MS_KERNEL(MS_K_DROPS_WEIGHTS, api, MS_IMAGE("centres", j->centres),
                           MS_FLOAT("threshold", j->threshold), MS_IMAGE("weights", j->weights));
        if (status == 0)
            status = MS_KERNEL(MS_K_GLARE_LABEL_INIT, api, MS_IMAGE("glints", j->weights),
                               MS_IMAGE("labels", j->labels[0]));
        for (int i = 0; i < j->rounds && status == 0; ++i)
            status = MS_KERNEL(MS_K_DROPS_LABEL_ROUND, api, MS_IMAGE("labels", j->labels[i % 2]),
                               MS_IMAGE("out", j->labels[(i + 1) % 2]));
        if (status == 0)
            status =
                MS_KERNEL(MS_K_DROPS_CENTRES, api, MS_IMAGE("weights", j->weights),
                          MS_IMAGE("labels", j->labels[j->rounds % 2]), MS_IMAGE("list", j->drops));
        if (status != 0)
            return status;
    }
    if (j->kind >= MS_WARP_POLAR)
        return MS_KERNEL(
            j->kind == MS_WARP_POLAR     ? MS_K_PLACE_WARP_POLAR
            : j->kind == MS_WARP_FISHEYE ? MS_K_PLACE_WARP_FISHEYE
            : j->kind == MS_WARP_WAVES   ? MS_K_PLACE_WARP_WAVES
                                         : MS_K_PLACE_WARP_DROPS,
            api, WARP_ARGS(j, levels, levels_x, levels_y), MS_FLOAT("repeats", j->repeats),
            MS_FLOAT("stretch_x", j->stretch_x), MS_FLOAT("stretch_y", j->stretch_y),
            MS_FLOAT("inner", j->inner), MS_FLOAT("outer", j->outer),
            MS_FLOAT("strength", j->strength), MS_FLOAT("zoom", j->zoom),
            MS_FLOAT("shift_x", j->shift_x), MS_FLOAT("shift_y", j->shift_y),
            MS_FLOAT("a_kx", j->wave[0][0]), MS_FLOAT("a_ky", j->wave[0][1]),
            MS_FLOAT("a_x", j->wave[0][2]), MS_FLOAT("a_y", j->wave[0][3]),
            MS_FLOAT("a_phase", j->wave[0][4]), MS_FLOAT("b_kx", j->wave[1][0]),
            MS_FLOAT("b_ky", j->wave[1][1]), MS_FLOAT("b_x", j->wave[1][2]),
            MS_FLOAT("b_y", j->wave[1][3]), MS_FLOAT("b_phase", j->wave[1][4]),
            MS_IMAGE("drops", j->drops), MS_FLOAT("drop_amp", j->drop_amp),
            MS_FLOAT("drop_k", j->drop_k), MS_FLOAT("drop_phase", j->drop_phase),
            MS_FLOAT("drop_aspect", j->drop_aspect), MS_FLOAT("inner_soft", j->inner_soft),
            MS_FLOAT("outer_soft", j->outer_soft), MS_IMAGE("output", j->output));
    return MS_KERNEL(j->kind == KIND_POLAR ? MS_K_KALEIDO_POLAR : MS_K_KALEIDO_RADIAL, api,
                     WARP_ARGS(j, levels, levels_x, levels_y), MS_FLOAT("zoom", j->zoom),
                     MS_FLOAT("repeats", j->repeats), MS_FLOAT("stretch_x", j->stretch_x),
                     MS_FLOAT("stretch_y", j->stretch_y), MS_FLOAT("shift_x", j->shift_x),
                     MS_FLOAT("shift_y", j->shift_y), MS_FLOAT("turn", j->turn),
                     MS_IMAGE("output", j->output));
}

// MS_Kaleido's pattern (see kaleido_generator.cpp KaleidoTiles), at Z Dist z: its tiles 2 / z
// times their size at 2, the Source the same whatever z (W, H: the frame's size; pixels).
static void tiles(const double *v, double w, double h, MsKaleidoJob *j) {
    const double z = fmax(v[Z_DIST], 0.01), k = 2.0 / z;
    j->pattern = (int)v[PATTERN];
    j->rotate = (float)v[ROTATE];
    double cell, scale, ox = 0.5 * w, oy = 0.5 * h, turn = v[ROTATE], px = 0.5 * w, py = 0.5 * h;
    switch (j->pattern) {
    case SQUARES: // (the Source's square H high)
        cell = w / 12.0 * k, scale = 3.0 * h / w * z;
        break;
    case DIAMONDS:
        cell = w / 2.0 * k, scale = z, oy = 0.5 * h - 0.5 * w, turn = 0.0;
        break;
    case OCT: // (zoomed about the middle of its triangle's long side)
        cell = w / 4.0 * k, scale = 1.5 * z, ox = 0.0, oy = 0.5 * h - 0.25 * w, turn = 0.0;
        px = ox + 0.5 * scale * cell, py = oy + 0.5 * scale * cell;
        break;
    default: // TRIANGLES
        cell = w / 8.0 * k, scale = z;
        break;
    }
    j->cell = (float)cell, j->scale = (float)scale;
    j->origin[0] = (float)ox, j->origin[1] = (float)oy, j->source_turn = (float)turn;
    j->inside_zoom = (float)v[INSIDE_Z_DIST], j->pivot[0] = (float)px, j->pivot[1] = (float)py;
    j->inside_turn = (float)v[INSIDE_ROTATE];
    j->inside[0] = (float)v[INSIDE_SHIFT_X], j->inside[1] = (float)v[INSIDE_SHIFT_Y];
}

int ms_kaleido_render(const MsRender *r, MsKaleidoJob *j, double mask_use, double invert_mask,
                      double blur_mask) {
    const int width = r->width, height = r->height;
    const int drops = j->kind == MS_WARP_DROPS, mask_clip = drops ? j->centres_clip + 1 : 1;
    MsImage source, output, levels, centres, weights, labels[2], list;
    ms_input_image(&source, r, 0);
    ms_output_image(&output, r);
    const size_t pixels = (size_t)width * height;
    const size_t floats[] = {
        ms_mask_floats(r, mask_clip), j->filter ? ms_warp_levels_floats(width, height) : 0,
        drops ? pixels * 4 : 0,       drops ? pixels : 0,
        drops ? pixels : 0,           3 * (size_t)(drops ? j->slots : 1)};
    float *block = malloc(ms_parts_size(floats, ARRAY_SIZE(floats))), *part[ARRAY_SIZE(floats)];
    if (!block)
        return ms_out_of_memory(r);
    ms_parts(block, floats, ARRAY_SIZE(floats), part);
    MsMask mask;
    ms_mask_init(&mask, r, mask_clip, 0, &source, part[0], mask_use, invert_mask, blur_mask);
    ms_image(&levels, part[1], 4, 1, 1, 4); // sized by ms_kaleido_run
    j->source = &source, j->levels = &levels, j->output = &output, j->mask = &mask;
    // MS_WarpDrops: the Centers (the Source unconnected), their weights, regions and list;
    // the others: a list of one drop, unread.
    part[5][0] = part[5][1] = part[5][2] = 0.0f;
    ms_image(&list, part[5], 3, 3, drops ? j->slots : 1, 1);
    list.b.dimensions = 2;
    j->drops = &list;
    j->centres =
        drops ? ms_input_or(&centres, r, j->centres_clip, r->connected[j->centres_clip], &source, 0)
              : NULL;
    if (drops) {
        ms_image(&weights, part[2], (ptrdiff_t)width * 4, width, height, 4);
        ms_image_uint(&labels[0], part[3], width, width, height);
        ms_image_uint(&labels[1], part[4], width, width, height);
        j->weights = &weights, j->labels[0] = &labels[0], j->labels[1] = &labels[1];
    }
    MsImage *const inputs[] = {&source, mask.input, drops ? j->centres : NULL};
    MsImage *const between[] = {ms_mask_between(&mask),    j->filter ? &levels : NULL,
                                drops ? &weights : NULL,   drops ? &labels[0] : NULL,
                                drops ? &labels[1] : NULL, &list};
    const int ok = ms_run(ms_kaleido_run, j, inputs, ARRAY_SIZE(inputs), between,
                          ARRAY_SIZE(between), &output, r->info, r->err, r->err_size);
    free(block);
    return ok;
}

static int render_with(const MsRender *r, int kind) {
    const double *v = r->values;
    const double w = r->frame_width, h = r->frame_height;
    MsKaleidoJob j = {.kind = kind,
                      .filter = v[FILTER] != 0,
                      .wrap_x = kind == KIND_RADIAL  ? (int)v[WRAP]
                                : kind == KIND_TILES ? (int)v[WRAP_X]
                                                     : MS_WRAP_REFLECT,
                      .wrap_y = kind == KIND_RADIAL  ? (int)v[WRAP]
                                : kind == KIND_TILES ? (int)v[WRAP_Y]
                                                     : MS_WRAP_REFLECT,
                      .crop = {(float)v[CROP_LEFT], (float)v[CROP_RIGHT], (float)v[CROP_BOTTOM],
                               (float)v[CROP_TOP]},
                      .cx = (float)v[CENTER],
                      .cy = (float)v[CENTER_Y],
                      .zoom = (float)(2.0 * v[Z_DIST]),
                      .amount = (float)v[KALEIDO_AMOUNT],
                      .stretch_x = (float)fmax(v[STRETCH_X], 1e-6),
                      .stretch_y = (float)fmax(v[STRETCH_Y], 1e-6)};
    if (kind == KIND_POLAR) {
        j.rotate = (float)v[ROTATE];
        j.repeats = (float)v[ANGLE_REPEATS];
        j.shift_y = (float)v[INSIDE_SHIFT_Y];
    } else if (kind == KIND_TILES) {
        tiles(v, w, h, &j);
    } else {
        // (the wedges turned by Rotate and Rotate Kaleido, the Source in them by Rotate
        // Kaleido less Rotate Inside and its speed; its centre mirrored about Center and Shift
        // Inside)
        j.rotate = (float)(v[ROTATE] + v[ROTATE_KALEIDO]);
        j.repeats = (float)fmax(v[SLICES], 0.01);
        j.turn =
            (float)(v[ROTATE_KALEIDO] - v[ROTATE_INSIDE] - v[ROTATE_INSIDE_SPEED] * r->time / 24.0);
        j.shift_x = (float)(1.5 * w - v[CENTER] - v[SHIFT_INSIDE]);
        j.shift_y = (float)(1.5 * h - v[CENTER_Y] - v[SHIFT_INSIDE_Y]);
    }
    return ms_kaleido_render(r, &j, v[MASK_USE], v[INVERT_MASK], v[BLUR_MASK]);
}

// KaleidoRadial changes over time with a Rotate Inside Speed.
static int radial_varying(const double *v) { return v[ROTATE_INSIDE_SPEED] != 0; }
static const char *const radial_varying_params[] = {"rotate_inside_speed", NULL};

static int render_polar(const MsRender *r) { return render_with(r, KIND_POLAR); }
static int render_tiles(const MsRender *r) { return render_with(r, KIND_TILES); }
static int render_radial(const MsRender *r) { return render_with(r, KIND_RADIAL); }

// The viewer: Center.
static const MsOverlay overlay[] = {
    {.kind = MS_OVERLAY_CROSSHAIR,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowCenter",
     .point = "center"},
};

const MsEffect ms_kaleidopolar_effect = {
    .id = MS_ID("KaleidoPolar"),
    .label = "MS_KaleidoPolar",
    .description = "Polar kaleidoscope: the Source wrapped round a centre, repeated and mirrored.",
    MS_CLIPS(clips),
    MS_PARAMS(polar_params),
    .render = render_polar,
    MS_OVERLAYS(overlay),
};

const MsEffect ms_kaleidoradial_effect = {
    .id = MS_ID("KaleidoRadial"),
    .label = "MS_KaleidoRadial",
    .description = "Radial kaleidoscope: mirrored wedges of the Source round a centre.",
    MS_CLIPS(clips),
    MS_PARAMS(radial_params),
    .render = render_radial,
    .varying = radial_varying,
    .varying_params = radial_varying_params,
    MS_OVERLAYS(overlay),
};

const MsEffect ms_kaleido_effect = {
    .id = MS_ID("Kaleido"),
    .label = "MS_Kaleido",
    .description = "Kaleidoscope: the Source in a pattern of mirrors (triangles, squares, "
                   "diamonds, octagons).",
    MS_CLIPS(clips),
    MS_PARAMS(tiles_params),
    .render = render_tiles,
    MS_OVERLAYS(overlay),
};
