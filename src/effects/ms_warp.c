// Warps that read the Source at a place computed from each pixel's polar coordinates round
// Center (src/halide/kaleido_generator.cpp PlaceWarp; the render: effects/kaleido.h):
//   - MS_WarpPolar: q = (the pixel - Center) / (Stretch X, Stretch Y); the Source at x = W
//     Angle Repeats frac(0.75 - (q's angle - Angle) / 360) (the bottom: x = 0, turning
//     clockwise), y = (|q| - Inner Radius) H / (Outer Radius - Inner Radius)
//   - MS_WarpFishEye: the Source at Center + Z Dist (1 + Amount u^2) / (1 + max(Amount, 0)) x
//     (the pixel - Center), u its distance over W / 2, turned by -Rotate, less Shift Orig
//   - MS_WarpWaves2, MS_WarpDrops: below
// Wrap X / Y, the Filter, the Crops and the mask as MS_Distort's warp (warp.h).

#include <math.h>

#include "common/defines.h"
#include "common/effect.h"
#include "common/mask.h"
#include "effects/kaleido.h"
#include "effects/pixels.h"
#include "effects/warp.h"

static const MsClip clips[] = {
    {"Source", "Source", 0.0f, 0, 0},
    {"Mask", "Mask", 0.0f, 1, 1},
};

static const char *const apply[] = {"Post-effect", "Pre-effect"};

#define CENTER_PARAM(id)                                                                           \
    [id] = {.type = MS_PARAM_POINT,                                                                \
            .name = "center",                                                                      \
            .label = "Center",                                                                     \
            .hint = "The centre of the warp.",                                                     \
            .def = 0.5},                                                                           \
    [(id) + 1] = {.type = MS_PARAM_POINT_Y, .name = "center_y", .def = 0.5}
#define ANGLE_PARAM(id, n, l, h)                                                                   \
    [id] = {.type = MS_PARAM_ANGLE,                                                                \
            .name = (n),                                                                           \
            .label = (l),                                                                          \
            .hint = (h),                                                                           \
            .display_min = -360.0,                                                                 \
            .display_max = 360.0}
#define MASK_PARAMS(use, blur, invert)                                                             \
    [blur] = MS_PARAM_BLUR_MASK(0.0, 0.5),                                                         \
    [invert] = MS_PARAM_INVERT_MASK("Use the black areas of the Mask."), [use] = MS_PARAM_MASK_USE
#define CROP_PARAMS(left)                                                                          \
    [left] = MS_PARAM_CROP_LEFT(0), [(left) + 1] = MS_PARAM_CROP_RIGHT(0),                         \
    [(left) + 2] = MS_PARAM_CROP_TOP(0), [(left) + 3] = MS_PARAM_CROP_BOTTOM(0)

// ---------------------------------------------------------------- MS_WarpPolar

enum {
    P_APPLY_MASK,
    P_ANGLE,
    P_ANGLE_REPEATS,
    P_CENTER,
    P_CENTER_Y,
    P_STRETCH_X,
    P_STRETCH_Y,
    P_INNER_RADIUS,
    P_OUTER_RADIUS,
    P_WRAP_X,
    P_WRAP_Y,
    P_FILTER,
    P_BLUR_MASK,
    P_INVERT_MASK,
    P_MASK_USE,
    P_CROP_LEFT, // right, top, bottom
    P_SHOW_ANGLE = P_CROP_LEFT + 4,
    P_SHOW_CENTER,
    P_SHOW_INNER_RADIUS,
    P_SHOW_OUTER_RADIUS,
};
static const MsParam polar_params[] = {
    [P_APPLY_MASK] = {.type = MS_PARAM_CHOICE,
                      .name = "apply_mask",
                      .label = "Apply Mask",
                      .hint = "Post-effect mixes the result with the Source by the Mask.",
                      .entries = apply,
                      .entry_count = 2},
    ANGLE_PARAM(P_ANGLE, "angle", "Angle", "Turns where the Source's left edge starts."),
    [P_ANGLE_REPEATS] = {.type = MS_PARAM_DOUBLE,
                         .name = "angle_repeats",
                         .label = "Angle Repeats",
                         .hint = "How many times the Source goes round the centre.",
                         .def = 1.0,
                         .min = 0.01,
                         .max = MS_UNBOUNDED,
                         .display_min = 0.01,
                         .display_max = 50.0},
    CENTER_PARAM(P_CENTER),
    MS_RELATIVE(P_STRETCH_X, "stretch_x", "Stretch X", "Stretches the rings horizontally.", 1.0),
    MS_RELATIVE(P_STRETCH_Y, "stretch_y", "Stretch Y", "Stretches the rings vertically.", 1.0),
    MS_WIDTH(P_INNER_RADIUS, "inner_radius", "Inner Radius",
             "Where the Source's bottom edge is, from the centre.", 0.014, 0.5),
    MS_WIDTH(P_OUTER_RADIUS, "outer_radius", "Outer Radius",
             "Where the Source's top edge is, from the centre.", 0.42, 1.0),
    [P_WRAP_X] = MS_PARAM_WRAP_OF("wrap_x", "Wrap X",
                                  "What is shown when the warp reads beyond the left or right "
                                  "edge.",
                                  MS_WRAP_TILE, 0),
    [P_WRAP_Y] = MS_PARAM_WRAP_OF("wrap_y", "Wrap Y",
                                  "What is shown when the warp reads beyond the top or bottom "
                                  "edge.",
                                  MS_WRAP_TILE, 0),
    [P_FILTER] = MS_PARAM_WARP_FILTER(0),
    MASK_PARAMS(P_MASK_USE, P_BLUR_MASK, P_INVERT_MASK),
    CROP_PARAMS(P_CROP_LEFT),
    MS_SHOW(P_SHOW_ANGLE, "ShowAngle", "Show Angle"),
    MS_SHOW(P_SHOW_CENTER, "ShowCenter", "Show Center"),
    MS_SHOW(P_SHOW_INNER_RADIUS, "ShowInnerRadius", "Show Inner Radius"),
    MS_SHOW(P_SHOW_OUTER_RADIUS, "ShowOuterRadius", "Show Outer Radius"),
};

static int render_polar(const MsRender *r) {
    const double *v = r->values;
    MsKaleidoJob j = {.kind = MS_WARP_POLAR,
                      .filter = v[P_FILTER] != 0,
                      .wrap_x = (int)v[P_WRAP_X],
                      .wrap_y = (int)v[P_WRAP_Y],
                      .crop = {(float)v[P_CROP_LEFT], (float)v[P_CROP_LEFT + 1],
                               (float)v[P_CROP_LEFT + 3], (float)v[P_CROP_LEFT + 2]},
                      .cx = (float)v[P_CENTER],
                      .cy = (float)v[P_CENTER_Y],
                      .rotate = (float)v[P_ANGLE],
                      .amount = 1.0f,
                      .repeats = (float)v[P_ANGLE_REPEATS],
                      .stretch_x = (float)fmax(v[P_STRETCH_X], 1e-6),
                      .stretch_y = (float)fmax(v[P_STRETCH_Y], 1e-6),
                      .inner = (float)v[P_INNER_RADIUS],
                      // (the radii apart: at least a millionth of a pixel)
                      .outer = (float)fmax(v[P_OUTER_RADIUS], v[P_INNER_RADIUS] + 1e-6)};
    return ms_kaleido_render(r, &j, v[P_MASK_USE], v[P_INVERT_MASK], v[P_BLUR_MASK]);
}

// The viewer: Center, the inner radius (green), the outer one with Stretch X and Y's arrows,
// the Angle's arrow (from the bottom, as the Source's left edge).
static const MsOverlay polar_overlay[] = {
    {.kind = MS_OVERLAY_ELLIPSE,
     .colour = MS_OVERLAY_GREEN,
     .show = "ShowInnerRadius",
     .point = "center",
     .size = "inner_radius",
     .rel_x = "stretch_x",
     .rel_y = "stretch_y"},
    {.kind = MS_OVERLAY_ELLIPSE,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowOuterRadius",
     .point = "center",
     .size = "outer_radius",
     .rel_x = "stretch_x",
     .rel_y = "stretch_y"},
    {.kind = MS_OVERLAY_ARROW_X,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowOuterRadius",
     .point = "center",
     .size = "outer_radius",
     .rel_x = "stretch_x",
     .rel_y = "stretch_y"},
    {.kind = MS_OVERLAY_ARROW_Y,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowOuterRadius",
     .point = "center",
     .size = "outer_radius",
     .rel_x = "stretch_x",
     .rel_y = "stretch_y"},
    {.kind = MS_OVERLAY_ANGLE,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowAngle",
     .point = "center",
     .size = "angle",
     .factor = -90.0},
    {.kind = MS_OVERLAY_CROSSHAIR,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowCenter",
     .point = "center"},
};

const MsEffect ms_warppolar_effect = {
    .id = MS_ID("WarpPolar"),
    .label = "MS_WarpPolar",
    .description = "Polar warp: the Source wrapped round a centre, its width round the circle "
                   "and its height from an inner to an outer radius.",
    MS_CLIPS(clips),
    MS_PARAMS(polar_params),
    .render = render_polar,
    MS_OVERLAYS(polar_overlay),
};

// ---------------------------------------------------------------- MS_WarpFishEye

enum {
    F_AMOUNT,
    F_CENTER,
    F_CENTER_Y,
    F_Z_DIST,
    F_ROTATE,
    F_SHIFT_ORIG_X,
    F_SHIFT_ORIG_Y,
    F_WRAP_X,
    F_WRAP_Y,
    F_FILTER,
    F_BLUR_MASK,
    F_INVERT_MASK,
    F_MASK_USE,
    F_CROP_LEFT, // right, top, bottom
    F_SHOW_CENTER = F_CROP_LEFT + 4,
};
static const MsParam fisheye_params[] = {
    [F_AMOUNT] = {.type = MS_PARAM_DOUBLE,
                  .name = "amount",
                  .label = "Amount",
                  .hint = "How much the lens bulges (negative: pinches).",
                  .def = 1.0,
                  .display_min = -10.0,
                  .display_max = 10.0},
    CENTER_PARAM(F_CENTER),
    [F_Z_DIST] = {.type = MS_PARAM_DOUBLE,
                  .name = "z_dist",
                  .label = "Z Dist",
                  .hint = "Zooms out of the Source.",
                  .def = 1.0,
                  .min = 0.01,
                  .max = MS_UNBOUNDED,
                  .display_min = 0.1,
                  .display_max = 5.0},
    ANGLE_PARAM(F_ROTATE, "rotate", "Rotate", "Turns the Source."),
    [F_SHIFT_ORIG_X] = {.type = MS_PARAM_WIDTH,
                        .name = "shift_orig_x",
                        .label = "Shift Orig X",
                        .hint = "Moves the Source horizontally.",
                        .min = -MS_UNBOUNDED,
                        .max = MS_UNBOUNDED,
                        .display_min = -0.5,
                        .display_max = 0.5},
    [F_SHIFT_ORIG_Y] = {.type = MS_PARAM_HEIGHT,
                        .name = "shift_orig_y",
                        .label = "Shift Orig Y",
                        .hint = "Moves the Source vertically.",
                        .min = -MS_UNBOUNDED,
                        .max = MS_UNBOUNDED,
                        .display_min = -0.5,
                        .display_max = 0.5},
    [F_WRAP_X] = MS_PARAM_WRAP_X(0),
    [F_WRAP_Y] = MS_PARAM_WRAP_Y(0),
    [F_FILTER] = MS_PARAM_WARP_FILTER(0),
    MASK_PARAMS(F_MASK_USE, F_BLUR_MASK, F_INVERT_MASK),
    CROP_PARAMS(F_CROP_LEFT),
    MS_SHOW(F_SHOW_CENTER, "ShowCenter", "Show Center"),
};

static int render_fisheye(const MsRender *r) {
    const double *v = r->values;
    MsKaleidoJob j = {.kind = MS_WARP_FISHEYE,
                      .filter = v[F_FILTER] != 0,
                      .wrap_x = (int)v[F_WRAP_X],
                      .wrap_y = (int)v[F_WRAP_Y],
                      .crop = {(float)v[F_CROP_LEFT], (float)v[F_CROP_LEFT + 1],
                               (float)v[F_CROP_LEFT + 3], (float)v[F_CROP_LEFT + 2]},
                      .cx = (float)v[F_CENTER],
                      .cy = (float)v[F_CENTER_Y],
                      .rotate = (float)v[F_ROTATE],
                      .amount = 1.0f,
                      .strength = (float)v[F_AMOUNT],
                      .zoom = (float)v[F_Z_DIST],
                      .shift_x = (float)v[F_SHIFT_ORIG_X],
                      .shift_y = (float)v[F_SHIFT_ORIG_Y]};
    return ms_kaleido_render(r, &j, v[F_MASK_USE], v[F_INVERT_MASK], v[F_BLUR_MASK]);
}

static const MsOverlay fisheye_overlay[] = {
    {.kind = MS_OVERLAY_CROSSHAIR,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowCenter",
     .point = "center"},
};

const MsEffect ms_warpfisheye_effect = {
    .id = MS_ID("WarpFishEye"),
    .label = "MS_WarpFishEye",
    .description = "Fish-eye lens: the Source bulged (or pinched) round a centre.",
    MS_CLIPS(clips),
    MS_PARAMS(fisheye_params),
    .render = render_fisheye,
    MS_OVERLAYS(fisheye_overlay),
};

// ---------------------------------------------------------------- MS_WarpPuff

// MS_Distort's warp with the Source as its own lens (warp.h ms_distort_render): Puff pushes
// the Source away from its bright parts, Shrivel towards them; Smoothness its lens' blur.
static const char *const directions[] = {"Puff", "Shrivel"};
enum {
    U_DIRECTION,
    U_AMOUNT,
    U_SMOOTHNESS,
    U_ROTATE,
    U_WRAP_X,
    U_WRAP_Y,
    U_FILTER,
    U_BLUR_MASK,
    U_INVERT_MASK,
    U_MASK_USE,
    U_CROP_LEFT, // right, top, bottom
};
static const MsParam puff_params[] = {
    [U_DIRECTION] = {.type = MS_PARAM_CHOICE,
                     .name = "direction",
                     .label = "Direction",
                     .hint = "Puff: away from the bright parts; Shrivel: towards them.",
                     .entries = directions,
                     .entry_count = 2},
    [U_AMOUNT] = {.type = MS_PARAM_DOUBLE,
                  .name = "amount",
                  .label = "Amount",
                  .hint = "How far the Source moves.",
                  .def = 0.5,
                  .display_min = -10.0,
                  .display_max = 10.0},
    MS_WIDTH(U_SMOOTHNESS, "smoothness", "Smoothness",
             "Blurs the Source's brightness before it moves the Source: smoother shapes.", 0.05,
             0.25),
    ANGLE_PARAM(U_ROTATE, "rotate_warp_dir", "Rotate Warp Dir", "Turns the direction it moves."),
    [U_WRAP_X] = MS_PARAM_WRAP_X(0),
    [U_WRAP_Y] = MS_PARAM_WRAP_Y(0),
    [U_FILTER] = MS_PARAM_WARP_FILTER(0),
    MASK_PARAMS(U_MASK_USE, U_BLUR_MASK, U_INVERT_MASK),
    CROP_PARAMS(U_CROP_LEFT),
};

static int render_puff(const MsRender *r) {
    const double *v = r->values;
    const MsDistortSettings d = {
        .amount = v[U_DIRECTION] == 1 ? -v[U_AMOUNT] : v[U_AMOUNT],
        .rel_x = 1.0,
        .rel_y = 1.0,
        .rotate = v[U_ROTATE],
        .blur_lens = v[U_SMOOTHNESS],
        .crop = {v[U_CROP_LEFT], v[U_CROP_LEFT + 1], v[U_CROP_LEFT + 3], v[U_CROP_LEFT + 2]},
        .wrap_x = (int)v[U_WRAP_X],
        .wrap_y = (int)v[U_WRAP_Y],
        .filter = (int)v[U_FILTER],
        .gpu = 1,
        .lens_clip = -1,
        .mask_clip = 1,
        .mask_use = v[U_MASK_USE],
        .invert_mask = v[U_INVERT_MASK],
        .blur_mask = v[U_BLUR_MASK]};
    return ms_distort_render(r, &d);
}

const MsEffect ms_warppuff_effect = {
    .id = MS_ID("WarpPuff"),
    .label = "MS_WarpPuff",
    .description =
        "Puff: the Source puffed away from (or shrivelled towards) its own bright parts.",
    MS_CLIPS(clips),
    MS_PARAMS(puff_params),
    .render = render_puff,
};

// ---------------------------------------------------------------- MS_WarpWaves2

// Two waves (A, B) move the Source: wave w at the place q = Z Dist x (the pixel - the frame's
// centre) moves it by Amplitude x W / 2 x sin(2 pi (2 Frequency / W) q . (its Angle) - 2 pi
// (Phase Start + Phase Speed x seconds)) along its Angle + Displace Angle.
enum {
    V_WAVE,                 // A: amplitude, frequency, angle, displace angle, phase start, speed
    V_Z_DIST = V_WAVE + 12, // (then B's six)
    V_WRAP_X,
    V_WRAP_Y,
    V_FILTER,
    V_BLUR_MASK,
    V_INVERT_MASK,
    V_MASK_USE,
    V_CROP_LEFT, // right, top, bottom
};
enum { AMPLITUDE, FREQUENCY, ANGLE, DISPLACE_ANGLE, PHASE_START, PHASE_SPEED, WAVE_PARAMS };
#define WAVE_PARAMS_OF(first, L, amp, freq, angle, speed)                                          \
    [(first) +                                                                                     \
        AMPLITUDE] = {.type = MS_PARAM_DOUBLE,                                                     \
                      .name = L "_amplitude",                                                      \
                      .label = L " Amplitude",                                                     \
                      .hint = "How far wave " L " moves the Source.",                              \
                      .def = (amp),                                                                \
                      .min = 0.0,                                                                  \
                      .max = MS_UNBOUNDED,                                                         \
                      .display_max = 2.0},                                                         \
        [(first) + FREQUENCY] = {.type = MS_PARAM_DOUBLE,                                          \
                                 .name = L "_frequency",                                           \
                                 .label = L " Frequency",                                          \
                                 .hint = "How many of wave " L "'s crests across the frame.",      \
                                 .def = (freq),                                                    \
                                 .min = 0.0,                                                       \
                                 .max = MS_UNBOUNDED,                                              \
                                 .display_min = 0.1,                                               \
                                 .display_max = 50.0},                                             \
        [(first) + ANGLE] = {.type = MS_PARAM_ANGLE,                                               \
                             .name = L "_angle",                                                   \
                             .label = L " Angle",                                                  \
                             .hint = "The direction wave " L " travels.",                          \
                             .def = (angle),                                                       \
                             .display_min = -360.0,                                                \
                             .display_max = 360.0},                                                \
        ANGLE_PARAM((first) + DISPLACE_ANGLE, L "_displace_angle", L " Displace Angle",            \
                    "Turns the direction wave " L " moves the Source (0: along its travel)."),     \
        [(first) +                                                                                 \
            PHASE_START] = {.type = MS_PARAM_DOUBLE,                                               \
                            .name = L "_phase_start",                                              \
                            .label = L " Phase Start",                                             \
                            .hint = "Shifts wave " L " along its travel (1: a whole wave).",       \
                            .display_min = -5.0,                                                   \
                            .display_max = 5.0},                                                   \
        [(first) + PHASE_SPEED] = {.type = MS_PARAM_DOUBLE,                                        \
                                   .name = L "_phase_speed",                                       \
                                   .label = L " Phase Speed",                                      \
                                   .hint = "How many waves " L " travels per second.",             \
                                   .def = (speed),                                                 \
                                   .display_min = -5.0,                                            \
                                   .display_max = 5.0}
static const MsParam waves_params[] = {
    WAVE_PARAMS_OF(V_WAVE, "A", 0.06, 6.0, 45.0, 1.0),
    WAVE_PARAMS_OF(V_WAVE + WAVE_PARAMS, "B", 0.12, 3.0, 15.0, -1.0),
    [V_Z_DIST] = {.type = MS_PARAM_DOUBLE,
                  .name = "z_dist",
                  .label = "Z Dist",
                  .hint = "Zooms out of the Source and the waves.",
                  .def = 1.0,
                  .min = 0.01,
                  .max = MS_UNBOUNDED,
                  .display_min = 0.1,
                  .display_max = 5.0},
    [V_WRAP_X] = MS_PARAM_WRAP_X(0),
    [V_WRAP_Y] = MS_PARAM_WRAP_Y(0),
    [V_FILTER] = MS_PARAM_WARP_FILTER(0),
    MASK_PARAMS(V_MASK_USE, V_BLUR_MASK, V_INVERT_MASK),
    CROP_PARAMS(V_CROP_LEFT),
};

static int render_waves(const MsRender *r) {
    const double *v = r->values;
    const double w = r->frame_width, pi = 3.14159265358979323846;
    MsKaleidoJob j = {.kind = MS_WARP_WAVES,
                      .filter = v[V_FILTER] != 0,
                      .wrap_x = (int)v[V_WRAP_X],
                      .wrap_y = (int)v[V_WRAP_Y],
                      .crop = {(float)v[V_CROP_LEFT], (float)v[V_CROP_LEFT + 1],
                               (float)v[V_CROP_LEFT + 3], (float)v[V_CROP_LEFT + 2]},
                      .cx = (float)(0.5 * w),
                      .cy = (float)(0.5 * r->frame_height),
                      .amount = 1.0f,
                      .zoom = (float)v[V_Z_DIST]};
    for (int k = 0; k < 2; ++k) {
        const double *p = v + V_WAVE + k * WAVE_PARAMS;
        const double travel = p[ANGLE] * pi / 180.0,
                     moves = (p[ANGLE] + p[DISPLACE_ANGLE]) * pi / 180.0;
        const double wavenumber = 2.0 * pi * 2.0 * p[FREQUENCY] / fmax(w, 1.0);
        const double amp = p[AMPLITUDE] * 0.5 * w;
        const double phase = p[PHASE_START] + p[PHASE_SPEED] * r->time / 24.0;
        j.wave[k][0] = (float)(wavenumber * cos(travel));
        j.wave[k][1] = (float)(wavenumber * sin(travel));
        j.wave[k][2] = (float)(amp * cos(moves));
        j.wave[k][3] = (float)(amp * sin(moves));
        j.wave[k][4] = (float)(2.0 * pi * (phase - floor(phase))); // (a whole number: the same)
    }
    return ms_kaleido_render(r, &j, v[V_MASK_USE], v[V_INVERT_MASK], v[V_BLUR_MASK]);
}

// The waves move over time with a Phase Speed.
static int waves_varying(const double *v) {
    return v[V_WAVE + PHASE_SPEED] != 0 || v[V_WAVE + WAVE_PARAMS + PHASE_SPEED] != 0;
}
static const char *const waves_varying_params[] = {"A_phase_speed", "B_phase_speed", NULL};

const MsEffect ms_warpwaves2_effect = {
    .id = MS_ID("WarpWaves2"),
    .label = "MS_WarpWaves2",
    .description = "Two waves rippling the Source, each its own direction, size and speed.",
    MS_CLIPS(clips),
    MS_PARAMS(waves_params),
    .render = render_waves,
    .varying = waves_varying,
    .varying_params = waves_varying_params,
};

// ---------------------------------------------------------------- MS_WarpDrops

// Ripples from the bright spots of the Centers input (the Source's, unconnected): its pixels
// of luma l above Threshold Cntrs weigh l from 1 up, (l - Threshold) / (1 - Threshold) below;
// each region of them (sides touching) is a drop at its weights' centroid, the first Max
// Centers from the bottom row up (src/halide/drops_generator.cpp). Drop of weight w at c
// moves the place of pixel p (Z Dist x (p - the frame's centre), from the centre) by d (p - c
// turned by -Rotate Rel H, its y over Rel Height) x -Amplitude x 500 w / W sin(2 pi (2
// Frequency / W) |d| - 2 pi (Phase Start + Phase Speed x seconds)) / |d|, eased in over
// Inner Radius -+ Inner Softness / 2 and out over Outer Radius -+ Outer Softness / 2
// (quadratic eases); the Mask scales the move.
static const MsClip drops_clips[] = {
    {"Source", "Source", 0.0f, 0, 0},
    {"Centers", "Centers", 0.0f, 1, 0},
    {"Mask", "Mask", 0.0f, 1, 1},
};
enum { DROPS_CENTERS = 1 };
enum {
    D_AMPLITUDE,
    D_FREQUENCY,
    D_REL_HEIGHT,
    D_ROTATE_REL_H,
    D_THRESHOLD,
    D_MAX_CENTERS,
    D_PHASE_START,
    D_PHASE_SPEED,
    D_INNER_RADIUS,
    D_INNER_SOFTNESS,
    D_OUTER_RADIUS,
    D_OUTER_SOFTNESS,
    D_Z_DIST,
    D_WRAP_X,
    D_WRAP_Y,
    D_FILTER,
    D_BLUR_MASK,
    D_INVERT_MASK,
    D_MASK_USE,
    D_CROP_LEFT, // right, top, bottom
    D_SHOW_FREQUENCY = D_CROP_LEFT + 4,
    D_SHOW_OUTER_RADIUS,
    D_SHOW_INNER_RADIUS,
    D_SHOW_ROTATE_REL_H,
};
#define DROPS_RADIUS(id, n, l, h, d, lo, dm)                                                       \
    [id] = {.type = MS_PARAM_WIDTH,                                                                \
            .name = (n),                                                                           \
            .label = (l),                                                                          \
            .hint = (h),                                                                           \
            .def = (d),                                                                            \
            .min = (lo),                                                                           \
            .max = MS_UNBOUNDED,                                                                   \
            .display_max = (dm)}
static const MsParam drops_params[] = {
    [D_AMPLITUDE] = {.type = MS_PARAM_DOUBLE,
                     .name = "amplitude",
                     .label = "Amplitude",
                     .hint = "How far the drops' ripples move the Source.",
                     .def = 1.0,
                     .min = 0.0,
                     .max = MS_UNBOUNDED,
                     .display_max = 5.0},
    [D_FREQUENCY] = {.type = MS_PARAM_DOUBLE,
                     .name = "frequency",
                     .label = "Frequency",
                     .hint = "How many ripples across the frame.",
                     .def = 8.0,
                     .min = 0.0,
                     .max = MS_UNBOUNDED,
                     .display_min = 1.0,
                     .display_max = 50.0},
    [D_REL_HEIGHT] = {.type = MS_PARAM_DOUBLE,
                      .name = "rel_height",
                      .label = "Rel Height",
                      .hint = "Stretches the ripples up (below 1: squashes them).",
                      .def = 1.0,
                      .min = 0.01,
                      .max = MS_UNBOUNDED,
                      .display_min = 0.1,
                      .display_max = 5.0},
    ANGLE_PARAM(D_ROTATE_REL_H, "rotate_rel_h", "Rotate Rel H",
                "Turns the direction Rel Height stretches the ripples."),
    [D_THRESHOLD] = {.type = MS_PARAM_DOUBLE,
                     .name = "threshold_cntrs",
                     .label = "Threshold Cntrs",
                     .hint = "The Centers' spots brighter than this start drops.",
                     .def = 0.6,
                     .min = 0.0,
                     .max = 1.0,
                     .display_max = 1.0},
    [D_MAX_CENTERS] = {.type = MS_PARAM_DOUBLE,
                       .name = "max_centers",
                       .label = "Max Centers",
                       .hint = "At most this many drops (the lowest spots first).",
                       .def = 20.0,
                       .min = 1.0,
                       .max = MS_DROPS_MAX,
                       .display_min = 1.0,
                       .display_max = MS_DROPS_MAX},
    [D_PHASE_START] = {.type = MS_PARAM_DOUBLE,
                       .name = "phase_start",
                       .label = "Phase Start",
                       .hint = "Moves the ripples outwards (1: a whole ripple).",
                       .display_min = -5.0,
                       .display_max = 5.0},
    [D_PHASE_SPEED] = {.type = MS_PARAM_DOUBLE,
                       .name = "phase_speed",
                       .label = "Phase Speed",
                       .hint = "How many ripples move outwards per second.",
                       .display_min = -5.0,
                       .display_max = 5.0},
    DROPS_RADIUS(D_INNER_RADIUS, "inner_radius", "Inner Radius",
                 "No ripples within this distance of a drop.", 0.0, 0.0, 0.5),
    DROPS_RADIUS(D_INNER_SOFTNESS, "inner_softness", "Inner Softness",
                 "How gradually the ripples start round the Inner Radius.", 0.05, 0.0014, 0.5),
    DROPS_RADIUS(D_OUTER_RADIUS, "outer_radius", "Outer Radius",
                 "No ripples beyond this distance of a drop.", 0.25, 0.0, 1.0),
    DROPS_RADIUS(D_OUTER_SOFTNESS, "outer_softness", "Outer Softness",
                 "How gradually the ripples end round the Outer Radius.", 0.25, 0.0028, 0.5),
    [D_Z_DIST] = {.type = MS_PARAM_DOUBLE,
                  .name = "z_dist",
                  .label = "Z Dist",
                  .hint = "Zooms out of the Source.",
                  .def = 1.0,
                  .min = 0.01,
                  .max = MS_UNBOUNDED,
                  .display_min = 0.1,
                  .display_max = 5.0},
    [D_WRAP_X] = MS_PARAM_WRAP_X(0),
    [D_WRAP_Y] = MS_PARAM_WRAP_Y(0),
    [D_FILTER] = MS_PARAM_WARP_FILTER(0),
    MASK_PARAMS(D_MASK_USE, D_BLUR_MASK, D_INVERT_MASK),
    CROP_PARAMS(D_CROP_LEFT),
    MS_SHOW(D_SHOW_FREQUENCY, "ShowFrequency", "Show Frequency"),
    MS_SHOW(D_SHOW_OUTER_RADIUS, "ShowOuterRadius", "Show Outer Radius"),
    MS_SHOW(D_SHOW_INNER_RADIUS, "ShowInnerRadius", "Show Inner Radius"),
    MS_SHOW(D_SHOW_ROTATE_REL_H, "ShowRotateRelH", "Show Rotate Rel H"),
};

static int render_drops(const MsRender *r) {
    const double *v = r->values;
    const double w = fmax(r->frame_width, 1.0), pi = 3.14159265358979323846;
    const double phase = v[D_PHASE_START] + v[D_PHASE_SPEED] * r->time / 24.0;
    MsKaleidoJob j = {.kind = MS_WARP_DROPS,
                      .filter = v[D_FILTER] != 0,
                      .wrap_x = (int)v[D_WRAP_X],
                      .wrap_y = (int)v[D_WRAP_Y],
                      .crop = {(float)v[D_CROP_LEFT], (float)v[D_CROP_LEFT + 1],
                               (float)v[D_CROP_LEFT + 3], (float)v[D_CROP_LEFT + 2]},
                      .cx = (float)(0.5 * r->frame_width),
                      .cy = (float)(0.5 * r->frame_height),
                      .amount = 1.0f,
                      .zoom = (float)v[D_Z_DIST],
                      .rotate = (float)v[D_ROTATE_REL_H],
                      .inner = (float)v[D_INNER_RADIUS],
                      .outer = (float)v[D_OUTER_RADIUS],
                      .centres_clip = DROPS_CENTERS,
                      .slots = (int)fmin(fmax(floor(v[D_MAX_CENTERS] + 0.5), 1.0), MS_DROPS_MAX),
                      .rounds = ms_regions_rounds(r->width, r->height),
                      .threshold = (float)v[D_THRESHOLD],
                      // (500 / W: a pixel of the Centers weighs as much at any size)
                      .drop_amp = (float)(v[D_AMPLITUDE] * 500.0 / w),
                      .drop_k = (float)(2.0 * pi * 2.0 * v[D_FREQUENCY] / w),
                      .drop_phase = (float)(2.0 * pi * (phase - floor(phase))),
                      .drop_aspect = (float)(1.0 / fmax(v[D_REL_HEIGHT], 1e-6)),
                      .inner_soft = (float)fmax(v[D_INNER_SOFTNESS], 1e-6),
                      .outer_soft = (float)fmax(v[D_OUTER_SOFTNESS], 1e-6)};
    return ms_kaleido_render(r, &j, v[D_MASK_USE], v[D_INVERT_MASK], v[D_BLUR_MASK]);
}

// The ripples move over time with a Phase Speed.
static int drops_varying(const double *v) { return v[D_PHASE_SPEED] != 0; }
static const char *const drops_varying_params[] = {"phase_speed", NULL};

// The viewer, round the frame's centre, each ellipse Rel Height high and turned by Rotate Rel
// H: the outer radius (green), the inner one (red), a ripple's length (W / 2 Frequency,
// orange) with Rel Height's arrow, Rotate Rel H's.
#define DROPS_ELLIPSE(sh, sz, f, pw, ...)                                                          \
    {.kind = MS_OVERLAY_ELLIPSE,                                                                   \
     .colour = __VA_ARGS__,                                                                        \
     .show = (sh),                                                                                 \
     .size = (sz),                                                                                 \
     .rel_y = "rel_height",                                                                        \
     .factor = (f),                                                                                \
     .turn = "rotate_rel_h",                                                                       \
     .per_width = (pw)}
static const MsOverlay drops_overlay[] = {
    DROPS_ELLIPSE("ShowOuterRadius", "outer_radius", 0.0, 0, MS_OVERLAY_GREEN),
    DROPS_ELLIPSE("ShowInnerRadius", "inner_radius", 0.0, 0, MS_OVERLAY_RED),
    DROPS_ELLIPSE("ShowFrequency", "frequency", 0.5, 1, MS_OVERLAY_ORANGE),
    {.kind = MS_OVERLAY_ARROW_Y,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowFrequency",
     .size = "frequency",
     .rel_y = "rel_height",
     .factor = 0.5,
     .turn = "rotate_rel_h",
     .per_width = 1},
    {.kind = MS_OVERLAY_ANGLE,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowRotateRelH",
     .size = "rotate_rel_h"},
};

const MsEffect ms_warpdrops_effect = {
    .id = MS_ID("WarpDrops"),
    .label = "MS_WarpDrops",
    .description = "Ripples spreading from the bright spots of the Centers input, as drops on "
                   "water.",
    MS_CLIPS(drops_clips),
    MS_PARAMS(drops_params),
    .render = render_drops,
    .varying = drops_varying,
    .varying_params = drops_varying_params,
    MS_OVERLAYS(drops_overlay),
};
