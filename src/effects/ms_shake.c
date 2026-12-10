// MS_Shake: the Source shaken over time, as a camera's shake (src/halide/shake_generator.cpp:
// the moves and the warp; what each parameter does is there):
//   - per axis (X, Y: moves, Z: a zoom, Tilt: a turn round the frame's centre) a random motion
//     (Rand Amp at Frequency x Rand Freq, by the Style) and a wave (Wave Amp at Frequency x
//     Wave Freq), all times Amplitude, Phase and the axis' Phase shifting them in time
//     (seconds); the times in 24ths of a second whatever the project's rate (as the reference's)
//   - per channel an amplitude, a phase (seconds) and a random part of its own (RGB Randomness)
//   - Motion Blur: the average from the frame's place to Mo Blur Length of the way to the next
//     frame's
//   - Wrap X / Y and the Crops as MS_Distort's (the Crops in whole pixels); the Mask: Post-effect
//   mixes the result over the
//     Source, Pre-effect moves the masked Source (the mask with it) over the Source

#include <math.h>
#include <stdlib.h>

#include "common/defines.h"
#include "common/effect.h"
#include "common/mask.h"
#include "effects/input.h"
#include "effects/mask_input.h"
#include "effects/warp.h"
#include "engine/engine.h"

static const MsClip clips[] = {
    {"Source", "Source", 0.0f, 0, 0},
    {"Mask", "Mask", 0.0f, 1, 1},
};
enum { SOURCE, MASK };

static const char *const styles[] = {"Normal", "Twitchy", "Jumpy"};
static const char *const apply[] = {"Post-effect", "Pre-effect"};

// An axis' parameters (from its first: AXIS_PARAMS of them).
enum { RAND_AMP, RAND_FREQ, WAVE_AMP, WAVE_FREQ, AXIS_PHASE, AXIS_PARAMS };
enum {
    STYLE,
    APPLY_MASK,
    AMPLITUDE,
    FREQUENCY,
    PHASE,
    STILLNESS,
    TWITCH_FREQUENCY,
    DRIFT,
    CENTER_BIAS,
    Z_DIST,
    MOTION_BLUR,
    MO_BLUR_LENGTH,
    SEED,
    WRAP_X,
    WRAP_Y,
    AXIS_X,
    AXIS_Y = AXIS_X + AXIS_PARAMS,
    AXIS_Z = AXIS_Y + AXIS_PARAMS,
    AXIS_TILT = AXIS_Z + AXIS_PARAMS,
    RED_AMPLITUDE = AXIS_TILT + AXIS_PARAMS,
    GREEN_AMPLITUDE,
    BLUE_AMPLITUDE,
    RED_PHASE,
    GREEN_PHASE,
    BLUE_PHASE,
    RGB_RANDOMNESS,
    RGB_FREQUENCY,
    BLUR_MASK,
    INVERT_MASK,
    MASK_USE,
    CROP_LEFT, // right, top, bottom
};

// A scale from 0, its slider to `dm`.
#define SCALE(id, n, l, h, d, dm)                                                                  \
    [id] = {.type = MS_PARAM_DOUBLE,                                                               \
            .name = (n),                                                                           \
            .label = (l),                                                                          \
            .hint = (h),                                                                           \
            .def = (d),                                                                            \
            .min = 0.0,                                                                            \
            .max = MS_UNBOUNDED,                                                                   \
            .display_max = (dm)}
// A frequency (from 0.01), its slider to `dm`.
#define FREQ(id, n, l, h, d, dm)                                                                   \
    [id] = {.type = MS_PARAM_DOUBLE,                                                               \
            .name = (n),                                                                           \
            .label = (l),                                                                          \
            .hint = (h),                                                                           \
            .def = (d),                                                                            \
            .min = 0.0,                                                                            \
            .max = MS_UNBOUNDED,                                                                   \
            .display_min = 0.1,                                                                    \
            .display_max = (dm)}
// A phase (seconds), its slider -dm..dm.
#define PHASE_OF(id, n, l, h, dm)                                                                  \
    [id] = {.type = MS_PARAM_DOUBLE,                                                               \
            .name = (n),                                                                           \
            .label = (l),                                                                          \
            .hint = (h),                                                                           \
            .display_min = -(dm),                                                                  \
            .display_max = (dm)}
// An axis' amplitude: X, Y, Z a width, Tilt degrees (`angle`).
#define AXIS_AMP(id, n, l, h, d, angle)                                                            \
    [id] = {.type = (angle) ? MS_PARAM_DOUBLE : MS_PARAM_WIDTH,                                    \
            .name = (n),                                                                           \
            .label = (l),                                                                          \
            .hint = (h),                                                                           \
            .def = (d),                                                                            \
            .min = 0.0,                                                                            \
            .max = MS_UNBOUNDED,                                                                   \
            .display_max = (angle) ? 90.0 : 0.25}
#define AXIS_PARAMS_OF(first, n, L, what, rand_def, angle)                                         \
    AXIS_AMP((first) + RAND_AMP, n "_rand_amp", L " Rand Amp",                                     \
             "How far the random shake " what ".", rand_def, angle),                               \
        FREQ((first) + RAND_FREQ, n "_rand_freq", L " Rand Freq",                                  \
             "How fast the random shake " what ", times Frequency.", 1.0, 5.0),                    \
        AXIS_AMP((first) + WAVE_AMP, n "_wave_amp", L " Wave Amp",                                 \
                 "How far a regular wave " what ".", 0.0, angle),                                  \
        FREQ((first) + WAVE_FREQ, n "_wave_freq", L " Wave Freq",                                  \
             "The wave's cycles per second, times Frequency.", 0.5, 5.0),                          \
        PHASE_OF((first) + AXIS_PHASE, n "_phase", L " Phase",                                     \
                 "Shifts this axis' shake in time (seconds).", 5.0)

static const MsParam params[] = {
    [STYLE] = {.type = MS_PARAM_CHOICE,
               .name = "Style",
               .label = "Style",
               .hint = "Normal: a smooth random shake; Twitchy: bursts of jitter between still "
                       "spells; Jumpy: jumps between held places that drift.",
               .entries = styles,
               .entry_count = 3},
    [APPLY_MASK] = {.type = MS_PARAM_CHOICE,
                    .name = "apply_mask",
                    .label = "Apply Mask",
                    .hint = "Post-effect mixes the result with the Source by the Mask; "
                            "Pre-effect shakes the masked part of the Source over it.",
                    .entries = apply,
                    .entry_count = 2},
    SCALE(AMPLITUDE, "amplitude", "Amplitude", "Scales the whole shake.", 1.0, 5.0),
    FREQ(FREQUENCY, "frequency", "Frequency", "How fast the whole shake goes.", 8.0, 30.0),
    PHASE_OF(PHASE, "phase", "Phase", "Shifts the whole shake in time (seconds).", 5.0),
    MS_FRACTION(STILLNESS, "stillness", "Stillness",
                "Twitchy: about the fraction of the time it stays still.", 0.7),
    FREQ(TWITCH_FREQUENCY, "twitch_frequency", "Twitch Frequency",
         "Twitchy: how often it starts and stops.", 2.0, 30.0),
    MS_FRACTION(DRIFT, "drift", "Drift", "Jumpy: how fast it drifts between jumps.", 0.3),
    MS_FRACTION(CENTER_BIAS, "center_bias", "Center Bias",
                "Jumpy: how much it is pulled back to the centre.", 0.0),
    [Z_DIST] = {.type = MS_PARAM_DOUBLE,
                .name = "z_dist",
                .label = "Z Dist",
                .hint = "Zooms out of the Source.",
                .def = 1.0,
                .min = 0.01,
                .max = MS_UNBOUNDED,
                .display_min = 0.1,
                .display_max = 2.0},
    [MOTION_BLUR] = {.type = MS_PARAM_BOOL,
                     .name = "motion_blur",
                     .label = "Motion Blur",
                     .hint = "Blurs the Source along its motion to the next frame."},
    SCALE(MO_BLUR_LENGTH, "mo_blur_length", "Mo Blur Length",
          "The motion blur's length (1: the whole motion to the next frame).", 1.0, 5.0),
    MS_RELATIVE(SEED, "seed", "Seed", "Another random shake.", 0.0),
    [WRAP_X] = MS_PARAM_WRAP_X(0),
    [WRAP_Y] = MS_PARAM_WRAP_Y(0),
    AXIS_PARAMS_OF(AXIS_X, "x", "X", "moves the Source sideways", 0.1, 0),
    AXIS_PARAMS_OF(AXIS_Y, "y", "Y", "moves the Source up and down", 0.05, 0),
    AXIS_PARAMS_OF(AXIS_Z, "z", "Z", "zooms the Source", 0.0, 0),
    AXIS_PARAMS_OF(AXIS_TILT, "tilt", "Tilt", "turns the Source (degrees)", 0.0, 1),
    SCALE(RED_AMPLITUDE, "red_amplitude", "Red Amplitude", "Scales the red channel's shake.", 1.0,
          5.0),
    SCALE(GREEN_AMPLITUDE, "green_amplitude", "Green Amplitude",
          "Scales the green channel's shake.", 1.0, 5.0),
    SCALE(BLUE_AMPLITUDE, "blue_amplitude", "Blue Amplitude", "Scales the blue channel's shake.",
          1.0, 5.0),
    PHASE_OF(RED_PHASE, "red_phase", "Red Phase", "Shifts the red channel's shake in time.", 0.1),
    PHASE_OF(GREEN_PHASE, "green_phase", "Green Phase", "Shifts the green channel's shake in time.",
             0.1),
    PHASE_OF(BLUE_PHASE, "blue_phase", "Blue Phase", "Shifts the blue channel's shake in time.",
             0.1),
    SCALE(RGB_RANDOMNESS, "RGB_randomness", "RGB Randomness",
          "A random shake of each colour channel apart (times the Rand Amps).", 0.0, 5.0),
    FREQ(RGB_FREQUENCY, "RGB_frequency", "RGB Frequency",
         "Changes the colour channels' own random shakes.", 2.0, 30.0),
    [BLUR_MASK] = MS_PARAM_BLUR_MASK(0.00625, 0.5),
    [INVERT_MASK] = MS_PARAM_INVERT_MASK("Shake where the Mask is black."),
    [MASK_USE] = MS_PARAM_MASK_USE,
    [CROP_LEFT] = MS_PARAM_CROP_LEFT(0),
    [CROP_LEFT + 1] = MS_PARAM_CROP_RIGHT(0),
    [CROP_LEFT + 2] = MS_PARAM_CROP_TOP(0),
    [CROP_LEFT + 3] = MS_PARAM_CROP_BOTTOM(0),
};

// One render: the images and settings of the kernels.
typedef struct {
    const double *v;
    double time, half_w, half_h;
    MsImage *source, *axes, *moves, *longest, *output;
    MsMask *mask;
} Job;

// The colour channels shaken apart: amplitudes or phases not the same, or their own random
// parts (the reference's alpha is then 0.99 times the mean of the channels' reads).
static int channels_apart(const double *v) {
    return v[RED_AMPLITUDE] != v[GREEN_AMPLITUDE] || v[RED_AMPLITUDE] != v[BLUE_AMPLITUDE] ||
           v[RED_PHASE] != v[GREEN_PHASE] || v[RED_PHASE] != v[BLUE_PHASE] ||
           v[RGB_RANDOMNESS] != 0.0;
}

static int run(MsApi api, void *user) {
    const Job *j = user;
    const double *v = j->v;
    int status = ms_mask_run(j->mask, api);
    if (status != 0)
        return status;
    const int blur = v[MOTION_BLUR] != 0 && v[MO_BLUR_LENGTH] > 0.0;
    status = MS_KERNEL(
        MS_K_SHAKE_MOVES, api, MS_FLOAT("time", j->time), MS_FLOAT("frame_step", 1.0 / 24.0),
        MS_FLOAT("blur_length", blur ? v[MO_BLUR_LENGTH] : 0.0),
        MS_INT("seed", (int)floor(v[SEED] * 1000.0 + 0.5)), MS_INT("style", (int)v[STYLE]),
        MS_FLOAT("amplitude", v[AMPLITUDE]), MS_FLOAT("frequency", v[FREQUENCY]),
        MS_FLOAT("phase", v[PHASE]), MS_FLOAT("stillness", v[STILLNESS]),
        MS_FLOAT("twitch", v[TWITCH_FREQUENCY]), MS_FLOAT("drift", v[DRIFT]),
        MS_FLOAT("bias", v[CENTER_BIAS]), MS_FLOAT("z_dist", v[Z_DIST]),
        MS_FLOAT("half_w", j->half_w), MS_FLOAT("half_h", j->half_h), MS_IMAGE("axes", j->axes),
        MS_FLOAT("amp_r", v[RED_AMPLITUDE]), MS_FLOAT("amp_g", v[GREEN_AMPLITUDE]),
        MS_FLOAT("amp_b", v[BLUE_AMPLITUDE]), MS_FLOAT("phase_r", v[RED_PHASE]),
        MS_FLOAT("phase_g", v[GREEN_PHASE]), MS_FLOAT("phase_b", v[BLUE_PHASE]),
        MS_FLOAT("rgb", v[RGB_RANDOMNESS]), MS_FLOAT("rgb_frequency", v[RGB_FREQUENCY]),
        MS_IMAGE("moves", j->moves), MS_IMAGE("longest", j->longest));
    if (status != 0)
        return status;
    // The samples the longest motion blur needs (its major axis, and a pixel partly covered at
    // each end); without it, a bilinear read (two samples).
    int samples = 2;
    if (blur) {
        status = halide_copy_to_host(NULL, &j->longest->b);
        if (status != 0)
            return status;
        const double longest = ((const float *)j->longest->b.host)[0];
        samples = (int)fmin(ceil(longest), 1e6) + 3;
    }
    return MS_KERNEL(
        MS_K_SHAKE_WARP, api, MS_IMAGE("source", j->source),
        MS_IMAGE("mask_value", &j->mask->value), MS_IMAGE("moves", j->moves), MS_INT("blur", blur),
        MS_INT("samples", samples), MS_FLOAT("half_w", j->half_w), MS_FLOAT("half_h", j->half_h),
        MS_INT("wrap_x", (int)v[WRAP_X]), MS_INT("wrap_y", (int)v[WRAP_Y]),
        MS_FLOAT("crop_l", floor(v[CROP_LEFT])), MS_FLOAT("crop_r", floor(v[CROP_LEFT + 1])),
        MS_FLOAT("crop_b", floor(v[CROP_LEFT + 3])), MS_FLOAT("crop_t", floor(v[CROP_LEFT + 2])),
        MS_INT("pre_effect", v[APPLY_MASK] == 1),
        MS_FLOAT("alpha_gain", channels_apart(v) ? 0.99 : 1.0), MS_IMAGE("output", j->output));
}

static int render(const MsRender *r) {
    const double *v = r->values;
    // Per axis: Rand Amp, Rand Freq, Wave Amp, Wave Freq, Phase (the moves' `axes`).
    float axes[4 * AXIS_PARAMS], moves[12 * 3], longest[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (int a = 0; a < 4; ++a)
        for (int k = 0; k < AXIS_PARAMS; ++k)
            axes[a * AXIS_PARAMS + k] = (float)v[AXIS_X + a * AXIS_PARAMS + k];
    MsImage source, output, axes_image, moves_image, longest_image;
    ms_input_image(&source, r, SOURCE);
    ms_output_image(&output, r);
    ms_image(&axes_image, axes, AXIS_PARAMS, AXIS_PARAMS, 4, 1);
    ms_image(&moves_image, moves, 12, 12, 3, 1);
    ms_image(&longest_image, longest, 4, 4, 1, 1);
    longest_image.b.dimensions = 1;
    float *mask_pixels = malloc(ms_mask_floats(r, MASK) * sizeof(float) + sizeof(float));
    if (!mask_pixels)
        return ms_out_of_memory(r);
    MsMask mask;
    ms_mask_init(&mask, r, MASK, SOURCE, &source, mask_pixels, v[MASK_USE], v[INVERT_MASK],
                 v[BLUR_MASK]);
    Job j = {.v = v,
             .time = r->time / 24.0,
             .half_w = 0.5 * r->frame_width,
             .half_h = 0.5 * r->frame_height,
             .source = &source,
             .axes = &axes_image,
             .moves = &moves_image,
             .longest = &longest_image,
             .output = &output,
             .mask = &mask};
    MsImage *const inputs[] = {&source, mask.input, &axes_image};
    MsImage *const between[] = {ms_mask_between(&mask), &moves_image, &longest_image};
    const int ok = ms_run(run, &j, inputs, ARRAY_SIZE(inputs), between, ARRAY_SIZE(between),
                          &output, r->info, r->err, r->err_size);
    free(mask_pixels);
    return ok;
}

// Still when nothing moves: no amplitude, or no random and no wave on any axis.
static int varying(const double *v) {
    if (v[AMPLITUDE] == 0.0 || v[FREQUENCY] == 0.0)
        return 0;
    for (int a = 0; a < 4; ++a) {
        const double *p = v + AXIS_X + a * AXIS_PARAMS;
        if ((p[RAND_AMP] != 0.0 && p[RAND_FREQ] != 0.0) ||
            (p[WAVE_AMP] != 0.0 && p[WAVE_FREQ] != 0.0))
            return 1;
    }
    return 0;
}
static const char *const varying_params[] = {
    "amplitude",      "frequency",     "x_rand_amp",     "x_rand_freq", "x_wave_amp",
    "x_wave_freq",    "y_rand_amp",    "y_rand_freq",    "y_wave_amp",  "y_wave_freq",
    "z_rand_amp",     "z_rand_freq",   "z_wave_amp",     "z_wave_freq", "tilt_rand_amp",
    "tilt_rand_freq", "tilt_wave_amp", "tilt_wave_freq", NULL};

const MsEffect ms_shake_effect = {
    .id = MS_ID("Shake"),
    .label = "MS_Shake",
    .description = "Shakes the Source over time like a handheld or bumped camera: random and "
                   "wave motions, zoom and tilt, each colour channel its own, with motion blur.",
    MS_CLIPS(clips),
    MS_PARAMS(params),
    .render = render,
    .varying = varying,
    .varying_params = varying_params,
};
