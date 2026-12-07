// MS_LensFlare: one lens flare, its elements (Glare's: glows, rays, sectors, rings) placed
// along the axis from the Pivot through the Hotspot (src/halide/lensflare_generator.cpp).
//   - the lens (a JSON text, glare_style.c in lens mode): each element at pivot + center x
//     (hotspot - pivot), sized by Scale Widths (x 1.375, Glare's size unit), scaled by its
//     distance to the pivot as it asks, its brightness x its colours v -> v^(1 / Gamma), then
//     x Color and saturated by Saturation (glare_style.c lit(), ms_lens_colour); the elements at
//     the hotspot (center 1) by the Hotspot settings, the others by the Other ones, the rays
//     also by the Rays ones
//   - the Center and Edge Triggers: the whole flare brighter and wider when the hotspot is
//     near the pivot, or near the frame's edges
//   - the Occlusion input: the flare hidden by its alpha (or luma) around the hotspot; the
//     Diffraction Glow: its edges near the hotspot glow
//   - the Atmosphere: the elements (but those that ignore it) x a noise over the frame,
//     changing over time (MillSaph's own noise)
//   - the finish: Brightness, Hue Shift, Blur Flare; screened over (or
//     added to) the Source x Bg Brightness, or alone; Tint Bg Whites, Affect Alpha
// The Preset menu picks one of MillSaph's own lenses (presets/lensflare) instead of the Lens
// text. Scale Widths, Blur Flare and the triggers' sizes are "normalised" values, so hosts show
// them in pixels; Hotspot and Pivot are positions.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/defines.h"
#include "common/effect.h"
#include "common/mutex.h"
#include "common/process.h"
#include "effects/atmosphere.h"
#include "effects/glare_style.h"
#include "effects/input.h"
#include "effects/pixels.h"
#include "effects/profile.h"
#include "engine/engine.h"
#include "halide/lensflare_noise_layout.h"
#include "lensflare_presets.h" // (generated from presets/lensflare)

// Inputs: clip, label in the host, value where there is no image, optional, mask.
static const MsClip clips[] = {
    {"Source", "Source", 0.0f, 0, 0},
    {"Occlusion", "Occlusion", 0.0f, 1, 0},
};
enum { SOURCE, OCCLUSION };

static const char *const combine_entries[] = {"Screen", "Add", "Flare Only"};
static const char *const occlusion_entries[] = {"None", "Luma", "Alpha"};

enum {
    PRESET,
    EDIT_LENS,
    LENS,
    SCALE_WIDTHS,
    REL_HEIGHTS,
    BLUR_FLARE,
    HOTSPOT,
    HOTSPOT_Y,
    PIVOT,
    PIVOT_Y,
    BRIGHTNESS,
    COLOR,
    COLOR_G,
    COLOR_B,
    GAMMA,
    SATURATION,
    HUE_SHIFT,
    RAYS_BRIGHTNESS,
    RAYS_ROTATE,
    RAYS_NUM_SCALE,
    RAYS_LENGTH,
    RAYS_THICKNESS,
    HOTSPOT_BRIGHT,
    HOTSPOT_COLOR,
    HOTSPOT_COLOR_G,
    HOTSPOT_COLOR_B,
    OTHER_BRIGHTNESS,
    OTHER_COLOR,
    OTHER_COLOR_G,
    OTHER_COLOR_B,
    OTHER_WIDTH,
    BG_BRIGHTNESS,
    COMBINE,
    TINT_BG_WHITES,
    AFFECT_ALPHA,
    EDGE_WIDTH,
    EDGE_FALLOFF,
    EDGE_SCALE_BRIGHTNESS,
    EDGE_SCALE_WIDTHS,
    CENTER_RADIUS,
    CENTER_FALLOFF,
    CENTER_SCALE_BRIGHTNESS,
    CENTER_SCALE_WIDTHS,
    OCCLUSION_SOFTNESS,
    OCCLUSION_FROM,
    INVERT_OCCLUSION,
    OCCLUSION_SCALE_BRIGHTNESS,
    OCCLUSION_SCALE_WIDTHS,
    DIFFRACTION_GLOW,
    GLOW_WIDTH,
    GLOW_RADIUS,
    GLOW_COLOR,
    GLOW_COLOR_G,
    GLOW_COLOR_B,
    ATMOSPHERE_AMP,
    ATMOSPHERE_FREQ,
    ATMOSPHERE_DETAIL,
    ATMOSPHERE_SEED,
    ATMOSPHERE_SPEED,
    FLICKER_AMP,
    FLICKER_SPEED,
    FLICKER_RANDOMNESS,
    ENABLE_MOTION_BLUR,
    SHUTTER_ANGLE,
    SHOW_SCALE_WIDTHS,
    SHOW_HOTSPOT,
    SHOW_PIVOT,
};
#define FALLOFF(id, n, l, h)                                                                       \
    [id] = {.type = MS_PARAM_DOUBLE,                                                               \
            .name = (n),                                                                           \
            .label = (l),                                                                          \
            .hint = (h),                                                                           \
            .def = 1.0,                                                                            \
            .min = 0.01,                                                                           \
            .max = MS_UNBOUNDED,                                                                   \
            .display_min = 0.01,                                                                   \
            .display_max = 5.0}
static int edit_lens(MsHost *host, char *err, size_t err_size); // (the Edit Lens button)

static const MsParam params[] = {
    [PRESET] = {.type = MS_PARAM_CHOICE,
                .name = "preset",
                .label = "Preset",
                .hint = "The lens: the Lens text, or one of MillSaph's first lenses (kept for the "
                        "scripts using them).",
                .entries = ms_lensflare_preset_menu,
                .entry_count = ARRAY_SIZE(ms_lensflare_preset_menu),
                .hidden = 1},
    [EDIT_LENS] = {.type = MS_PARAM_BUTTON,
                   .name = "edit_lens",
                   .label = "Edit Lens",
                   .hint = "Opens MillSaph's lens editor on the lens in use; what it saves "
                           "becomes the Lens text.",
                   .press = edit_lens},
    [LENS] = {.type = MS_PARAM_STRING,
              .name = "lens_",
              .label = "Lens",
              .hint = "The flare's elements, as JSON text: {\"elements\": [...]}, each a blob, "
                      "spot, ring, rays, polar_flare or fancy_spot at `center` along the axis "
                      "(1: the hotspot, 0: the pivot).",
              .def_text = ms_lensflare_default_lens,
              // up to some 400 KB: too long for the hosts' text fields (Flame stalled on each
              // change with it shown); Edit Lens edits it
              .hidden = 1},
    [SCALE_WIDTHS] = {.type = MS_PARAM_WIDTH,
                      .name = "scale_widths",
                      .label = "Scale Widths",
                      .hint = "The size of the flare's elements.",
                      .def = 0.21,
                      .min = 0.0,
                      .max = MS_UNBOUNDED,
                      .display_max = 1.0,
                      .kept = 1},
    [REL_HEIGHTS] = {.type = MS_PARAM_DOUBLE,
                     .name = "rel_heights",
                     .label = "Rel Heights",
                     .hint = "The elements' height relative to their width.",
                     .def = 1.0,
                     .min = 0.1,
                     .max = 10.0,
                     .display_min = 0.1,
                     .display_max = 10.0},
    MS_WIDTH(BLUR_FLARE, "blur_flare", "Blur Flare", "Blurs the flare.", 0.0, 0.1),
    [HOTSPOT] = {.type = MS_PARAM_POINT,
                 .name = "hotspot",
                 .label = "Hotspot",
                 .hint = "Where the light is: the flare's elements lie on the line from the "
                         "Pivot through it.",
                 .def = 0.2778,
                 .kept = 1},
    [HOTSPOT_Y] = {.type = MS_PARAM_POINT_Y, .name = "hotspot_y", .def = 0.6173, .kept = 1},
    [PIVOT] = {.type = MS_PARAM_POINT,
               .name = "pivot",
               .label = "Pivot",
               .hint = "The lens's centre: the flare's axis goes through it.",
               .def = 0.5,
               .kept = 1},
    [PIVOT_Y] = {.type = MS_PARAM_POINT_Y, .name = "pivot_y", .def = 0.5, .kept = 1},
    MS_RELATIVE(BRIGHTNESS, "brightness", "Brightness", "Scales the brightness of the flare.", 1.0),
    MS_COLOUR(COLOR, "color", "Color", "Scales the color of the flare."),
    [GAMMA] = {.type = MS_PARAM_DOUBLE,
               .name = "gamma",
               .label = "Gamma",
               .hint = "Raises the brightness of the faint elements more than the bright ones.",
               .def = 1.0,
               .min = 0.01,
               .max = MS_UNBOUNDED,
               .display_min = 1.0,
               .display_max = 3.0},
    [SATURATION] = {.type = MS_PARAM_DOUBLE,
                    .name = "saturation",
                    .label = "Saturation",
                    .hint = "The flare's saturation (0: grey).",
                    .def = 1.0,
                    .min = 0.0,
                    .max = MS_UNBOUNDED,
                    .display_max = 2.0},
    [HUE_SHIFT] = {.type = MS_PARAM_DOUBLE,
                   .name = "hue_shift",
                   .label = "Hue Shift",
                   .hint = "Turns the hue of the flare, in turns of the color wheel.",
                   .min = -MS_UNBOUNDED,
                   .max = MS_UNBOUNDED,
                   .display_min = -1.0,
                   .display_max = 1.0},
    MS_RELATIVE(RAYS_BRIGHTNESS, "rays_brightness", "Rays Brightness",
                "Scales the brightness of the rays.", 1.0),
    [RAYS_ROTATE] = {.type = MS_PARAM_ANGLE,
                     .name = "rays_rotate",
                     .label = "Rays Rotate",
                     .hint = "Turns the rays (degrees, counter-clockwise).",
                     .min = -MS_UNBOUNDED,
                     .max = MS_UNBOUNDED,
                     .display_min = -360.0,
                     .display_max = 360.0},
    MS_RELATIVE(RAYS_NUM_SCALE, "rays_num_scale", "Rays Num Scale", "Scales the number of rays.",
                1.0),
    MS_RELATIVE(RAYS_LENGTH, "rays_length", "Rays Length", "Scales the length of the rays.", 1.0),
    MS_RELATIVE(RAYS_THICKNESS, "rays_thickness", "Rays Thickness", "Scales the width of the rays.",
                1.0),
    MS_RELATIVE(HOTSPOT_BRIGHT, "hotspot_bright", "Hotspot Bright",
                "Scales the brightness of the elements at the hotspot.", 1.0),
    MS_COLOUR(HOTSPOT_COLOR, "hotspot_color", "Hotspot Color",
              "Scales the color of the elements at the hotspot."),
    MS_RELATIVE(OTHER_BRIGHTNESS, "other_brightness", "Other Brightness",
                "Scales the brightness of the elements away from the hotspot.", 1.0),
    MS_COLOUR(OTHER_COLOR, "other_color", "Other Color",
              "Scales the color of the elements away from the hotspot."),
    MS_RELATIVE(OTHER_WIDTH, "other_width", "Other Width",
                "Scales the size of the elements away from the hotspot (not the rays).", 1.0),
    MS_FRACTION(BG_BRIGHTNESS, "bg_brightness", "Bg Brightness",
                "Scales the Source under the flare.", 1.0),
    [COMBINE] = {.type = MS_PARAM_CHOICE,
                 .name = "combine",
                 .label = "Combine",
                 .hint = "How the flare goes over the Source: screened, added, or the flare "
                         "alone.",
                 .entries = combine_entries,
                 .entry_count = ARRAY_SIZE(combine_entries)},
    [TINT_BG_WHITES] = {.type = MS_PARAM_BOOL,
                        .name = "tint_bg_whites",
                        .label = "Tint Bg Whites",
                        .hint = "Tints the Source by the flare's color where the flare is."},
    [AFFECT_ALPHA] = {.type = MS_PARAM_DOUBLE,
                      .name = "affect_alpha",
                      .label = "Affect Alpha",
                      .hint = "Adds the flare to the alpha.",
                      .min = 0.0,
                      .max = 1.0,
                      .display_max = 1.0,
                      .kept = 1},
    MS_DISTANCE(EDGE_WIDTH, "edge_width", "Edge Width",
                "The Edge Triggers act when the hotspot is closer than this to the frame's edges.",
                0.15),
    [EDGE_FALLOFF] = {.type = MS_PARAM_DOUBLE,
                      .name = "edge_falloff",
                      .label = "Edge Falloff",
                      .hint = "How fast the Edge Triggers fade away from the edges.",
                      .def = 2.0,
                      .min = 0.01,
                      .max = MS_UNBOUNDED,
                      .display_min = 0.01,
                      .display_max = 5.0},
    MS_RELATIVE(EDGE_SCALE_BRIGHTNESS, "edge_scale_brightness", "Edge Scale Brightness",
                "Scales the flare's brightness at the frame's edges.", 1.5),
    MS_RELATIVE(EDGE_SCALE_WIDTHS, "edge_scale_widths", "Edge Scale Widths",
                "Scales the flare's size at the frame's edges.", 1.2),
    MS_DISTANCE(CENTER_RADIUS, "center_radius", "Center Radius",
                "The Center Triggers act when the hotspot is closer than this to the pivot.", 0.15),
    FALLOFF(CENTER_FALLOFF, "center_falloff", "Center Falloff",
            "How fast the Center Triggers fade away from the pivot."),
    MS_RELATIVE(CENTER_SCALE_BRIGHTNESS, "center_scale_brightness", "Center Scale Brightness",
                "Scales the flare's brightness near the pivot.", 1.5),
    MS_RELATIVE(CENTER_SCALE_WIDTHS, "center_scale_widths", "Center Scale Widths",
                "Scales the flare's size near the pivot.", 1.2),
    MS_WIDTH(OCCLUSION_SOFTNESS, "occlusion_softness", "Occlusion Softness",
             "The size of the area around the hotspot the Occlusion "
             "input covers to hide the flare.",
             0.0028, 0.25),
    [OCCLUSION_FROM] = {.type = MS_PARAM_CHOICE,
                        .name = "occlusion_from",
                        .label = "Occlusion From",
                        .hint = "What of the Occlusion input hides the flare: nothing, its luma "
                                "or its alpha.",
                        .def = 2,
                        .entries = occlusion_entries,
                        .entry_count = ARRAY_SIZE(occlusion_entries)},
    [INVERT_OCCLUSION] = {.type = MS_PARAM_BOOL,
                          .name = "invert_occlusion",
                          .label = "Invert Occlusion",
                          .hint = "The black areas of the Occlusion input hide the flare."},
    MS_RELATIVE(OCCLUSION_SCALE_BRIGHTNESS, "occlusion_scale_brightness",
                "Occlusion Scale Brightness",
                "Scales the flare's brightness as the Occlusion input hides it.", 1.0),
    MS_RELATIVE(OCCLUSION_SCALE_WIDTHS, "occlusion_scale_widths", "Occlusion Scale Widths",
                "Scales the flare's size as the Occlusion input hides it.", 1.0),
    MS_RELATIVE(DIFFRACTION_GLOW, "diffraction_glow", "Diffraction Glow",
                "The glow of the Occlusion input's edges near the hotspot.", 0.0),
    MS_DISTANCE(GLOW_WIDTH, "glow_width", "Glow Width", "How far the Diffraction Glow spreads.",
                0.05),
    MS_DISTANCE(GLOW_RADIUS, "glow_radius", "Glow Radius",
                "How far from the hotspot the Occlusion input's edges glow.", 0.025),
    MS_COLOUR(GLOW_COLOR, "glow_color", "Glow Color", "The color of the Diffraction Glow."),
    MS_ATMOSPHERE_PARAMS(ATMOSPHERE_AMP,
                         "How much a cloudy noise over the frame varies the flare's "
                         "brightness (0: none)."),
    [FLICKER_AMP] = {.type = MS_PARAM_DOUBLE,
                     .name = "flicker_amp",
                     .label = "Flicker Amp",
                     .hint = "How much the flare's brightness flickers over time (0: none).",
                     .min = 0.0,
                     .max = MS_UNBOUNDED,
                     .display_max = 2.0},
    MS_RELATIVE(FLICKER_SPEED, "flicker_speed", "Flicker Speed", "How fast it flickers (0: still).",
                1.0),
    MS_FRACTION(FLICKER_RANDOMNESS, "flicker_randomness", "Flicker Randomness",
                "How rarely it flickers: 0 all the time, 1 never; between, only the strongest "
                "flickers.",
                0.6),
    [ENABLE_MOTION_BLUR] = {.type = MS_PARAM_BOOL,
                            .name = "enable_motion_blur",
                            .label = "Enable Motion Blur",
                            .hint = "Blurs the flare along its elements' motion when the hotspot "
                                    "or the pivot moves (animated).",
                            .kept = 1},
    [SHUTTER_ANGLE] = {.type = MS_PARAM_DOUBLE,
                       .name = "shutter_angle",
                       .label = "Shutter Angle",
                       .hint = "How long the shutter is open, in degrees of a frame (360: a "
                               "whole frame), centred on the frame.",
                       .def = 180.0,
                       .min = 0.0,
                       .max = 360.0,
                       .display_max = 360.0,
                       .kept = 1},
    MS_SHOW(SHOW_SCALE_WIDTHS, "ShowScaleWidths", "Show Scale Widths"),
    MS_SHOW(SHOW_HOTSPOT, "ShowHotspot", "Show Hotspot"),
    MS_SHOW(SHOW_PIVOT, "ShowPivot", "Show Pivot"),
};

// The Motion Blur's samples: about one every this many pixels of travel, at most this many.
#define MOTION_SPACING 3.0
#define MOTION_SAMPLES (GLARE_MAX_ROWS / GLARE_MAX_ELEMENTS)

// One render: images and settings of the kernels.
typedef struct {
    MsImage *source, *occluder, *rows, *noise_rows, *texels, *draws, *visible, *flare, *glowed,
        *output;
    int from, invert, count, noise_count, blur, combine, tint;
    int lines; // the most lines of the rays rows (ms_lensflare_draw's loop over them)
    // the rows drawn in each part (row_part): list l's part p, l x GLARE_PARTS + p
    int parts[GLARE_DRAW_LISTS * GLARE_PARTS];
    float spot[3];  // the occlusion's disc: its centre, its radius (pixels)
    int square;     // the half side of the square of pixels it may cover
    int origin[4];  // the first pixel of the part of the occluder it reads, the image's size
    float shown[4]; // the occlusion's result: how much shows, the hotspot's shift (x, y), 1
    float gain[3], hue, saturation, blur_frac, bg, affect_alpha;
    float occluded_bright, occluded_width; // Occlusion Scale Brightness, Widths, minus 1
    float tex_gamma, tex_saturation;       // 1 / Gamma, Saturation (the images' texels)
    float flicker_amp, flicker_z, flicker_dead, flicker_scale; // (ms_lensflare_finish)
    // the Atmosphere (draw)
    MsAtmosphere atmosphere;
    // the Diffraction Glow (glowed: NULL without)
    float glow_at[2], reach, glow_frac, frame_edge, glow_gain[3];
    int glow_blur;
} Job;

// The samples of each row's profile in ms_lensflare_draw's table: 16384 (a sample every 0.25
// pixel up to 4096 pixels from an element's centre), fewer with many rows (Motion Blur's), the
// table at most 8M floats (32 MB).
static int profile_samples(int rows) {
    const int budget = (8 << 20) / (3 * (rows > 1 ? rows : 1));
    return budget > 16384 ? 16384 : budget < 1024 ? 1024 : budget;
}

// The occlusion at the hotspot (before the rows: they follow its shift); on `api`.
static int run_occlusion(MsApi api, void *user) {
    const Job *j = user;
    return MS_KERNEL(MS_K_LENSFLARE_OCCLUSION, api, MS_IMAGE("occluder", j->occluder),
                     MS_INT("from", j->from), MS_INT("invert", j->invert),
                     MS_FLOAT("centre_x", j->spot[0]), MS_FLOAT("centre_y", j->spot[1]),
                     MS_FLOAT("radius", j->spot[2]), MS_INT("reach", j->square),
                     MS_INT("origin_x", j->origin[0]), MS_INT("origin_y", j->origin[1]),
                     MS_INT("image_width", j->origin[2]), MS_INT("image_height", j->origin[3]),
                     MS_IMAGE("visible", j->visible));
}

// The elements drawn, the Diffraction Glow, the finish; on `api`.
static int run(MsApi api, void *user) {
    const Job *j = user;
    enum { PARTS = GLARE_DRAW_LISTS * GLARE_PARTS };
    MsArg args[18 + PARTS] = {MS_IMAGE("rows", j->rows),
                              MS_IMAGE("noise_rows", j->noise_rows),
                              MS_IMAGE("texels", j->texels),
                              MS_IMAGE("noise_draws", j->draws),
                              MS_IMAGE("visible", j->visible),
                              MS_INT("count", j->count > 0 ? j->count : 1),
                              MS_INT("samples", profile_samples(j->count)),
                              MS_INT("lines", j->lines),
                              MS_FLOAT("amp", j->atmosphere.amp),
                              MS_FLOAT("freq", j->atmosphere.freq),
                              MS_FLOAT("persistence", j->atmosphere.persistence),
                              MS_FLOAT("z", j->atmosphere.z),
                              MS_INT("octaves", j->atmosphere.octaves),
                              MS_FLOAT("occluded_bright", j->occluded_bright),
                              MS_FLOAT("occluded_width", j->occluded_width),
                              MS_FLOAT("tex_gamma", j->tex_gamma),
                              MS_FLOAT("tex_saturation", j->tex_saturation),
                              MS_IMAGE("flare", j->flare)};
    // (the parts' sizes: the kernel's parts_0, parts_1, ...; the profile's lensflare_any: all
    // the rows drawn by GLARE_DRAW_ANY, from row 0, the others' parts empty)
    int parts[PARTS];
    memcpy(parts, j->parts, sizeof parts);
    if (ms_profile(api)->lensflare_any) {
        int drawn = 0;
        for (int p = 0; p < PARTS; ++p) {
            drawn += parts[p];
            parts[p] = 0;
        }
        parts[GLARE_DRAW_ANY * GLARE_PARTS] = drawn;
    }
    char part_names[PARTS][12];
    int count = 18;
    for (int p = 0; p < PARTS; ++p) {
        snprintf(part_names[p], sizeof part_names[p], "parts_%d", p);
        args[count++] = MS_INT(part_names[p], parts[p]);
    }
    int status = ms_kernel(MS_K_LENSFLARE_DRAW, api, args, count);
    if (status == 0 && j->glowed)
        status =
            MS_KERNEL(MS_K_LENSFLARE_GLOW, api, MS_IMAGE("flare", j->flare),
                      MS_IMAGE("occluder", j->occluder), MS_INT("from", j->from),
                      MS_INT("invert", j->invert), MS_IMAGE("visible", j->visible),
                      MS_FLOAT("hotspot_x", j->glow_at[0]), MS_FLOAT("hotspot_y", j->glow_at[1]),
                      MS_FLOAT("reach", j->reach), MS_INT("blur", j->glow_blur),
                      MS_FLOAT("blur_frac", j->glow_frac), MS_FLOAT("frame_edge", j->frame_edge),
                      MS_FLOAT("gain_r", j->glow_gain[0]), MS_FLOAT("gain_g", j->glow_gain[1]),
                      MS_FLOAT("gain_b", j->glow_gain[2]), MS_IMAGE("output", j->glowed));
    if (status != 0)
        return status;
    const int blurred = j->blur > 0 || j->blur_frac > 0.0f;
    return MS_KERNEL(
        blurred ? MS_K_LENSFLARE_FINISH : MS_K_LENSFLARE_FINISH_SHARP, api,
        MS_IMAGE("flare", j->glowed ? j->glowed : j->flare),
        MS_IMAGE("source", j->source), MS_FLOAT("gain_r", j->gain[0]),
        MS_FLOAT("gain_g", j->gain[1]), MS_FLOAT("gain_b", j->gain[2]), MS_FLOAT("hue", j->hue),
        MS_FLOAT("saturation", j->saturation), MS_INT("blur", j->blur),
        MS_FLOAT("blur_frac", j->blur_frac), MS_FLOAT("bg", j->bg), MS_INT("combine", j->combine),
        MS_INT("tint", j->tint), MS_FLOAT("affect_alpha", j->affect_alpha),
        MS_FLOAT("flicker_amp", j->flicker_amp), MS_FLOAT("flicker_z", j->flicker_z),
        MS_FLOAT("flicker_dead", j->flicker_dead), MS_FLOAT("flicker_scale", j->flicker_scale),
        MS_IMAGE("output", j->output));
}

// MillSaph's textures generated by the last renders (the same settings: the same texels),
// shared by the renders (a lock), the oldest replaced.
#define TEXTURE_CACHE 8
static struct {
    MsLensTexture key; // (its start unused)
    float *texels;
    unsigned long long used;
} texture_cache[TEXTURE_CACHE];
static unsigned long long texture_clock;
static MsMutex texture_lock = MS_MUTEX_INIT;

static int same_texture(const MsLensTexture *a, const MsLensTexture *b) {
    return a->kind == b->kind && a->seed == b->seed && a->amount == b->amount &&
           a->scale == b->scale && a->detail == b->detail && a->sides == b->sides &&
           a->width == b->width && a->height == b->height && a->mean == b->mean &&
           a->mean_radius == b->mean_radius && a->edge_x == b->edge_x && a->edge_y == b->edge_y &&
           !memcmp(a->stats, b->stats, sizeof a->stats);
}

// Texture t into `out` (its width x height x 3 floats): from the cache, or generated (on the
// CPU) and kept. Returns Halide's status (0: success).
static int texture(const MsLensTexture *t, float *out) {
    const size_t floats = (size_t)t->width * t->height * 3;
    ms_mutex_lock(&texture_lock);
    for (int i = 0; i < TEXTURE_CACHE; ++i)
        if (texture_cache[i].texels && same_texture(&texture_cache[i].key, t)) {
            memcpy(out, texture_cache[i].texels, floats * sizeof(float));
            texture_cache[i].used = ++texture_clock;
            ms_mutex_unlock(&texture_lock);
            return 0;
        }
    ms_mutex_unlock(&texture_lock);
    MsImage image, stats;
    ms_image(&image, out, (ptrdiff_t)t->width * 3, t->width, t->height, 3);
    ms_image(&stats, t->stats, GLARE_STATS, GLARE_STATS, 1, 1);
    const int status = MS_KERNEL(
        MS_K_LENSFLARE_TEXTURE, MS_API_CPU, MS_INT("kind", t->kind), MS_FLOAT("seed", t->seed),
        MS_FLOAT("amount", t->amount), MS_FLOAT("scale", t->scale), MS_FLOAT("detail", t->detail),
        MS_INT("sides", t->sides), MS_FLOAT("edge_x", t->edge_x), MS_FLOAT("edge_y", t->edge_y),
        MS_IMAGE("stats", &stats), MS_IMAGE("texture", &image));
    if (status == 0 && t->mean > 0.0) { // scaled to the mean wanted (where the lens shows it:
        double sum = 0.0; // in the disc inscribed in the texture), the image's it stands for
        size_t count = 0;
        const int side = t->width < t->height ? t->width : t->height;
        for (int y = 0; y < t->height; ++y)
            for (int x = 0; x < t->width; ++x) {
                const double dx = (x + 0.5 - 0.5 * t->width) / side;
                const double dy = (y + 0.5 - 0.5 * t->height) / side;
                if (dx * dx + dy * dy > 0.25 * t->mean_radius * t->mean_radius)
                    continue;
                const float *p = out + ((size_t)y * t->width + x) * 3;
                sum += (double)p[0] + p[1] + p[2];
                count += 3;
            }
        const float gain = sum > 0.0 ? (float)(t->mean * (double)count / sum) : 1.0f;
        for (size_t i = 0; i < floats; ++i)
            out[i] *= gain;
    }
    float *copy = status == 0 ? malloc(floats * sizeof(float)) : NULL;
    if (!copy)
        return status;
    memcpy(copy, out, floats * sizeof(float));
    ms_mutex_lock(&texture_lock);
    int oldest = 0;
    for (int i = 1; i < TEXTURE_CACHE; ++i)
        if (texture_cache[i].used < texture_cache[oldest].used)
            oldest = i;
    free(texture_cache[oldest].texels);
    texture_cache[oldest].key = *t;
    texture_cache[oldest].texels = copy;
    texture_cache[oldest].used = ++texture_clock;
    ms_mutex_unlock(&texture_lock);
    return 0;
}

// Frees the textures kept (the plugin is unloaded).
static void release(void) {
    ms_mutex_lock(&texture_lock);
    for (int i = 0; i < TEXTURE_CACHE; ++i) {
        free(texture_cache[i].texels);
        texture_cache[i].texels = NULL;
    }
    ms_mutex_unlock(&texture_lock);
}

// Edit Lens: the lens in use (the preset, else the Lens text) into a file, MillSaph's lens
// editor (millsaph_lens_editor, next to the plugin) run on it and waited for; when it saves
// (exit code 0), its lens becomes the Lens text and the Preset menu goes back to it.
static int edit_lens(MsHost *host, char *err, size_t err_size) {
    char dir[1024], editor[1200], in[1024], out[1024];
#ifdef _WIN32
    const char *exe = "millsaph_lens_editor.exe";
#else
    const char *exe = "millsaph_lens_editor";
#endif
    if (!ms_module_dir(dir, sizeof dir)) {
        snprintf(err, err_size, "cannot find where the plugin is");
        return 0;
    }
    snprintf(editor, sizeof editor, "%s%s", dir, exe);
    if (!ms_temp_file(".json", in, sizeof in) || !ms_temp_file(".json", out, sizeof out)) {
        snprintf(err, err_size, "cannot make a temporary file");
        return 0;
    }
    const int preset = (int)host->get_value(host, params[PRESET].name);
    const char *text = host->get_text(host, params[LENS].name);
    const char *lens = preset > 0 && preset <= MS_LENSFLARE_PRESETS
                           ? ms_lensflare_preset_texts[preset - 1]
                       : text ? text
                              : params[LENS].def_text;
    FILE *f = fopen(in, "wb");
    int ok = f && fputs(lens, f) >= 0;
    if (f)
        fclose(f);
    // The editor's preview framed as the node (as the reference's editor shows it): the hotspot
    // and the pivot as fractions of the frame (y up), Scale Widths.
    char hotspot[64] = "", pivot[64] = "", widths[32];
    double frame[2];
    if (host->frame_size && host->frame_size(host, frame) && frame[0] > 0 && frame[1] > 0) {
        snprintf(hotspot, sizeof hotspot, "%.6g,%.6g", host->get_value(host, "hotspot") / frame[0],
                 host->get_value(host, "hotspot_y") / frame[1]);
        snprintf(pivot, sizeof pivot, "%.6g,%.6g", host->get_value(host, "pivot") / frame[0],
                 host->get_value(host, "pivot_y") / frame[1]);
    }
    snprintf(widths, sizeof widths, "%.6g", host->get_value(host, params[SCALE_WIDTHS].name));
    const char *argv[] = {editor,  "--in",     in,     "--out",
                          out,     "--widths", widths, hotspot[0] ? "--hotspot" : NULL,
                          hotspot, "--pivot",  pivot,  NULL};
    const int code = ok ? ms_run_program(argv) : -1;
    char *edited = NULL;
    if (code == 0) { // saved: the file's text
        f = fopen(out, "rb");
        long size = -1;
        if (f && fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) >= 0 && fseek(f, 0, SEEK_SET) == 0)
            edited = malloc((size_t)size + 1);
        if (edited && fread(edited, 1, (size_t)size, f) == (size_t)size)
            edited[size] = 0;
        else {
            free(edited);
            edited = NULL;
        }
        if (f)
            fclose(f);
        ok = edited && host->set_text(host, params[LENS].name, edited) &&
             host->set_value(host, params[PRESET].name, 0.0);
    }
    free(edited);
    remove(in);
    remove(out);
    if (!ok || code < 0)
        snprintf(err, err_size,
                 code < 0 ? "cannot run the lens editor (%s)" : "cannot set the edited lens",
                 editor);
    return ok && code >= 0;
}

// A trigger's weight at distance d from where it acts most (radius: how far it reaches):
// (1 - d / radius)^falloff (one blob at the hotspot, its energy at Scale Brightness 3 vs 1:
// 11 distances to the left, right, bottom, top edges and outside the frame, 12 from the pivot
// along x, y and a diagonal, falloffs 0.4 to 4, radii 150 to 500 px: within 0.002)
static double trigger(double d, double radius, double falloff) {
    const double t = 1.0 - fmax(d, 0.0) / radius;
    return radius > 0 && t > 0 ? pow(t, falloff) : 0.0;
}

// The rows' settings from the values `v` (at the frame, or at a time of the motion blur) on
// a frame of fw x fh pixels, the hotspot shifted by `shift` (the occlusion's).
static void lens_globals(const double *v, double fw, double fh, const float *shift,
                         MsGlareGlobals *g) {
    // The triggers: by the hotspot's distance to the pivot, and to the frame's nearest edge.
    // (the hotspot and the pivot one pixel higher than their values, as the reference draws
    // them)
    const double hx = v[HOTSPOT] + shift[0], hy = v[HOTSPOT_Y] + 1.0 + shift[1];
    const double px = v[PIVOT], py = v[PIVOT_Y] + 1.0;
    // The triggers' distances: on the frame squeezed to a square (y x width / height), from
    // the hotspot's value 1.5 px right of and above it (to the pivot's value and to the frame's
    // edges alike: left / right, bottom / top edges both 1.5 px off, the same at the pivot), the
    // occlusion's shift included
    const double aspect = fh > 0 ? fw / fh : 1.0;
    const double tx = v[HOTSPOT] + shift[0] + 1.5, ty = v[HOTSPOT_Y] + shift[1] + 1.5;
    const double to_pivot = hypot(tx - v[PIVOT], (ty - v[PIVOT_Y]) * aspect);
    // (outside the frame: the distance to its edge)
    const double to_edge = fabs(fmin(fmin(tx, fw - tx), fmin(ty, fh - ty) * aspect));
    const double wc = trigger(to_pivot, v[CENTER_RADIUS], v[CENTER_FALLOFF]);
    const double we = trigger(to_edge, v[EDGE_WIDTH], v[EDGE_FALLOFF]);
    *g = (MsGlareGlobals){
        .size = 1.375 * fmax(v[SCALE_WIDTHS], 0.0),
        .rel_height = v[REL_HEIGHTS],
        .rays_num_scale = v[RAYS_NUM_SCALE],
        .rays_length = v[RAYS_LENGTH],
        .rays_thickness = v[RAYS_THICKNESS],
        .lens = 1,
        .hotspot = {hx, hy},
        .pivot = {px, py},
        .unit = fmax(fw / 4.0, 1e-6),
        .frame_width = fw,
        .frame_height = fh,
        .gamma = v[GAMMA],
        .rays_gain = v[RAYS_BRIGHTNESS],
        .other_width = v[OTHER_WIDTH],
        .rays_rotate = v[RAYS_ROTATE],
        .color = {v[COLOR], v[COLOR + 1], v[COLOR + 2]},
        .saturation = v[SATURATION],
        .center_bright = (v[CENTER_SCALE_BRIGHTNESS] - 1.0) * wc,
        .center_width = (v[CENTER_SCALE_WIDTHS] - 1.0) * wc,
        .edge_bright = (v[EDGE_SCALE_BRIGHTNESS] - 1.0) * we,
        .edge_width = (v[EDGE_SCALE_WIDTHS] - 1.0) * we,
    };
    for (int c = 0; c < 3; ++c) {
        g->hot_gain[c] = v[HOTSPOT_BRIGHT] * v[HOTSPOT_COLOR + c];
        g->other_gain[c] = v[OTHER_BRIGHTNESS] * v[OTHER_COLOR + c];
    }
}

// The settings of the occlusion, the Flicker and the finish, from the frame's values.
static void frame_settings(const MsRender *r, Job *j) {
    const double *v = r->values;
    j->from = r->connected[OCCLUSION] ? (int)v[OCCLUSION_FROM] : 0;
    j->invert = (int)v[INVERT_OCCLUSION];
    j->hue = (float)(v[HUE_SHIFT] - floor(v[HUE_SHIFT]));
    j->saturation = 1.0f; // (Saturation and Color: on each element, ms_lens_colour)
    j->bg = (float)v[BG_BRIGHTNESS];
    j->combine = (int)v[COMBINE];
    j->tint = (int)v[TINT_BG_WHITES];
    j->affect_alpha = (float)v[AFFECT_ALPHA];
    j->blur = ms_whole_pixels(v[BLUR_FLARE], 1, &j->blur_frac);
    // The occlusion: 1 - f^2, f the Occlusion input's mean over the disc of radius Occlusion
    // Softness (at least half a pixel) centred half a pixel right of and above the hotspot
    // (vertical and horizontal half planes 1.4 to 40 pixels away at softness 2 to 80 at HD:
    // the radius within 3 % of the softness). The hotspot then moves to the centroid of the
    // disc's visible part (the elements along the axis by their distance, the triggers and the
    // Diffraction Glow with it; half planes and a disc at softness 20 to 80, elements at
    // center -1 to 2: the shifts within 1 %). Occlusion Scale Brightness, Widths: per element,
    // as the triggers (ms_lensflare_draw).
    const double soft = fmin(fmax(v[OCCLUSION_SOFTNESS], 0.5), 1024.0);
    j->spot[0] = (float)(fmin(fmax(v[HOTSPOT], -1e6), 1e6) + 0.5);
    j->spot[1] = (float)(fmin(fmax(v[HOTSPOT_Y], -1e6), 1e6) + 0.5);
    j->spot[2] = (float)soft;
    j->square = (int)ceil(soft) + 1;
    // Flicker (fitted on the reference's statistics: sd 0.18 x Amp at Randomness 0, frame to
    // frame correlation 0.66 at Speed 1, at Randomness r a dead zone of 0.175 r (44 % of the
    // frames unchanged at 0.6) and a scale (1 - r)^0.87; MillSaph's own noise, its own
    // pattern)
    j->flicker_amp = (float)v[FLICKER_AMP];
    j->flicker_z = (float)fmod(0.37 * v[FLICKER_SPEED] * r->time + 11.3, 4096.0);
    j->flicker_dead = (float)(0.175 * v[FLICKER_RANDOMNESS]);
    j->flicker_scale = (float)pow(fmax(1.0 - v[FLICKER_RANDOMNESS], 0.0), 0.87);
    j->occluded_bright = (float)(v[OCCLUSION_SCALE_BRIGHTNESS] - 1.0);
    j->occluded_width = (float)(v[OCCLUSION_SCALE_WIDTHS] - 1.0);
    j->tex_gamma = (float)(v[GAMMA] > 0 ? 1.0 / v[GAMMA] : 1.0);
    j->tex_saturation = (float)v[SATURATION];
    for (int c = 0; c < 3; ++c)
        j->gain[c] = (float)v[BRIGHTNESS];
}

// The Motion Blur: the elements at `samples` times spread evenly over the shutter (Shutter
// Angle / 360 of a frame, centred on the frame, as the reference's: no shift mid-motion, half
// the blur on a key's still side), each 1 / samples as bright; samples about every
// MOTION_SPACING pixels of the hotspot's and pivot's travel, at most MOTION_SAMPLES. (The
// reference's blur of a soft blob: a box over the shutter, within 0.5 % of its energy.) The
// occlusion, the Diffraction Glow, the Atmosphere and the Flicker: at the frame. Returns the
// samples (1: no blur), the shutter in `shutter` (frames).
static int motion_samples(const MsRender *r, double *shutter) {
    const double *v = r->values;
    int samples = 1;
    *shutter = fmin(fmax(v[SHUTTER_ANGLE], 0.0), 360.0) / 360.0;
    if (v[ENABLE_MOTION_BLUR] != 0.0 && *shutter > 0 && r->values_at) {
        double a[MS_MAX_PARAMS], b[MS_MAX_PARAMS];
        if (r->values_at(r, r->time - 0.5 * *shutter, a) &&
            r->values_at(r, r->time + 0.5 * *shutter, b)) {
            const double travel = hypot(b[HOTSPOT] - a[HOTSPOT], b[HOTSPOT_Y] - a[HOTSPOT_Y]) +
                                  hypot(b[PIVOT] - a[PIVOT], b[PIVOT_Y] - a[PIVOT_Y]);
            samples = (int)fmin(ceil(travel / MOTION_SPACING), MOTION_SAMPLES);
            samples = samples > 1 ? samples : 1;
        }
    }
    return samples;
}

// The lens's rows at each of the motion blur's times (glare_style.c), one after the other
// (their shadows' references and gains made so), into `rows`, the lens's JSON tree in `nodes`
// and its images and textures in `textures` (the frame's own sample's); returns how many, or
// -1 if `lens` is not a lens. The hotspot shifted by `shift` (the occlusion's, at the frame).
static int build_rows(const MsRender *r, const char *lens, const float *shift, MsJson *nodes,
                      int max_nodes, float (*rows)[GLARE_FIELDS], MsLensTextures *textures) {
    double shutter;
    const int samples = motion_samples(r, &shutter);
    int count = 0;
    // (the frame's own sample last: `nodes` then holds the lens as `textures` describes it)
    for (int k = samples - 1; k >= 0; --k) {
        double at[MS_MAX_PARAMS];
        const double *vk = r->values;
        if (samples > 1 && r->values_at(r, r->time + shutter * ((k + 0.5) / samples - 0.5), at))
            vk = at;
        MsGlareGlobals g;
        lens_globals(vk, r->frame_width, r->frame_height, shift, &g);
        MsLensTextures again = {.count = 0}; // (the same as the frame's)
        // (the rows left shared by the samples left: a lens's elements and their shadows' rows,
        // more than GLARE_MAX_ELEMENTS without the motion blur, Laser Web's 260 + 252)
        const int room = (GLARE_MAX_ROWS - count) / (k + 1);
        const int n = ms_glare_style(lens, nodes, max_nodes, &g, rows + count, room,
                                     k == 0 ? textures : &again);
        if (n < 0)
            return -1;
        for (int e = count; e < count + n; ++e) {
            if (rows[e][GLARE_SHADOW_ROW] > 0)
                rows[e][GLARE_SHADOW_ROW] += (float)count;
            for (int c = 0; c < 3; ++c)
                rows[e][GLARE_GAIN_R + c] /= (float)samples;
        }
        count += n;
    }
    return count;
}

// The noisy rows' noises (radius noise, noise_brightness, the rays' streaks: the lens's
// alone), computed once for each different one (the motion blur's times share them): the
// noise rows, each noisy row's GLARE_NOISE_SLOT.
static int same_polar(const float *a, const float *b) {
    const size_t polar = (GLARE_NB_ZY + 1 - GLARE_RN_OCTAVES) * sizeof(float);
    return !memcmp(a + GLARE_RN_OCTAVES, b + GLARE_RN_OCTAVES, polar);
}

static int same_noises(const float *a, const float *b) {
    const size_t streaks = (GLARE_STREAK_SEED + 1 - GLARE_STREAK_AMP) * sizeof(float);
    const size_t waves = (GLARE_WAVE_WIDTH + 1 - GLARE_WAVE) * sizeof(float);
    return same_polar(a, b) && a[GLARE_NOISE_REPEATS] == b[GLARE_NOISE_REPEATS] &&
           !memcmp(a + GLARE_STREAK_AMP, b + GLARE_STREAK_AMP, streaks) &&
           (a[GLARE_WAVE_BLUR] == 0 || (!memcmp(a + GLARE_WAVE, b + GLARE_WAVE, waves) &&
                                        a[GLARE_WAVE_NOISE] == b[GLARE_WAVE_NOISE]));
}

// (a polar flare's noises across each of its sector's repeats; an element with the same noises
// as the noisy element before it: across that one's repeats, but with its waves in them
// (GLARE_WAVE_BLUR): its own). Returns how many noise rows (at least 1: row 0, of 0 without).
static int share_noises(float (*rows)[GLARE_FIELDS], int count, float (*noise_rows)[GLARE_FIELDS]) {
    int noises = 0;
    const float *before = NULL;
    for (int e = 0; e < count; ++e) {
        float *row = rows[e];
        if (!(row[GLARE_RN_OCTAVES] > 0 || row[GLARE_NB] != 0 || row[GLARE_STREAK_AMP] != 0 ||
              row[GLARE_WAVE_BLUR] != 0))
            continue;
        row[GLARE_NOISE_REPEATS] = before && same_polar(before, row) && row[GLARE_WAVE_BLUR] == 0
                                       ? before[GLARE_NOISE_REPEATS]
                                       : row[GLARE_REPEATS];
        before = row;
        int k = 0;
        while (k < noises && !same_noises(noise_rows[k], row))
            ++k;
        if (k == noises && noises < GLARE_MAX_ELEMENTS)
            memcpy(noise_rows[noises++], row, sizeof *noise_rows);
        row[GLARE_NOISE_SLOT] = (float)(k < noises ? k : 0);
    }
    return noises > 0 ? noises : 1;
}

// The lens's images and MillSaph's textures it asks for: their texels, GLARE_TEXEL_ROW floats
// a row (one row of 0 without; `*rows`: how many), the textures generated here, on the CPU.
// Returns them (malloc), or NULL with the reason in r->err.
static float *lens_texels(const MsRender *r, const MsJson *nodes, MsLensTextures *textures,
                          int *rows) {
    const size_t count = textures->texels;
    *rows = (int)((count + GLARE_TEXEL_ROW - 1) / GLARE_TEXEL_ROW);
    float *texels = calloc((size_t)(*rows > 0 ? *rows : 1) * GLARE_TEXEL_ROW, sizeof(float));
    if (!texels) {
        ms_out_of_memory(r);
        return NULL;
    }
    if (count > 0)
        ms_lens_texels(nodes, textures, texels);
    for (int t = 0; t < textures->count; ++t) {
        const int status = textures->list[t].kind >= 0 // (the others: images written in the lens)
                               ? texture(&textures->list[t], texels + textures->list[t].start)
                               : 0;
        if (status != 0) {
            free(texels);
            snprintf(r->err, r->err_size, "a texture of the Lens failed (Halide error %d)", status);
            return NULL;
        }
    }
    return texels;
}

// Whether row `row` is stops without the options the kernel leaves out of bare stops but for
// their sector, in Lens Flare's turned frame; a roundness at most 1 and a radius noise that
// only shrinks them (r_noise_min, max at most 1), for their reach, bare_reach.
static int plain_stops(const float *row) {
    return row[GLARE_KIND] == GLARE_STOPS && row[GLARE_TURNED_FRAME] == 1 &&
           row[GLARE_SHIFT_EDGE] == 0 && row[GLARE_DISTORT] == 0 && row[GLARE_LIMACON] == 0 &&
           row[GLARE_RW_MIN] == 1 && row[GLARE_RW_MAX] == 1 && row[GLARE_WAVE] == 0 &&
           (row[GLARE_RN_OCTAVES] <= 0 || (row[GLARE_RN_MIN] <= 1 && row[GLARE_RN_MAX] <= 1)) &&
           row[GLARE_ROUNDNESS] <= 1;
}

// Whether their sector is a whole turn without softness (or none).
static int whole_sector(const float *row) {
    const float whole_turn = 2.0f * 3.14159265358979f - 1e-5f;
    return row[GLARE_SECTOR] == 0 || (row[GLARE_WIDTH] >= whole_turn && row[GLARE_SOFTNESS] == 0);
}

// Whether row `row` is bare stops (GLARE_PART_BARE_STOPS: as the kernel leaves out, none of the
// options it tests).
static int bare_stops(const float *row) { return plain_stops(row) && whole_sector(row); }

// Whether row `row` is bare rays (GLARE_PART_BARE_RAYS: in Lens Flare's turned frame, without
// shift_edge).
static int bare_rays(const float *row) {
    return row[GLARE_KIND] == GLARE_RAYS && row[GLARE_TURNED_FRAME] == 1 &&
           row[GLARE_SHIFT_EDGE] == 0;
}

// The part row `e` of `rows` (`count`) is drawn in: list x GLARE_PARTS + part, its list by how
// (GLARE_DRAW_*: plain or special, masked by no shadow or bare stops), its part by kind and
// what its options allow (GLARE_PART_*); GLARE_DRAW_ANY's part 0 for the rest (other shadows,
// parts no list has: glare_part_drawn); GLARE_DRAW_LISTS x GLARE_PARTS when it is not drawn
// (size 0, a shadow's own row, an unknown kind).
static int row_part(float (*rows)[GLARE_FIELDS], int count, int e) {
    const float *row = rows[e];
    const int kind = (int)row[GLARE_KIND];
    if (!(row[GLARE_R] > 0) || row[GLARE_HIDDEN] != 0 || kind < 0 || kind >= GLARE_KINDS)
        return GLARE_DRAW_LISTS * GLARE_PARTS;
    const int special = row[GLARE_RN_OCTAVES] > 0 || row[GLARE_NB] != 0 || row[GLARE_TEX] != 0 ||
                        row[GLARE_TN_AMP] != 0 || row[GLARE_STREAK_AMP] != 0 ||
                        row[GLARE_IRREGULAR] != 0 || row[GLARE_WAVE_BLUR] != 0;
    const int shadow = (int)row[GLARE_SHADOW_ROW];
    if (shadow > 0 && !(shadow <= count && bare_stops(rows[shadow - 1])))
        return GLARE_DRAW_ANY * GLARE_PARTS; // (a shadow of another kind)
    const int list = shadow > 0
                         ? (special ? GLARE_DRAW_SPECIAL_BARE_SHADOWED : GLARE_DRAW_BARE_SHADOWED)
                         : (special ? GLARE_DRAW_SPECIAL : GLARE_DRAW_PLAIN);
    const int part = bare_stops(row)    ? GLARE_PART_BARE_STOPS
                     : plain_stops(row) ? GLARE_PART_SECTOR_STOPS
                     : bare_rays(row)   ? GLARE_PART_BARE_RAYS
                                        : kind;
    if (!glare_part_drawn(list, part))
        return GLARE_DRAW_ANY * GLARE_PARTS;
    return list * GLARE_PARTS + part;
}

// The rows sorted by part (row_part; `parts` their sizes), in their order within each, the
// undrawn last, the shadows' references renumbered. Returns 0 without the memory.
static int sort_rows(float (*rows)[GLARE_FIELDS], int count,
                     int parts[GLARE_DRAW_LISTS * GLARE_PARTS]) {
    enum { PARTS = GLARE_DRAW_LISTS * GLARE_PARTS };
    const size_t room = count > 0 ? (size_t)count : 1;
    float (*sorted)[GLARE_FIELDS] = malloc(room * sizeof *sorted);
    int *part = malloc(room * sizeof(int)), *at = malloc(room * sizeof(int));
    if (!sorted || !part || !at) {
        free(sorted);
        free(part);
        free(at);
        return 0;
    }
    // (each part's first place: the sizes of those before it, the undrawn rows' part last)
    int first[PARTS + 1] = {0};
    for (int e = 0; e < count; ++e) {
        part[e] = row_part(rows, count, e);
        if (part[e] < PARTS)
            ++parts[part[e]];
    }
    for (int p = 1; p <= PARTS; ++p)
        first[p] = first[p - 1] + parts[p - 1];
    for (int e = 0; e < count; ++e)
        at[e] = first[part[e]]++;
    for (int e = 0; e < count; ++e)
        memcpy(sorted[at[e]], rows[e], sizeof *sorted);
    for (int e = 0; e < count; ++e)
        if (sorted[e][GLARE_SHADOW_ROW] > 0)
            sorted[e][GLARE_SHADOW_ROW] = (float)(at[(int)sorted[e][GLARE_SHADOW_ROW] - 1] + 1);
    memcpy(rows, sorted, sizeof *sorted * (size_t)count);
    free(sorted);
    free(part);
    free(at);
    return 1;
}

// The Diffraction Glow (half planes, discs, frame-wide occluders at 960 to 3840 pixels wide,
// Glow Width 1 to 400, Glow Radius 0 to 400): the Occlusion input's gradient's length (not
// softened), plus 1.5 w / (w + 2.2) x the occluder along the frame's top row and right column
// (w: Glow Width; its light inside the frame 1.47 x an edge's at Glow Width 96, 0.97 x at 4),
// x (1 - d / (4.62 Glow Radius))^2 (0 beyond; Glow Radius 0: 1), d the distance to the
// hotspot; blurred by 3 boxes of total radius Glow Width (mirrored at the frame's edges);
// x 0.1 x the frame's width x Diffraction Glow x Glow Color x the Hotspot Bright and Color x
// how much of the flare shows. Returns 1 when there is one.
static int glow_settings(const double *v, double frame_width, Job *j) {
    j->glow_blur = ms_whole_pixels(v[GLOW_WIDTH], 1, &j->glow_frac);
    j->frame_edge = (float)(1.5 * fmax(v[GLOW_WIDTH], 0.0) / (fmax(v[GLOW_WIDTH], 0.0) + 2.2));
    j->glow_at[0] = (float)v[HOTSPOT];
    j->glow_at[1] = (float)v[HOTSPOT_Y];
    j->reach = (float)(4.62 * v[GLOW_RADIUS]);
    double gain[3];
    for (int c = 0; c < 3; ++c)
        gain[c] = 0.1 * frame_width * v[DIFFRACTION_GLOW] * v[GLOW_COLOR + c] * v[HOTSPOT_BRIGHT] *
                  v[HOTSPOT_COLOR + c] * v[COLOR + c];
    ms_lens_saturate(v[SATURATION], gain, j->glow_gain); // (x Color, saturated: as an element)
    return j->from && v[DIFFRACTION_GLOW] > 0;
}

// The kernels on the rows (GLARE_MAX_ROWS), noise rows (GLARE_MAX_ELEMENTS) and texels
// (`texel_rows` rows) as `j` sets them; with the Diffraction Glow when `glow`.
static int draw(const MsRender *r, Job *j, float (*rows)[GLARE_FIELDS],
                float (*noise_rows)[GLARE_FIELDS], float *texels, int texel_rows, int glow) {
    const int w = r->width, h = r->height;
    // The flare and the glowed flare, between the kernels.
    const size_t floats[] = {(size_t)w * h * 4, glow ? (size_t)w * h * 4 : 0};
    float *block = malloc(ms_parts_size(floats, ARRAY_SIZE(floats))), *part[ARRAY_SIZE(floats)];
    if (!block)
        return ms_out_of_memory(r);
    ms_parts(block, floats, ARRAY_SIZE(floats), part);
    MsImage source, occluder, rows_image, noise_image, texels_image, draws_image, visible_image,
        flare_image, glowed_image, output;
    ms_input_image(&source, r, SOURCE);
    // (the rows and noise rows in use alone: uploaded at each render)
    ms_image(&rows_image, &rows[0][0], GLARE_FIELDS, GLARE_FIELDS, j->count > 0 ? j->count : 1, 1);
    ms_image(&noise_image, &noise_rows[0][0], GLARE_FIELDS, GLARE_FIELDS, j->noise_count, 1);
    ms_image(&texels_image, texels, GLARE_TEXEL_ROW, GLARE_TEXEL_ROW,
             texel_rows > 0 ? texel_rows : 1, 1);
    ms_image_uint(&draws_image, ms_lens_noise_draws, MS_NOISE_WORDS, MS_NOISE_WORDS, 1);
    ms_image(&visible_image, j->shown, 4, 1, 1, 4);
    ms_image(&flare_image, part[0], (ptrdiff_t)w * 4, w, h, 4);
    if (glow)
        ms_image(&glowed_image, part[1], (ptrdiff_t)w * 4, w, h, 4);
    ms_output_image(&output, r);
    // Without an Occlusion input, or one that is the Source's image in the host: the Source
    // stands in (not read without one).
    j->source = &source;
    j->occluder = ms_input_or(&occluder, r, OCCLUSION, j->from, &source, SOURCE);
    j->rows = &rows_image;
    j->noise_rows = &noise_image;
    j->texels = &texels_image;
    j->draws = &draws_image;
    j->visible = &visible_image;
    j->flare = &flare_image;
    j->glowed = glow ? &glowed_image : NULL;
    j->output = &output;
    // Inputs uploaded to the GPU: the Source, the style's rows and noise rows, the lens's
    // texels, the measured draws, the occlusion's result, the Occlusion input (for the
    // Diffraction Glow).
    MsImage *const inputs[] = {&source,
                               &rows_image,
                               &noise_image,
                               &texels_image,
                               &draws_image,
                               &visible_image,
                               glow ? j->occluder : NULL};
    MsImage *const between[] = {&flare_image, j->glowed};
    const int ok = ms_run(run, j, inputs, ARRAY_SIZE(inputs), between, ARRAY_SIZE(between), &output,
                          r->info, r->err, r->err_size);
    free(block);
    return ok;
}

// The least side of the part of the occluder the occlusion uploads (pixels).
#define OCCLUSION_PART 32

// The occlusion's result in j->shown (how much of the flare shows, the hotspot's shift), and
// the Diffraction Glow's centre shifted with the hotspot. Returns 1 on success.
static int occlude(const MsRender *r, Job *j) {
    j->shown[0] = j->shown[3] = 1.0f;
    j->shown[1] = j->shown[2] = 0.0f;
    // (only the part of the image the disc may cover is uploaded; none: nothing hidden)
    const int cx = (int)floorf(j->spot[0]), cy = (int)floorf(j->spot[1]);
    // (at least OCCLUSION_PART pixels across where the image has them: the conversion of
    // 16-bit floats reads whole vectors)
    const int half_side = j->square > OCCLUSION_PART / 2 ? j->square : OCCLUSION_PART / 2;
    const int x0 = cx - half_side > 0 ? cx - half_side : 0;
    const int y0 = cy - half_side > 0 ? cy - half_side : 0;
    const int x1 = cx + half_side < r->width ? cx + half_side : r->width - 1;
    const int y1 = cy + half_side < r->height ? cy + half_side : r->height - 1;
    if (j->from && x0 <= x1 && y0 <= y1) {
        const int clip =
            ms_same_input(&r->inputs[OCCLUSION], &r->inputs[SOURCE]) ? SOURCE : OCCLUSION;
        const MsInput *in = &r->inputs[clip];
        const ptrdiff_t at = y0 * in->row + (ptrdiff_t)x0 * 4;
        const void *first = r->half ? (const void *)((const uint16_t *)in->pixels + at)
                                    : (const void *)((const float *)in->pixels + at);
        MsImage part, visible_image;
        ms_image_rgba(&part, first, in->row, r->half, x1 - x0 + 1, y1 - y0 + 1);
        ms_image(&visible_image, j->shown, 4, 1, 1, 4);
        j->occluder = &part;
        j->visible = &visible_image;
        j->origin[0] = x0;
        j->origin[1] = y0;
        j->origin[2] = r->width;
        j->origin[3] = r->height;
        MsImage *const inputs[] = {&part};
        const int ok = ms_run(run_occlusion, j, inputs, ARRAY_SIZE(inputs), NULL, 0, &visible_image,
                              NULL, r->err, r->err_size);
        j->occluder = j->visible = NULL;
        if (!ok)
            return 0;
    }
    j->glow_at[0] += j->shown[1];
    j->glow_at[1] += j->shown[2];
    return 1;
}

static int render(const MsRender *r) {
    const double *v = r->values;
    // the lens: a preset, else the Lens text (hosts without it: the default lens)
    const int preset = (int)v[PRESET];
    const char *lens = preset > 0 && preset <= MS_LENSFLARE_PRESETS
                           ? ms_lensflare_preset_texts[preset - 1]
                       : r->texts && r->texts[LENS] ? r->texts[LENS]
                                                    : params[LENS].def_text;
    Job j = {.count = 0};
    frame_settings(r, &j);
    j.atmosphere = ms_atmosphere(v[ATMOSPHERE_AMP], v[ATMOSPHERE_FREQ], v[ATMOSPHERE_DETAIL],
                                 v[ATMOSPHERE_SEED], v[ATMOSPHERE_SPEED], r->frame_width, r->time);
    const int glow = glow_settings(v, r->frame_width, &j);

    const size_t text_length = strlen(lens);
    MsJson *nodes = malloc((text_length + 1) * sizeof(MsJson));
    float (*rows)[GLARE_FIELDS] = calloc(GLARE_MAX_ROWS, sizeof *rows);
    float (*noise_rows)[GLARE_FIELDS] = calloc(GLARE_MAX_ELEMENTS, sizeof *noise_rows);
    float *texels = NULL;
    MsLensTextures textures = {.count = 0};
    int texel_rows = 0, ok = 0;
    if (!nodes || !rows || !noise_rows) {
        ms_out_of_memory(r);
    } else if (!occlude(r, &j)) {
        // (the reason in r->err)
    } else if ((j.count = build_rows(r, lens, j.shown + 1, nodes, (int)text_length + 1, rows,
                                     &textures)) < 0) {
        snprintf(r->err, r->err_size, "the Lens is not a lens (JSON)");
    } else {
        j.noise_count = share_noises(rows, j.count, noise_rows);
        texels = lens_texels(r, nodes, &textures, &texel_rows);
        j.lines = 1;
        for (int e = 0; e < j.count; ++e)
            if (rows[e][GLARE_KIND] == GLARE_RAYS && rows[e][GLARE_LINES] > (float)j.lines)
                j.lines = rows[e][GLARE_LINES] < GLARE_MAX_LINES ? (int)ceilf(rows[e][GLARE_LINES])
                                                                 : GLARE_MAX_LINES;
        if (texels && !sort_rows(rows, j.count, j.parts))
            ms_out_of_memory(r);
        else if (texels)
            ok = draw(r, &j, rows, noise_rows, texels, texel_rows, glow);
    }
    free(nodes);
    free(texels);
    free(noise_rows);
    free(rows);
    return ok;
}

// No flare (Brightness 0, Color 0 or Scale Widths 0) over the whole Source, screened or
// added: the Source as it is.
static int identity(const double *v, const int *connected) {
    (void)connected;
    const int no_flare = v[SCALE_WIDTHS] <= 0.0 || v[BRIGHTNESS] == 0.0 ||
                         (v[COLOR] == 0.0 && v[COLOR_G] == 0.0 && v[COLOR_B] == 0.0);
    return no_flare && v[BG_BRIGHTNESS] == 1.0 && (int)v[COMBINE] != 2;
}

// The viewer: round the Hotspot the Scale Widths (0.5125 x it) and the Rel Heights (the
// arrow); the Pivot.
static const MsOverlay overlay[] = {
    {.kind = MS_OVERLAY_ELLIPSE,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowScaleWidths",
     .point = "hotspot",
     .size = "scale_widths",
     .rel_y = "rel_heights",
     .factor = 0.5125},
    {.kind = MS_OVERLAY_ARROW_Y,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowScaleWidths",
     .point = "hotspot",
     .size = "scale_widths",
     .rel_y = "rel_heights",
     .factor = 0.5125},
    {.kind = MS_OVERLAY_SUN,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowHotspot",
     .point = "hotspot"},
    {.kind = MS_OVERLAY_CROSSHAIR,
     .colour = MS_OVERLAY_ORANGE,
     .show = "ShowPivot",
     .point = "pivot"},
};

// What changes over time with the same settings: the Atmosphere (with a Speed), the Flicker
// (with a Speed), and the Motion Blur (the settings around the frame: varying whenever it is
// on).
static int varying(const double *v) {
    return (v[ATMOSPHERE_AMP] > 0 && v[ATMOSPHERE_SPEED] != 0) ||
           (v[FLICKER_AMP] != 0 && v[FLICKER_SPEED] != 0) ||
           (v[ENABLE_MOTION_BLUR] != 0 && v[SHUTTER_ANGLE] > 0);
}
// What `varying` reads.
static const char *const varying_params[] = {
    "atmosphere_amp",     "atmosphere_speed", "flicker_amp", "flicker_speed",
    "enable_motion_blur", "shutter_angle",    NULL};

const MsEffect ms_lensflare_effect = {
    .id = MS_ID("LensFlare"),
    .label = "MS_LensFlare",
    .description =
        "A lens flare: glows, rays, rings and ghosts along the line from the pivot through the "
        "hotspot.",
    MS_CLIPS(clips),
    MS_PARAMS(params),
    .render = render,
    .identity = identity,
    .varying = varying,
    .varying_params = varying_params,
    .release = release,
    MS_OVERLAYS(overlay),
    .presets = "lensflare",
};
