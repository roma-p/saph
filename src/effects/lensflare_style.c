// MS_LensFlare's elements: what only they have, on top of glare_style.c's rows (see
// glare_build.h): their place on the axis from the pivot through the hotspot, their noises,
// shift_edge, shadows and images (the lens's own, written in the element, or MillSaph's
// generated textures).

#include <string.h>

#include "effects/glare_build.h"

// The noise_amp texture's cells a radius per simplex_noise_freq, its change with the
// element's position (per S), the streaks' cells a radian per streaks_freq (fitted on the
// reference's correlation lengths)
#define TEXTURE_SCALE 1.95
#define TEXTURE_VARY 2.8
#define STREAK_SCALE 2.15

// A distance law's factor (scale s at distance d; 1 without one).
static double by_dist(const GlareBuilder *b, int e, double s, double d, const char *inverted,
                      const char *min_scale) {
    if (s == 0.0)
        return 1.0;
    // (the distance less offset_distance x the frame's width, at least 0: 4 x it in units of
    // a quarter width; measured at 4 offsets x 4 distances)
    d = fmax(d - 4.0 * get(b, e, "offset_distance", 0.0), 0.0);
    // min_*_scale m: added to s d, a floor under 1 - s d (inverted); measured at m 0.3 both
    // ways, 0.5 and 0.605 inverted
    const double m = get(b, e, min_scale, 0.0);
    if (get(b, e, inverted, 0.0) != 0.0)
        return fmax(fmax(1.0 - s * d, m), 0.0);
    return fmax(m + s * d, 0.0);
}

// Element e's place on the axis from the pivot through the hotspot (its row's position and
// rotation), its size factor, what its stretch and the stretch's inverse gain, and its
// brightness factors there.
void ms_lens_place(const GlareBuilder *b, int e, float *row, double *size_k, double stretch_add[2],
                   double gain[3]) {
    const MsGlareGlobals *g = b->g;
    const double ax = g->hotspot[0] - g->pivot[0], ay = g->hotspot[1] - g->pivot[1];
    const double axis_length = sqrt(ax * ax + ay * ay);
    const double ux = axis_length > 0 ? ax / axis_length : 1.0;
    const double uy = axis_length > 0 ? ay / axis_length : 0.0;
    // d: the hotspot's distance to the pivot (for every element), in units of a quarter of
    // the frame's width
    const double d = axis_length / g->unit;
    // rel_speed s: its center c moved to c x s^(d / 2) (s 0.5, 1.5, 1.81, 2.5: exact)
    const double c =
        get(b, e, "center", 1.0) * pow(fmax(get(b, e, "rel_speed", 1.0), 1e-6), d / 2.0);
    // offset_off_axis: across the axis (turned a quarter turn counter-clockwise), x the frame
    double px = g->pivot[0] + c * ax, py = g->pivot[1] + c * ay;
    const double off = get(b, e, "offset_off_axis", 0.0) * g->frame_width;
    px -= uy * off;
    py += ux * off;
    // offset_mode "horizontal follow": at the hotspot's height. unscaled_offset (x, y): moved
    // by x, y x the frame's width; scaled_offset: by 2 x (hotspot - pivot) x it, y the
    // other way (no y when following); offset_x / y themselves and offset_distance: no
    // move on a still (measured with the hotspot above left of the pivot; offset_distance
    // shortens the distance the *_by_dist scales read: by_dist)
    const int follow = ms_json_is(b->nodes, e, "offset_mode", "horizontal follow");
    double unscaled[2] = {0, 0}, scaled[2] = {0, 0};
    get_list(b, e, "unscaled_offset", unscaled, 2);
    get_list(b, e, "scaled_offset", scaled, 2);
    if (follow)
        py = g->hotspot[1];
    px += unscaled[0] * g->frame_width + 2.0 * scaled[0] * ax;
    py += unscaled[1] * g->frame_width - (follow ? 0.0 : 2.0 * scaled[1] * ay);
    row[GLARE_POS_X] = (float)px;
    row[GLARE_POS_Y] = (float)py;
    const double sbd = get(b, e, "scale_brightness_by_dist", 0.0);
    const double swd = get(b, e, "scale_width_by_dist", 0.0);
    // offset_stretch_by_dist o: a blob scaled by 1 / sqrt(1 + o d); the others' stretch s
    // made s + o d (wider in their own frame, their area kept), 1 / (1 / s + o d) with
    // stretch_offset_inverted (taller; stretch_direction: no change). 12 polygons at 2
    // distances, a fancy spot's ellipse at s 0.038 to 2, o 0 to 5.34, both ways: exact.
    // (the distance less 4 x offset_distance, as the other distance laws: by_dist)
    const double o = get(b, e, "offset_stretch_by_dist", 0.0);
    const double od = fmax(d - 4.0 * get(b, e, "offset_distance", 0.0), 0.0);
    const int round_blob = is_type(b, e, "blob");
    const double shrink = round_blob ? 1.0 / sqrt(fmax(1.0 + o * od, 1e-6)) : 1.0;
    const int inverted = get(b, e, "stretch_offset_inverted", 0.0) != 0.0;
    stretch_add[0] = round_blob || inverted ? 0.0 : o * od;
    stretch_add[1] = round_blob || !inverted ? 0.0 : o * od;
    // rotate_to_pivot: turned along the axis (from the pivot to the hotspot), minus a half
    // turn, wherever the element is (center below 0 or 0, off the axis, offset: the same
    // turn, measured on a polar flare's sector)
    if (get(b, e, "rotate_to_pivot", 0.0) != 0.0)
        row[GLARE_ROTATE] += (float)(atan2(uy, ux) - PI);
    // the families: at the hotspot (center 1), the others; the rays (and the rays_p elements:
    // lens_rays_p) also by their own knobs
    const int at_hotspot = fabs(get(b, e, "center", 1.0) - 1.0) < 1e-6;
    const int rays_p = lens_rays_p(b, e), rays = rays_p || is_type(b, e, "rays");
    // the triggers, as much as the element responds to them (center_trigger, edge_trigger 0:
    // not to that one)
    const double rb = get(b, e, "brightness_response", 1.0);
    const double rw = get(b, e, "width_response", 1.0);
    const double ct = get(b, e, "center_trigger", 1.0) != 0.0;
    const double et = get(b, e, "edge_trigger", 1.0) != 0.0;
    row[GLARE_BRIGHT_RESPONSE] = (float)rb;
    row[GLARE_WIDTH_RESPONSE] = (float)rw;
    // (each at least 0: an element of brightness_response -2 at Edge Scale Brightness 3, or
    // 5 at 0.5, gone, not negative: It's The Future Man's, California Sun's)
    const double triggers_bright =
        fmax(1.0 + ct * g->center_bright * rb, 0.0) * fmax(1.0 + et * g->edge_bright * rb, 0.0);
    const double triggers_width =
        fmax(1.0 + ct * g->center_width * rw, 0.0) * fmax(1.0 + et * g->edge_width * rw, 0.0);
    // scale_brightness_by_dist s: x (min_brightness_scale + s d), or x max(1 - s d, min) when
    // brightness_scale_inverted; scale_width_by_dist the same with its own settings
    // (brightness_direction, size_direction: no change on a still)
    const double by_bright =
        by_dist(b, e, sbd, d, "brightness_scale_inverted", "min_brightness_scale");
    const double by_width = by_dist(b, e, swd, d, "width_scale_inverted", "min_width_scale");
    // Other Width: the elements away from the hotspot but the rays and those with rays_p (the
    // lens's polar flares and textures the Rays settings act on) (6 presets' elements isolated
    // at 0.6 and 1.8: blobs, spots, fancy spots, hexagons, textures and Canon Sumire's polar
    // flares (rays_p 0) scaled; rays and polar flares with rays_p unchanged, whatever their
    // center)
    const int widened = !at_hotspot && !rays;
    *size_k = by_width * shrink * (widened ? g->other_width : 1.0) * triggers_width;
    if (rays_p) // (the rays: their length, add_rays)
        *size_k *= g->rays_length;
    row[GLARE_TURNED_FRAME] = 1.0f;
    // stretch_distort d, a spot's: d |log2 stretch|^1.46 (none without a stretch;
    // ms_glare::element_value), at most 1 (the reference's saturates: d 0.183 and 0.5 the same at
    // stretch 8 and 16, d 0.2 and 0.5 at 4; the cap fitted at 2-16, 0.6 to 1.5; still 0.013 to
    // 0.025 off at stretches 2, 4 in HD, the reference's shape a D, flat on one side)
    // A polar flare's and a fancy spot's: the radius on the screen x 1 - b (1 - 1 / sqrt 2) -
    // b / sqrt 2 cos(a), b = d (max(stretch, 1 / stretch) - 1) at most 1, a the angle from its x
    // without the stretch (from its -y with polygon_offset90_p): rings at stretches 0.5 to 3, d
    // 0.4 to 4.3, both ways, within 1 % of the radius; a fancy spot's disc at stretches 2, 4,
    // 16.4 x d 0.05 to 0.5, the cardioid's pinch at b 1 included: exact (with the spot's law,
    // the shape folded over past b 0.75: Hawk C 50mm's big top spot cut by a straight edge)
    const double stretch = fmax(get(b, e, "stretch", 1.0), 1e-6), l2 = fabs(log2(stretch));
    const int spot = is_type(b, e, "spot");
    const double strength = fmin(get(b, e, "stretch_distort", 0.0) * pow(l2, 1.46), 1.0);
    row[GLARE_DISTORT] = spot ? (float)strength : 0.0f;
    // (the stretch with offset_stretch_by_dist's: Faded Hoop of Canon Sumire 85mm at 3 distances)
    const double grown = fmax(1.0 / (1.0 / (stretch + stretch_add[0]) + stretch_add[1]), 1e-6);
    row[GLARE_LIMACON] =
        spot ? 0.0f
             : (float)fmin(get(b, e, "stretch_distort", 0.0) * (fmax(grown, 1.0 / grown) - 1.0),
                           1.0);
    row[GLARE_LIM_AXIS] = (float)(get(b, e, "polygon_offset90_p", 0.0) != 0.0);
    row[GLARE_ATMOSPHERE] = (float)(get(b, e, "ignore_atmosphere", 0.0) == 0.0);
    for (int k = 0; k < 3; ++k)
        gain[k] = by_bright * (at_hotspot ? g->hot_gain[k] : g->other_gain[k]) *
                  (rays ? g->rays_gain : 1.0) * triggers_bright;
    // (but a rays_p polar flare with a shift_edge: not turned at all, with or without
    // rotate_to_pivot; Mir-1's and They Came At Night's shifted rings at -80, 35)
    const int shifted = rays_p && get(b, e, "shift_edge", 0.0) != 0.0;
    if (rays && !shifted)
        row[GLARE_ROTATE] += (float)(g->rays_rotate * RADIANS);
}

// noise_amp: the element x max(1 + 0.714 amp n, 0), n MillSaph's fbm (of gradient noise, sd
// 0.28 an octave: the reference's sd 0.2 x amp at octaves_scale 0.2) across the element,
// simplex_noise_freq x TEXTURE_SCALE cells a radius (x freq_rel_x / rel_width, freq_rel_y /
// rel_height along the screen's x, y, whatever the rotation; the radius / sqrt(stretch) on
// both: half-correlation lengths at rel_width or rel_height 3, stretch 4 and 0.25),
// octaves_scale x the amplitude an octave; changing as the element moves x
// noise_vary_by_position (the reference's: half decorrelated at about 25 px of travel at 1 for
// a radius of 44 px).
void ms_lens_texture_noise(const GlareBuilder *b, int e, float *row, double radius) {
    const double S = b->g->size;
    const double amp = get(b, e, "noise_amp", 0.0);
    if (amp == 0.0 || !(radius > 0))
        return;
    const double k = get(b, e, "simplex_noise_freq", 4.0) * TEXTURE_SCALE / radius;
    const double vary = get(b, e, "noise_vary_by_position", 0.0) * TEXTURE_VARY / S;
    row[GLARE_TN_AMP] = (float)(0.714 * amp);
    row[GLARE_TN_FX] = (float)(k * get(b, e, "freq_rel_x", 1.0) / fmax(row[GLARE_REL_X], 1e-6));
    row[GLARE_TN_FY] = (float)(k * get(b, e, "freq_rel_y", 1.0) / fmax(row[GLARE_REL_Y], 1e-6));
    const double px = row[GLARE_POS_X], py = row[GLARE_POS_Y];
    row[GLARE_TN_Z] = (float)fmod(
        0.3 + 37.1 * get(b, e, "rand_seed", 0.0) + vary * (0.6 * px + 0.8 * py), 4096.0);
    row[GLARE_TN_U] = (float)fmod(vary * (0.6 * py - 0.8 * px), 4096.0);
    row[GLARE_TN_PERSIST] = (float)get(b, e, "octaves_scale", 0.2);
}

// Streaks: stripes along the lines, each line x max(1 + 0.66 amp n, 0), n MillSaph's fbm (5
// octaves, persistence streaks_octaves_scale) of t x streaks_freq^0.87 x STREAK_SCALE, t the
// offset across the line / its width: the same on every line, along all of it (the
// reference's: a pattern of the offset across / the width alone, the energy's factor the
// same at any width and number of lines; mean -1 % (within its spread), sd 0.19 x amp
// across at freq 1 and persistence 0.4, 1.2, 2.3, 3.9, 6.8 crossings a width at freq 0.5,
// 1, 2, 4).
void ms_lens_streaks(const GlareBuilder *b, int e, float *row) {
    const double streaks = get(b, e, "streaks_amp", 0.0);
    if (streaks == 0.0)
        return;
    row[GLARE_STREAK_AMP] = (float)streaks;
    row[GLARE_STREAK_FREQ] =
        (float)(pow(fmax(get(b, e, "streaks_freq", 1.0), 0.0), 0.87) * STREAK_SCALE);
    row[GLARE_STREAK_PERSIST] = (float)get(b, e, "streaks_octaves_scale", 0.3);
    row[GLARE_STREAK_SEED] = (float)(0.7 + 37.1 * get(b, e, "rand_seed", 0.0));
}

// shift_edge s: a polar flare's profile off centre, each radius r of it a circle centred s r
// away (its outer edge moved s x its radius, its centre kept), along the screen's x, or with
// rotate_to_pivot along the axis towards the hotspot, whatever its rotate (exact in the
// reference: steps at 0.25, 0.5, 0.75 R, s -1..1, 4 hotspots, 4 rotations). Another element:
// moved along its own x by s x its outer radius (`stop`, the last stop's radius, x `R`),
// squeezed by rel_width, rel_height on the screen, its size kept.
void ms_lens_shift_edge(const GlareBuilder *b, int e, float *row, double stop, double R,
                        int polar) {
    const MsGlareGlobals *g = b->g;
    const double s = get(b, e, "shift_edge", 0.0);
    if (polar) {
        const double ax = g->hotspot[0] - g->pivot[0], ay = g->hotspot[1] - g->pivot[1];
        const int along = get(b, e, "rotate_to_pivot", 0.0) != 0.0 && (ax != 0.0 || ay != 0.0);
        row[GLARE_SHIFT_EDGE] = (float)s;
        row[GLARE_SHIFT_DIR] = (float)(along ? atan2(ay, ax) - PI : 0.0);
        // (its noise_brightness across a whole turn, as its radius noise, without rotate_to_pivot
        // only: with it, across its sector as before (the whole turn's origin there not found:
        // Robo Rampage's and Diffraction's corners worse))
        row[GLARE_NB_TURN] = (float)(s != 0.0 && get(b, e, "rotate_to_pivot", 0.0) == 0.0);
        return;
    }
    const double shift = s * stop * R;
    row[GLARE_POS_X] += (float)(shift * cos(row[GLARE_ROTATE]) * row[GLARE_REL_X]);
    row[GLARE_POS_Y] += (float)(shift * sin(row[GLARE_ROTATE]) * row[GLARE_REL_Y]);
}

// The polar flares' noises (glare_elements.h polar_noises): 2 floor(1.75 x frequency) cells
// across the sector, each with a draw (lensflare_noise_draws.c) slid by the whole seed, a quadratic
// B-spline of them; octaves of twice the cells, weights 0.5^k (summing to 1), at most
// NOISE_OCTAVES. Under one cell (frequency < 4 / 7), a constant by the seed and the octave:
// octave 0 the spline read at its start (the kernel: draws seed - 1 and seed, boiling like the
// controls), the others FLAT_DRAWS (radius noise, noise_brightness; measured on stills, its
// octave 0 kept for reference) for seeds 0 .. FLAT_SEEDS - 1 and octaves 1 .. 3, MillSaph's own
// draws past them.
#define NOISE_OCTAVES 8
#define FLAT_SEEDS 21
static const float FLAT_DRAWS[2][4][FLAT_SEEDS] = {
    {{0.144f, 0.352f, 0.391f, 0.435f, 0.459f, 0.196f, 0.410f, 0.514f, 0.468f, 0.786f, 0.634f,
      0.458f, 0.581f, 0.545f, 0.499f, 0.453f, 0.377f, 0.378f, 0.605f, 0.609f, 0.465f},
     {0.644f, 0.266f, 0.375f, 0.768f, 0.656f, 0.513f, 0.796f, 0.862f, 0.520f, 0.307f, 0.490f,
      0.538f, 0.423f, 0.564f, 0.589f, 0.441f, 0.274f, 0.464f, 0.556f, 0.372f, 0.636f},
     {0.527f, 0.726f, 0.745f, 0.538f, 0.447f, 0.378f, 0.448f, 0.636f, 0.592f, 0.375f, 0.159f,
      0.198f, 0.334f, 0.445f, 0.217f, 0.287f, 0.744f, 0.682f, 0.380f, 0.323f, 0.372f},
     {0.232f, 0.371f, 0.632f, 0.493f, 0.291f, 0.631f, 0.790f, 0.613f, 0.715f, 0.783f, 0.360f,
      0.152f, 0.312f, 0.597f, 0.710f, 0.380f, 0.242f, 0.159f, 0.111f, 0.352f, 0.502f}},
    {{0.359f, 0.278f, 0.322f, 0.355f, 0.277f, 0.067f, 0.500f, 0.662f, 0.266f, 0.176f, 0.419f,
      0.742f, 0.750f, 0.771f, 0.547f, 0.421f, 0.620f, 0.718f, 0.865f, 0.876f, 0.609f},
     {0.645f, 0.363f, 0.458f, 0.442f, 0.313f, 0.444f, 0.467f, 0.438f, 0.653f, 0.625f, 0.339f,
      0.631f, 0.886f, 0.736f, 0.519f, 0.313f, 0.233f, 0.509f, 0.753f, 0.751f, 0.621f},
     {0.454f, 0.717f, 0.620f, 0.736f, 0.856f, 0.504f, 0.236f, 0.216f, 0.330f, 0.296f, 0.184f,
      0.387f, 0.741f, 0.835f, 0.874f, 0.622f, 0.529f, 0.498f, 0.279f, 0.535f, 0.394f},
     {0.746f, 0.657f, 0.611f, 0.714f, 0.849f, 0.535f, 0.454f, 0.671f, 0.420f, 0.424f, 0.408f,
      0.413f, 0.667f, 0.826f, 0.517f, 0.136f, 0.183f, 0.153f, 0.028f, 0.057f, 0.455f}}};

// A noise's cells (octave 0), whole seed, octaves and constant (when it has no cell: the part
// of the octaves from 1, the kernel adds octave 0's) into the row's fields from `cells` on
// (GLARE_*_CELLS, SEED, FLAT; OCTAVES apart); `which` 0 the radius noise, 1 noise_brightness.
static void noise_fields(const GlareBuilder *b, int e, int which, const char *freq_key,
                         const char *octaves_key, double freq_scale, float *cells, float *seed_out,
                         float *octaves_out, float *flat) {
    const double freq = fmax(get(b, e, freq_key, which ? 120.0 : 5.0) * freq_scale, 0.0);
    const int octaves = (int)fmin(fmax(get(b, e, octaves_key, 1.0), 1.0), NOISE_OCTAVES);
    const double seed = floor(get(b, e, "rand_seed", 0.0));
    *cells = (float)(2.0 * floor(fmin(1.75 * freq, 1e7)));
    *seed_out = (float)seed;
    *octaves_out = (float)octaves;
    double sum = 0.0, total = 0.0;
    for (int k = 0; k < octaves; ++k) {
        const int s = (int)seed;
        const double draw = seed >= 0.0 && seed < FLAT_SEEDS && k < 4
                                ? FLAT_DRAWS[which][k][s]
                                : random01(seed, 7919 + which, k);
        sum += k > 0 ? pow(0.5, k) * draw : 0.0;
        total += pow(0.5, k);
    }
    *flat = (float)(sum / total);
}

// A polar flare's radius noise and noise_brightness.
// Glare's polar flares (glare_elements.h polar_noises, not lens): MillSaph's own noises.
static void glare_polar_noises(const GlareBuilder *b, int e, float *row) {
    if (get(b, e, "r_noise_min", 1.0) != 1.0 || get(b, e, "r_noise_max", 1.0) != 1.0) {
        // The radius noise: x r_noise_min..max by MillSaph's noise around the element,
        // r_noise_freq^0.785 x 1.38 cycles a turn, mean 0.39 and sd 0.158 x the range at one
        // octave, octaves of persistence 0.43 averaged (GLARE_RN_CELLS: the circle's radius,
        // SEED: the third coordinate, FLAT: the octaves' sum's scale)
        const int octaves = (int)fmin(fmax(get(b, e, "r_noise_octaves", 1.0), 1.0), 8.0);
        double total = 0.0;
        for (int k = 0; k < octaves; ++k)
            total += pow(0.43, k);
        row[GLARE_RN_OCTAVES] = (float)octaves;
        row[GLARE_RN_MIN] = (float)get(b, e, "r_noise_min", 1.0);
        row[GLARE_RN_MAX] = (float)get(b, e, "r_noise_max", 1.0);
        row[GLARE_RN_CELLS] =
            (float)(0.529 * pow(fmax(get(b, e, "r_noise_freq", 5.0), 0.0), 0.785));
        row[GLARE_RN_SEED] = (float)(0.3 + 37.1 * get(b, e, "rand_seed", 0.0));
        row[GLARE_RN_FLAT] = (float)(0.656 / total);
    }
    if (get(b, e, "noise_brightness", 0.0) != 0.0) {
        // noise_brightness: x it x MillSaph's noise around the element (0.5 + 0.4 x perlin),
        // thresholded by noise_width and noise_softness as the waves, averaged over
        // blur_theta_map x a turn; narrower with noise_boil_speed (exp(-speed / 0.157)).
        const int octaves = (int)fmin(fmax(get(b, e, "noise_octaves", 1.0), 1.0), 8.0);
        double total = 0.0;
        for (int k = 0; k < octaves; ++k)
            total += pow(0.43, k);
        const double still = exp(-fabs(get(b, e, "noise_boil_speed", 0.0)) / 0.157);
        const double width = get(b, e, "noise_width", 0.3);
        const double soft = fmax(get(b, e, "noise_softness", 1.0), 0.0);
        row[GLARE_NB] = (float)get(b, e, "noise_brightness", 0.0);
        const double lower = octaves > 1 ? 0.0 : 0.04 * still;
        row[GLARE_NB_WIDTH] = (float)(width >= 1.0 ? width : width - lower / (soft + 1.0));
        row[GLARE_NB_SOFT] = (float)get(b, e, "noise_softness", 1.0);
        row[GLARE_NB_CELLS] =
            (float)(0.529 * pow(fmax(get(b, e, "noise_freq", 120.0), 0.0), 0.785));
        row[GLARE_NB_SEED] = (float)(0.7 + 37.1 * get(b, e, "rand_seed", 0.0));
        row[GLARE_NB_OCTAVES] = (float)octaves;
        row[GLARE_NB_FLAT] = (float)((0.4 + 0.4 * still) / total);
        row[GLARE_NB_BLUR] = (float)fmin(fmax(get(b, e, "blur_theta_map", 0.0), 0.0), 1.0);
    }
}

void ms_lens_polar_noises(const GlareBuilder *b, int e, float *row) {
    if (!b->g->lens) {
        glare_polar_noises(b, e, row);
        return;
    }
    // (rays_p: x Rays Num Scale, Rays Thickness; lens_rays_p)
    const int rays_p = lens_rays_p(b, e);
    const double num = rays_p ? b->g->rays_num_scale : 1.0;
    const double thick = rays_p ? b->g->rays_thickness : 1.0;
    if (get(b, e, "r_noise_min", 1.0) != 1.0 || get(b, e, "r_noise_max", 1.0) != 1.0) {
        // The radius noise: the radius x r_noise_min + (r_noise_max - r_noise_min) x the noise
        // (not boiling)
        noise_fields(b, e, 0, "r_noise_freq", "r_noise_octaves", num, &row[GLARE_RN_CELLS],
                     &row[GLARE_RN_SEED], &row[GLARE_RN_OCTAVES], &row[GLARE_RN_FLAT]);
        row[GLARE_RN_MIN] = (float)get(b, e, "r_noise_min", 1.0);
        row[GLARE_RN_MAX] = (float)get(b, e, "r_noise_max", 1.0);
    }
    if (get(b, e, "noise_brightness", 0.0) != 0.0) {
        // noise_brightness: x it x the noise thresholded by noise_width and noise_softness as
        // the waves, averaged over blur_theta_map x the sector.
        noise_fields(b, e, 1, "noise_freq", "noise_octaves", num, &row[GLARE_NB_CELLS],
                     &row[GLARE_NB_SEED], &row[GLARE_NB_OCTAVES], &row[GLARE_NB_FLAT]);
        row[GLARE_NB] = (float)get(b, e, "noise_brightness", 0.0);
        row[GLARE_NB_WIDTH] = (float)(get(b, e, "noise_width", 0.3) * thick);
        row[GLARE_NB_SOFT] = (float)get(b, e, "noise_softness", 1.0);
        row[GLARE_NB_BLUR] = (float)fmin(fmax(get(b, e, "blur_theta_map", 0.0), 0.0), 1.0);
        // noise_boil_speed s: the draws read between their layers (bilinearly) at s x the
        // hotspot's offset from the frame's centre (half a pixel right and down) / a sixth of the
        // frame's width, along each axis (no change over time but by the hotspot's moves)
        const MsGlareGlobals *g = b->g;
        const double boil = get(b, e, "noise_boil_speed", 0.0) * 6.0 / fmax(g->frame_width, 1.0);
        row[GLARE_NB_ZX] = (float)(boil * (g->hotspot[0] - 0.5 * g->frame_width - 0.5));
        row[GLARE_NB_ZY] = (float)(boil * (g->hotspot[1] - 0.5 * g->frame_height + 0.5));
    }
}

// The shadow's move (in units of its element's radius, per unit of shadow_amount_at_edge)
// along one of the screen's axes, at q: how far its reference point (the hotspot, or the
// element with shadow_dist_calc "use element") is from the pivot along that axis, in frame
// widths, and d: shadow_animation_delay. None up to q = d, then (q - d) / (1 - q); at
// delay 0, q (not the limit). Away from the reference point's side. (A blob's shadow disc's
// edges along the hotspot's row and column, q 0.05 to 0.6 x delays 0, 0.05, 0.15, 0.3, 0.5 x
// amounts -1, 0.5, 1, 2, in 480 x 270, HD and UHD: within 0.005 R; linear in the amount and in
// the radius. The former 0.96 - q, 1.02 q / (1 - q)^0.15 at delay 0, put 80s Retribution's
// large haze's shadow 40 to 70 px off with the hotspot near the frame's edge.)
static double shadow_law(double q, double d) {
    if (d <= 0.0)
        return q;
    return q <= d ? 0.0 : (q - d) / fmax(1.0 - q, 0.01);
}

// Element e (just added, row `owner`) masked by the lens's shadow when it asks
// (use_shadow_p): a row of the shadow element of radius (R + 1.1 px) x shadow_rel_scale (R:
// the element's; the reference's shadow edge about a pixel further out than its elements'),
// centred on the element moved by R x amount x shadow_law along each axis
// (shadow_amount_at_edge), then by R x shadow_offset_along_axis away from the pivot along
// the axis from the hotspot and R x shadow_offset_off_axis across it; those moves stretched
// as the element (rel_width, rel_height on the screen, 1 / sqrt(its stretch) both ways).
void ms_lens_shadow(GlareBuilder *b, int e, int owner) {
    const MsGlareGlobals *g = b->g;
    if (b->shadow < 0 || get(b, e, "use_shadow_p", 0.0) == 0.0 || b->count >= b->max ||
        !(g->size > 0) || !(g->frame_width > 0))
        return;
    const double R = b->last_r;
    const double ax = g->pivot[0] - g->hotspot[0], ay = g->pivot[1] - g->hotspot[1];
    const double length = sqrt(ax * ax + ay * ay);
    // (the hotspot on the pivot: the axis towards +x, as ms_lens_place has it; the reference's
    // shadows there, 4 fancy spots "use element" at centres -0.47 .. 0.44: exact)
    const double ux = length > 0 ? ax / length : -1.0, uy = length > 0 ? ay / length : 0.0;
    float *row = b->rows[owner];
    // the reference point, from the pivot
    const int use_element = ms_json_is(b->nodes, e, "shadow_dist_calc", "use element");
    const double px = use_element ? row[GLARE_POS_X] - g->pivot[0] : -ax;
    const double py = use_element ? row[GLARE_POS_Y] - g->pivot[1] : -ay;
    const double delay = fmax(get(b, e, "shadow_animation_delay", 0.1), 0.0);
    const double amount = get(b, e, "shadow_amount_at_edge", 1.0);
    const double W = g->frame_width;
    const double law_x = px == 0.0 ? 0.0 : -copysign(shadow_law(fabs(px) / W, delay), px);
    const double law_y = py == 0.0 ? 0.0 : -copysign(shadow_law(fabs(py) / W, delay), py);
    const double rel_scale = get(b, e, "shadow_rel_scale", 1.0);
    // (use element: the offsets along and off the axis turned a half turn for an element
    // behind the pivot: away from it on the element's side; Island of Fantasy's ring at center
    // -0.245, -1, with and without an offset off the axis)
    // (use hotspot: never; turned there, Island's ring x5 to x26)
    const double side = use_element && px * -ax + py * -ay < 0.0 ? -1.0 : 1.0;
    const double along = -side * get(b, e, "shadow_offset_along_axis", 0.0);
    const double across = side * get(b, e, "shadow_offset_off_axis", 0.0);
    b->as_shadow = 1;
    b->shadow_r = R * rel_scale + 1.1 * rel_scale;
    const double rx = row[GLARE_REL_X] > 0 ? row[GLARE_REL_X] : 1.0;
    const double ry = row[GLARE_REL_Y] > 0 ? row[GLARE_REL_Y] : 1.0;
    // (measured at stretches 0.3 and 4.95, a needle at 0.038 out of its shadow)
    const double k = row[GLARE_SCALE_X];
    const double tx = k * (amount * law_x + along * ux - across * uy);
    const double ty = k * (amount * law_y + along * uy + across * ux);
    b->shadow_x = row[GLARE_POS_X] + R * rx * tx;
    b->shadow_y = row[GLARE_POS_Y] + R * ry * ty;
    const int at = b->count;
    ms_style_add_element(b, b->shadow);
    b->as_shadow = 0;
    if (b->count == at)
        return;
    b->rows[at][GLARE_HIDDEN] = 1.0f;
    // the shadow as wide and tall as its element (its rel_width, rel_height on the screen)
    b->rows[at][GLARE_TURNED_FRAME] = 1.0f;
    b->rows[at][GLARE_REL_X] *= row[GLARE_REL_X];
    b->rows[at][GLARE_REL_Y] *= row[GLARE_REL_Y];
    // (and stretched as it, taller along the element's own rotate, not the shadow's rotation
    // nor rotate_to_pivot: the reference's shadow's long axis at 90 + rotate degrees, at
    // rotate 0 / 45 / 90, with and without rotate_to_pivot, stretch 2 and 0.5)
    b->rows[at][GLARE_ROTATE] = (float)((get(b, e, "rotate", 0.0) + g->rotate) * RADIANS);
    b->rows[at][GLARE_SCALE_X] *= row[GLARE_SCALE_X];
    b->rows[at][GLARE_SCALE_Y] *= row[GLARE_SCALE_Y];
    row[GLARE_SHADOW_ROW] = (float)(at + 1);
    row[GLARE_SHADOW_INVERT] = (float)(get(b, e, "invert_shadow", 0.0) != 0.0);
    row[GLARE_SHADOW_OPACITY] = (float)(1.0 - get(b, e, "shadow_transparency", 0.0));
}

// Image k of the lens (`images`, an array): its size and channels, and where its
// texels start (floats, RGB); 0 if there is none (or it is not one).
static int image_at(const MsJson *nodes, int images, int k, int *w, int *h, int *channels,
                    size_t *start) {
    size_t at = 0;
    int i = 0;
    if (images < 0 || nodes[images].type != MS_JSON_ARRAY)
        return 0;
    for (int m = nodes[images].first; m >= 0; m = nodes[m].next, ++i) {
        const int iw = (int)ms_json_get(nodes, m, "xdim", 0.0);
        const int ih = (int)ms_json_get(nodes, m, "ydim", 0.0);
        const int ic = (int)ms_json_get(nodes, m, "elnum", 3.0);
        const int pixels = ms_json_member(nodes, m, "pixels");
        const int ok = iw > 0 && ih > 0 && iw <= 16384 && ih <= 16384 && (ic == 1 || ic == 3) &&
                       pixels >= 0 && nodes[pixels].type == MS_JSON_STRING &&
                       (size_t)nodes[pixels].length * 3 / 4 >= (size_t)iw * ih * ic;
        if (i == k) {
            *w = iw, *h = ih, *channels = ic, *start = at;
            return ok;
        }
        if (ok)
            at += (size_t)iw * ih * 3;
    }
    return 0;
}

// The lens's "images" member.
static int images_of(const MsJson *nodes) {
    const int value = ms_json_member(nodes, 0, "value");
    return ms_json_member(nodes, value >= 0 ? value : 0, "images");
}

size_t ms_lens_texel_count(const MsJson *nodes) {
    const int images = images_of(nodes);
    size_t total = 0, start;
    int w, h, channels;
    for (int k = 0; images >= 0 && k < nodes[images].count; ++k)
        if (image_at(nodes, images, k, &w, &h, &channels, &start))
            total = start + (size_t)w * h * 3;
    return total;
}

// The value of base64 character ch (-1: not one).
static int base64(char ch) {
    if (ch >= 'A' && ch <= 'Z')
        return ch - 'A';
    if (ch >= 'a' && ch <= 'z')
        return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9')
        return ch - '0' + 52;
    return ch == '+' ? 62 : ch == '/' ? 63 : -1;
}

// The pixels of `text` (base64, w x h x channels bytes) into `out` as RGB floats.
static void decode(const MsJson *text, int w, int h, int channels, float *out) {
    // 4 characters, 3 bytes; each byte a channel of a texel (grey: repeated)
    const size_t bytes = (size_t)w * h * channels;
    unsigned bits = 0;
    int held = 0;
    size_t n = 0;
    for (int c = 0; c < text->length && n < bytes; ++c) {
        const int v = base64(text->text[c]);
        if (v < 0)
            continue;
        bits = (bits << 6) | (unsigned)v;
        held += 6;
        if (held >= 8) {
            held -= 8;
            const float byte = (float)((bits >> held) & 255u) / 255.0f;
            if (channels == 3)
                out[n] = byte;
            else
                out[3 * n] = out[3 * n + 1] = out[3 * n + 2] = byte;
            ++n;
        }
    }
}

void ms_lens_texels(const MsJson *nodes, const MsLensTextures *textures, float *out) {
    const int images = images_of(nodes);
    size_t start;
    int w, h, channels;
    for (int k = 0; images >= 0 && k < nodes[images].count; ++k) {
        if (!image_at(nodes, images, k, &w, &h, &channels, &start))
            continue;
        int m = nodes[images].first;
        for (int i = 0; i < k; ++i)
            m = nodes[m].next;
        decode(&nodes[ms_json_member(nodes, m, "pixels")], w, h, channels, out + start);
    }
    for (int t = 0; textures && t < textures->count; ++t) {
        const MsLensTexture *in = &textures->list[t];
        if (in->kind < 0)
            decode(&nodes[ms_json_member(nodes, in->node, "pixels")], in->width, in->height,
                   in->channels, out + in->start);
    }
}

// An image written in the element itself (its "image" with "pixels", "xdim",
// "ydim", "elnum"), added after the lens's own images; its size and first texel.
static int written(GlareBuilder *b, int image, int *w, int *h, size_t *start) {
    MsLensTexture *list = b->textures ? b->textures->list : NULL;
    const int iw = (int)ms_json_get(b->nodes, image, "xdim", 0.0);
    const int ih = (int)ms_json_get(b->nodes, image, "ydim", 0.0);
    const int ic = (int)ms_json_get(b->nodes, image, "elnum", 3.0);
    const int pixels = ms_json_member(b->nodes, image, "pixels");
    if (!list || iw <= 0 || ih <= 0 || iw > 16384 || ih > 16384 || (ic != 1 && ic != 3) ||
        pixels < 0 || b->nodes[pixels].type != MS_JSON_STRING ||
        (size_t)b->nodes[pixels].length * 3 / 4 < (size_t)iw * ih * ic)
        return 0;
    for (int i = 0; i < b->textures->count; ++i)
        if (list[i].kind < 0 && list[i].node == image) {
            *w = iw, *h = ih, *start = list[i].start;
            return 1;
        }
    if (b->textures->count >= MS_LENS_MAX_GENERATED)
        return 0;
    MsLensTexture *in = &list[b->textures->count++];
    memset(in, 0, sizeof *in);
    in->kind = -1;
    in->width = iw, in->height = ih, in->channels = ic, in->node = image;
    in->start = b->textures->texels;
    b->textures->texels += (size_t)iw * ih * 3;
    *w = iw, *h = ih, *start = in->start;
    return 1;
}

// Up to `count` numbers of the JSON list `list` (nested lists flattened) into `out`; how many.
static int numbers(const MsJson *nodes, int list, float *out, int count) {
    int n = 0;
    for (int m = list >= 0 && (nodes[list].type == MS_JSON_ARRAY) ? nodes[list].first : -1;
         m >= 0 && n < count; m = nodes[m].next)
        if (nodes[m].type == MS_JSON_ARRAY)
            n += numbers(nodes, m, out + n, count - n);
        else
            out[n++] = (float)nodes[m].number;
    return n;
}

// A "measured" texture's statistics (tools/measure/texture_stats.py) into its row
// (glare_layout.h GLARE_STATS_*; angles to radians).
static void measured_stats(const MsJson *nodes, int image, float *stats) {
    float v[GLARE_STATS];
    memset(stats, 0, GLARE_STATS * sizeof *stats);
    numbers(nodes, ms_json_member(nodes, image, "centres"), stats + GLARE_STATS_CENTRES, 6);
    stats[GLARE_STATS_ELONGATION] = 1.0f;
    if (numbers(nodes, ms_json_member(nodes, image, "ellipse"), v, 2) == 2) {
        stats[GLARE_STATS_ELONGATION] = v[0];
        stats[GLARE_STATS_ANGLE] = (float)(v[1] * RADIANS);
    }
    // detail: contrast, frequency, slope, anisotropy, angle of the streaks, skew
    if (numbers(nodes, ms_json_member(nodes, image, "detail"), v, 6) == 6) {
        stats[GLARE_STATS_CONTRAST] = v[0];
        stats[GLARE_STATS_FREQUENCY] = v[1];
        stats[GLARE_STATS_SLOPE] = v[2];
        stats[GLARE_STATS_ANISOTROPY] = v[3];
        stats[GLARE_STATS_STREAKS] = (float)(v[4] * RADIANS);
        stats[GLARE_STATS_SKEW] = v[5];
    }
    stats[GLARE_STATS_CHROMA] = (float)ms_json_get(nodes, image, "chroma", 0.0);
    if (numbers(nodes, ms_json_member(nodes, image, "specks"), v, 2) == 2) {
        stats[GLARE_STATS_SPECKS] = v[0];
        stats[GLARE_STATS_SPECK_SIZE] = v[1];
    }
    numbers(nodes, ms_json_member(nodes, image, "profile"), stats + GLARE_STATS_PROFILE,
            3 * GLARE_PROFILE_BINS);
    if (numbers(nodes, ms_json_member(nodes, image, "shards"), v, GLARE_SHARD_FIELDS) !=
        GLARE_SHARD_FIELDS)
        return;
    memcpy(stats + GLARE_STATS_SHARDS, v, GLARE_SHARD_FIELDS * sizeof *v);
    stats[GLARE_STATS_SHARDS] = fminf(fmaxf(v[0], 0.0f), GLARE_MAX_SHARDS);
    // each shard where the image has it, when listed
    const int listed =
        numbers(nodes, ms_json_member(nodes, image, "shard_list"), stats + GLARE_STATS_SHARD_LIST,
                GLARE_MAX_SHARDS * GLARE_LISTED_FIELDS) /
        GLARE_LISTED_FIELDS;
    stats[GLARE_STATS_LISTED] = (float)listed;
}

// One of MillSaph's own textures, as `image` ({"generate": ...}) asks: added to
// the ones to generate (the same settings: the same texture); its size and first texel.
static int generated(GlareBuilder *b, int image, int *w, int *h, size_t *start) {
    // ("field": a plain colour, "color" [r, g, b], as amount, scale, detail)
    static const char *const kinds[] = {"dirt", "glint", "ramp", "iris", "field", "measured"};
    static const int sizes[] = {512, 256, 128, 256, 64, 384}; // texels a side by default
    MsLensTextures *t = b->textures;
    int kind = -1;
    for (int k = 0; k < 6; ++k)
        if (ms_json_is(b->nodes, image, "generate", kinds[k]))
            kind = k;
    if (!t || kind < 0)
        return 0;
    const int side =
        (int)fmin(fmax(ms_json_get(b->nodes, image, "texels", sizes[kind]), 8.0), 2048.0);
    double color[3] = {1.0, 1.0, 1.0};
    if (kind == 4) {
        const int list = ms_json_member(b->nodes, image, "color");
        int i = 0;
        for (int m = list >= 0 && b->nodes[list].type == MS_JSON_ARRAY ? b->nodes[list].first : -1;
             m >= 0 && i < 3; m = b->nodes[m].next, ++i)
            color[i] = b->nodes[m].number;
    }
    // (a "field": "aspect" its width / height, "edges" [x, y] its fades to the edges)
    const double aspect = kind == GLARE_TEXTURE_FIELD || kind == GLARE_TEXTURE_MEASURED
                              ? fmin(fmax(ms_json_get(b->nodes, image, "aspect", 1.0), 0.05), 20.0)
                              : 1.0;
    double edges[2] = {0.0, 0.0};
    if (kind == 4) {
        const int list = ms_json_member(b->nodes, image, "edges");
        int i = 0;
        for (int m = list >= 0 && b->nodes[list].type == MS_JSON_ARRAY ? b->nodes[list].first : -1;
             m >= 0 && i < 2; m = b->nodes[m].next, ++i)
            edges[i] = b->nodes[m].number;
    }
    MsLensTexture want;
    memset(&want, 0, sizeof want);
    want.kind = kind;
    want.seed = ms_json_get(b->nodes, image, "seed", 0.0);
    want.amount = kind == 4 ? color[0]
                            : ms_json_get(b->nodes, image, "amount",
                                          kind == 0   ? 0.35
                                          : kind == 2 ? 1.0
                                                      : 0.5);
    want.scale = kind == 4 ? color[1] : ms_json_get(b->nodes, image, "scale", 1.0);
    want.detail = kind == 4 ? color[2] : ms_json_get(b->nodes, image, "detail", 0.5);
    want.edge_x = edges[0], want.edge_y = edges[1];
    want.sides = (int)ms_json_get(b->nodes, image, "sides", kind == 3 ? 6 : 0);
    want.width = aspect >= 1.0 ? side : (int)fmax(round(side * aspect), 2.0);
    want.height = aspect >= 1.0 ? (int)fmax(round(side / aspect), 2.0) : side;
    want.mean = ms_json_get(b->nodes, image, "mean", 0.0);
    want.mean_radius = fmin(fmax(ms_json_get(b->nodes, image, "mean_radius", 1.0), 0.05), 1.0);
    if (kind == GLARE_TEXTURE_MEASURED)
        measured_stats(b->nodes, image, want.stats);
    // (a field's brightness across x and y, when listed: "profile_x", "profile_y")
    const int bands = GLARE_FIELD_BINS;
    if (kind == GLARE_TEXTURE_FIELD &&
        numbers(b->nodes, ms_json_member(b->nodes, image, "profile_x"), want.stats + GLARE_FIELD_X,
                bands) == bands &&
        numbers(b->nodes, ms_json_member(b->nodes, image, "profile_y"), want.stats + GLARE_FIELD_Y,
                bands) == bands)
        want.stats[GLARE_FIELD_PROFILED] = 1.0f;
    want.start = t->texels;
    want.node = -1;
    want.channels = 3;
    for (int i = 0; i < t->count; ++i) {
        const MsLensTexture *have = &t->list[i];
        if (have->kind == want.kind && have->seed == want.seed && have->amount == want.amount &&
            have->scale == want.scale && have->detail == want.detail && have->sides == want.sides &&
            have->width == want.width && have->height == want.height && have->mean == want.mean &&
            have->mean_radius == want.mean_radius && have->edge_x == want.edge_x &&
            have->edge_y == want.edge_y && !memcmp(have->stats, want.stats, sizeof want.stats)) {
            *w = have->width, *h = have->height, *start = have->start;
            return 1;
        }
    }
    if (t->count >= MS_LENS_MAX_GENERATED)
        return 0;
    t->list[t->count++] = want;
    t->texels += (size_t)want.width * want.height * 3;
    *w = want.width, *h = want.height, *start = want.start;
    return 1;
}

// Saturation s: on each element's colour (each stop's, x its gains, Color included; after
// Gamma), v -> max(l + (v - l) s, 0), l = (5 r + 8 g + 3 b) / 16; the stops then
// interpolated. Pure red, green, blue blobs at 0.5: the weights exact; a blob at 1.8 after
// Gamma, Color or Hotspot Color: exact, its blue at 0; a polar flare of 2 stops: its stops
// saturated (red 0 at its peak, the sum's law would not). (Not its image's texels: an image
// of the lens multiplies the colours as they are.)
// (an element of negative colours, darkening: saturated as its opposite)
void ms_lens_saturate(double saturation, const double in[3], float out[3]) {
    const double sign = in[0] + in[1] + in[2] < 0.0 ? -1.0 : 1.0;
    const double l = sign * (5.0 * in[0] + 8.0 * in[1] + 3.0 * in[2]) / 16.0;
    for (int c = 0; c < 3; ++c)
        out[c] = (float)(saturation == 1.0 ? in[c]
                                           : sign * fmax(l + (sign * in[c] - l) * saturation, 0.0));
}

void ms_lens_colour(const GlareBuilder *b, float *row) {
    const MsGlareGlobals *g = b->g;
    double v[3];
    if (row[GLARE_KIND] == GLARE_STOPS) {
        const int stops = (int)row[GLARE_STOP_COUNT];
        for (int k = 0; k < stops && k < GLARE_MAX_STOPS; ++k) {
            float *stop = &row[GLARE_STOP_COLORS + 3 * k];
            for (int c = 0; c < 3; ++c)
                v[c] = (double)stop[c] * row[GLARE_GAIN_R + c] * g->color[c];
            ms_lens_saturate(g->saturation, v, stop);
        }
        for (int c = 0; c < 3; ++c)
            row[GLARE_GAIN_R + c] = 1.0f;
        return;
    }
    for (int c = 0; c < 3; ++c)
        v[c] = (double)row[GLARE_GAIN_R + c] * g->color[c];
    ms_lens_saturate(g->saturation, v, &row[GLARE_GAIN_R]);
}

// Element e's image (its "image": {"save_index": k} or {"generate": ...}) on its
// row (just added):
// where it is and how big (fitted on MillSaph's test images at 512 x 512, exact maps): the
// side that fits (the shorter one; a texture: the longer) 2 (R + 1.5) px x
// image_scale_size (image_absolute_size_p: the frame's width; a texture: 2 R, no image_*
// setting), its columns turned by rotate + image_offset_rotate (+ the angle from the pivot
// with rotate_to_pivot; image_absolute_rotate_p: image_offset_rotate only), its rows a
// quarter turn clockwise from them, then stretched as the element (in the element's frame;
// image_absolute_rotate_p: in the screen's, the element's turn left out: measured on a polar
// flare turned 114 deg, stretch 0.33 to 6 and offset_stretch_by_dist, both ways),
// centred on the element (image_absolute_position_p: the pivot) moved by image_offset_x, y
// x half that side. A texture: the image x its colours (not its brightness).
void ms_lens_image(GlareBuilder *b, int e, float *row) {
    const MsGlareGlobals *g = b->g;
    const int image = ms_json_member(b->nodes, e, "image");
    int w, h, channels;
    size_t start;
    const int texture = is_type(b, e, "texture");
    int found = image >= 0 && b->images >= 0 &&
                image_at(b->nodes, b->images, (int)ms_json_get(b->nodes, image, "save_index", -1.0),
                         &w, &h, &channels, &start);
    if (image >= 0 && !found)
        found = generated(b, image, &w, &h, &start) || written(b, image, &w, &h, &start);
    if (!found || start + (size_t)w * h * 3 >= (1u << 24)) { // (indices exact in floats)
        if (texture) // (a texture without its image: nothing)
            row[GLARE_R] = 0.0f;
        return;
    }
    double side = !texture && get(b, e, "image_absolute_size_p", 0.0) != 0.0 ? g->frame_width
                  : texture ? 2.0 * b->last_r
                            : 2.0 * (b->last_r + 1.5);
    if (!texture)
        side *= get(b, e, "image_scale_size", 1.0);
    // (image_absolute_size_p: the frame's width across the image's longer side, as its
    // frame-sized images (480 x 270) cover the frame: Seek Truth's dark-edged field)
    const int whole = !texture && get(b, e, "image_absolute_size_p", 0.0) != 0.0;
    const double texel = side / (texture || whole ? fmax(w, h) : fmin(w, h)); // pixels
    double angle = texture ? 0.0 : get(b, e, "image_offset_rotate", 0.0) * RADIANS;
    if (texture || get(b, e, "image_absolute_rotate_p", 0.0) == 0.0) {
        angle += get(b, e, "rotate", 0.0) * RADIANS;
        const double dx = row[GLARE_POS_X] - g->pivot[0], dy = row[GLARE_POS_Y] - g->pivot[1];
        if (get(b, e, "rotate_to_pivot", 0.0) != 0.0 && (dx != 0 || dy != 0))
            angle += atan2(dy, dx);
    }
    // a pixel's offset to texels: undo the element's stretch in its frame (turned by
    // GLARE_ROTATE: x / (rel_width / sqrt(s)), y / (rel_height sqrt(s))), then turn into the
    // image's columns (cos a, sin a) and rows (sin a, -cos a), / the texel
    // U: a pixel's offset into the element's frame, unstretched and unscaled, turned back to
    // the screen's axes: R(rot) diag(1 / kx, 1 / ky) R(-rot) diag(1 / rw, 1 / rh), as
    // ms_glare::element_value
    // (image_absolute_size_p: the image on the screen, not under the element's stretch nor its
    // rel_width, rel_height; the element's size, under them, wherever it is: Call Your
    // Girlfriend's frame-wide images under rel_height 0.07, at the pivot or the element)
    const int on_screen = !texture && get(b, e, "image_absolute_size_p", 0.0) != 0.0;
    const double sx = on_screen ? 1.0 : fmax(row[GLARE_SCALE_X], 1e-6);
    const double sy = on_screen ? 1.0 : fmax(row[GLARE_SCALE_Y], 1e-6);
    const double rw = on_screen ? 1.0 : fmax(row[GLARE_REL_X], 1e-6);
    const double rh = on_screen ? 1.0 : fmax(row[GLARE_REL_Y], 1e-6);
    const double rot =
        !texture && get(b, e, "image_absolute_rotate_p", 0.0) != 0.0 ? 0.0 : row[GLARE_ROTATE];
    double m[2][2] = {{1.0 / rw, 0.0}, {0.0, 1.0 / rh}};
    const double cb = cos(rot), sb = sin(rot);
    double t[2][2] = {{(cb * m[0][0] + sb * m[1][0]) / sx, (cb * m[0][1] + sb * m[1][1]) / sx},
                      {(-sb * m[0][0] + cb * m[1][0]) / sy, (-sb * m[0][1] + cb * m[1][1]) / sy}};
    const double cr = cos(rot), sr = sin(rot);
    const double u00 = cr * t[0][0] - sr * t[1][0], u01 = cr * t[0][1] - sr * t[1][1];
    const double u10 = sr * t[0][0] + cr * t[1][0], u11 = sr * t[0][1] + cr * t[1][1];
    const double ca = cos(angle), sa = sin(angle);
    double cx = row[GLARE_POS_X], cy = row[GLARE_POS_Y];
    if (!texture && get(b, e, "image_absolute_position_p", 0.0) != 0.0)
        cx = g->pivot[0], cy = g->pivot[1];
    if (!texture) {
        cx += get(b, e, "image_offset_x", 0.0) * side / 2.0;
        cy += get(b, e, "image_offset_y", 0.0) * side / 2.0;
    }
    row[GLARE_TEX] = 1.0f;
    row[GLARE_TEX_START] = (float)start;
    row[GLARE_TEX_W] = (float)w;
    row[GLARE_TEX_H] = (float)h;
    row[GLARE_TEX_X] = (float)cx;
    row[GLARE_TEX_Y] = (float)cy;
    row[GLARE_TEX_M00] = (float)((ca * u00 + sa * u10) / texel);
    row[GLARE_TEX_M01] = (float)((ca * u01 + sa * u11) / texel);
    row[GLARE_TEX_M10] = (float)((sa * u00 - ca * u10) / texel);
    row[GLARE_TEX_M11] = (float)((sa * u01 - ca * u11) / texel);
    if (texture) {
        // the image alone, as far as its corners reach, x its colours (not its brightness)
        const double reach = 0.5 * texel * hypot(w, h) * fmax(fmax(sx, sy), 1.0) *
                             fmax(fmax(row[GLARE_REL_X], row[GLARE_REL_Y]), 1.0);
        // (its gain: the Lens Flare's factors, add_stops' brightness left out; under Gamma g,
        // the image's texels v^(1 / g), its colours unchanged: a texture of colours (1, 0.2,
        // 0.05) on an image (1, 0.5, 0.1) at brightness 0.25 and 2: exact)
        double colors[3] = {1, 1, 1}, tint[3] = {1, 1, 1};
        get_list(b, e, "colors", colors, 3);
        get_list(b, e, "tint", tint, 3);
        const double bright = get(b, e, "brightness", 1.0);
        row[GLARE_KIND] = GLARE_IMAGE;
        row[GLARE_R] = (float)(reach + 2.0 * texel);
        row[GLARE_SCALE_X] = row[GLARE_SCALE_Y] = 1.0f;
        for (int c = 0; c < 3; ++c)
            row[GLARE_GAIN_R + c] *= (float)(bright > 0 ? tint[c] * colors[c] : 0.0);
    }
    // (Gamma and Saturation on its texels: ms_lensflare_draw; on a spot too: its stops'
    // colours x the image, each raised; a flat (1, 0.5, 0.1) image on a white spot at
    // brightness 0.25: exact)
}
