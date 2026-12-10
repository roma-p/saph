// MS_Glare's style as the kernels get it: one row of GLARE_FIELDS floats per element (the
// elements that draw, the containers flattened), built by effects/glare_style.c from the
// style's text and read by src/halide/glare_generator.cpp. Shared by C and C++.

#pragma once

#define GLARE_MAX_ELEMENTS 256
// Lens Flare's rows: the elements at up to 16 times of a motion blur (a constant size: the
// kernel faster than with a size of its own each render)
#define GLARE_MAX_ROWS (16 * GLARE_MAX_ELEMENTS)
#define GLARE_MAX_STOPS 144 // colour stops of an element (the presets: 132 at most)
#define GLARE_MAX_LINES 64  // ray lines of a rays element
// Lens Flare's rays: their seed's whole part modulo this (lensflare_draws.h)
#define LENS_DRAW_SEEDS 1048576
#define GLARE_MAX_SIDES 16 // sides of a polygon

// An element's kind (GLARE_KIND).
enum {
    GLARE_FALLOFF = 0, // one colour stop: the soft blob falloff
    GLARE_STOPS = 1,   // colour stops along the radius (spot, ring, blob, polar_flare, fancy_spot)
    GLARE_RAYS = 2,    // ray lines through the centre
    GLARE_IMAGE = 3,   // Lens Flare's texture: its image alone (GLARE_TEX_*)
    GLARE_KINDS = 4,
};

// Lens Flare's draw: each list (GLARE_DRAW_*) in parts, one per kind (GLARE_KIND: 0 to
// GLARE_KINDS - 1), then the kinds drawn with less work, the rows' options allowing
// (ms_lensflare.c row_part):
enum {
    // stops without shift_edge, stretch_distort, limacon, radius waves, waves, or a sector short
    // of a whole turn or soft: none of those computed (a radius noise that only shrinks them,
    // kept)
    GLARE_PART_BARE_STOPS = GLARE_KINDS,
    GLARE_PART_SECTOR_STOPS, // the same with their sector
    GLARE_PART_BARE_RAYS,    // rays in Lens Flare's turned frame without shift_edge
    GLARE_PARTS,             // a list's parts
};

// Lens Flare: how a row is drawn (ms_lensflare_draw sums each list apart: the shadow costs
// another element's value, the noises and images their own work), each list in parts
// (GLARE_PART_*): plain or special, without a shadow or masked by bare stops; any other row
// (a shadow of another kind, a part no list has: glare_part_drawn) in GLARE_DRAW_ANY's part 0,
// which draws any row. (Each part is code the GPU's driver compiles at the first render: those
// no lens of the presets uses are left to GLARE_DRAW_ANY.)
enum {
    GLARE_DRAW_PLAIN = 0,
    GLARE_DRAW_BARE_SHADOWED = 1, // masked by its shadow, bare stops (GLARE_PART_BARE_STOPS)
    GLARE_DRAW_SPECIAL = 2,       // with noises or an image
    GLARE_DRAW_SPECIAL_BARE_SHADOWED = 3, // both
    GLARE_DRAW_ANY = 4,                   // any row, in its part 0
    GLARE_DRAW_LISTS = 5,
};

// Whether list `list` (GLARE_DRAW_*) has part `part` (GLARE_PART_*): the lists but
// GLARE_DRAW_ANY each kind's part but the rays' (in Lens Flare's turned frame, without
// shift_edge: GLARE_PART_BARE_RAYS) and the images' (special lists only).
static inline int glare_part_drawn(int list, int part) {
    if (list == GLARE_DRAW_ANY)
        return part == 0;
    return part != GLARE_RAYS && (part != GLARE_IMAGE || list == GLARE_DRAW_SPECIAL ||
                                  list == GLARE_DRAW_SPECIAL_BARE_SHADOWED);
}

// Lens Flare's generated textures (an element's "image": {"generate": ...}).
enum {
    GLARE_TEXTURE_DIRT = 0,  // lens dirt: dust specks and smudges
    GLARE_TEXTURE_GLINT = 1, // a prism glint: a rainbow streak
    GLARE_TEXTURE_RAMP = 2,  // a rainbow ramp, radial or across
    GLARE_TEXTURE_IRIS = 3,  // an iris: a polygon of blades with fine streaks and ripples
    GLARE_TEXTURE_FIELD = 4, // a plain colour (amount, scale, detail: its red, green, blue)
    // a texture made from an image's statistics (GLARE_STATS_*): its colours over an
    // elliptical radius, a noise of its spectrum, streaks, contrast and colour, its specks
    GLARE_TEXTURE_MEASURED = 5,
};

// A measured texture's statistics (tools/measure/texture_stats.py; q: the texture's centre at
// 0, y up, 1 = half its shorter side), in a row of GLARE_STATS floats:
enum {
    GLARE_STATS_CENTRES = 0,     // each channel's centre (x, y): 6 floats
    GLARE_STATS_ELONGATION = 6,  // the ellipse's axes ratio (>= 1), area kept
    GLARE_STATS_ANGLE = 7,       // its long axis (radians, CCW from +x)
    GLARE_STATS_CONTRAST = 8,    // the detail's standard deviation (x the profile)
    GLARE_STATS_FREQUENCY = 9,   // the frequency under which half its power lies (cycles / q)
    GLARE_STATS_SLOPE = 10,      // its power spectrum's slope (log / log)
    GLARE_STATS_ANISOTROPY = 11, // its streaks: anisotropy 0..1 (structure tensor)
    GLARE_STATS_STREAKS = 12,    // their angle (radians)
    GLARE_STATS_SKEW = 13,       // its lognormal shape (skewness: bright filaments > 0)
    GLARE_STATS_CHROMA = 14,     // each channel's own departure (colour noise)
    GLARE_STATS_SPECKS = 15,     // isolated bright points per q^2
    GLARE_STATS_SPECK_SIZE = 16, // their half width (q)
    GLARE_STATS_PROFILE = 24,    // each channel's mean over the radius: GLARE_PROFILE_BINS each
    GLARE_PROFILE_BINS = 32,     // from radius 0 to GLARE_PROFILE_REACH
    // its shards (a streak photo's thin sharp pieces; count 0: none), in this order:
    GLARE_STATS_SHARDS = 120,  // count (at most GLARE_MAX_SHARDS)
    GLARE_SHARD_DISTANCE = 1,  // their centre's distance to the texture's (mean, sd; q)
    GLARE_SHARD_ANGLE = 3,     // their axis (mean, sd; degrees)
    GLARE_SHARD_LENGTH = 5,    // (mean, sd; q)
    GLARE_SHARD_WIDTH = 7,     // at half their peak (q)
    GLARE_SHARD_SHARPNESS = 8, // their profile across: exp(-ln 2 |2 t / width|^sharpness)
    GLARE_SHARD_ALIGNED = 9,   // 0..1: how much they lie along the direction to the centre
    GLARE_SHARD_SHARE = 10,    // their share of the image's light (the profile keeps the rest)
    GLARE_SHARD_PEAK = 11,     // their peak
    GLARE_SHARD_ACROSS = 12,   // each channel's offset across them (widths): 3 floats
    GLARE_SHARD_ALONG = 15,    // and along them (lengths): 3 floats
    GLARE_SHARD_COLOUR = 18,   // their colour (largest channel 1): 3 floats
    GLARE_SHARD_FIELDS = 21,
    GLARE_MAX_SHARDS = 8,
    // each of them where the image has it (count 0: drawn at random from the statistics):
    GLARE_STATS_LISTED = 17,                                          // their count
    GLARE_STATS_SHARD_LIST = GLARE_STATS_SHARDS + GLARE_SHARD_FIELDS, // then one after another:
    GLARE_LISTED_X = 0,                                               // its centre (q)
    GLARE_LISTED_Y = 1,
    GLARE_LISTED_ANGLE = 2, // its axis (degrees, pointing away from the centre)
    GLARE_LISTED_LENGTH = 3,
    GLARE_LISTED_WIDTH = 4,
    GLARE_LISTED_PEAK = 5,
    GLARE_LISTED_FIELDS = 6,
    GLARE_STATS = 192,
    // a field's (GLARE_TEXTURE_FIELD) brightness across it, in the same row: its image's ratio
    // to its mean in GLARE_FIELD_BINS bands across x (left first), then y (bottom first), then
    // 1 when it has them (else a plain colour)
    GLARE_FIELD_BINS = 24,
    GLARE_FIELD_X = 0,
    GLARE_FIELD_Y = GLARE_FIELD_X + GLARE_FIELD_BINS,
    GLARE_FIELD_PROFILED = GLARE_FIELD_Y + GLARE_FIELD_BINS,
};
#define GLARE_PROFILE_REACH 1.6f

// Lens Flare's images: their texels (RGB floats, row 0 first, one image after the other)
// in an image GLARE_TEXEL_ROW floats wide.
#define GLARE_TEXEL_ROW 4096

// The fields of a row (sizes, lengths in pixels of the render; angles in radians).
enum {
    GLARE_KIND,
    GLARE_R,         // the gradient's radius (stops) or the ray length (rays)
    GLARE_FALLOFF_R, // FALLOFF: the profile's radius
    GLARE_GAIN_R,    // brightness x tint (x colour for FALLOFF and RAYS), per channel
    GLARE_GAIN_G,
    GLARE_GAIN_B,
    GLARE_SCALE_X, // the element frame: x / (rel_width x stretch), y / (rel_height x ...)
    GLARE_SCALE_Y,
    GLARE_ANGLE_X,    // the frame of the angles (sectors, waves) and of the rays' width:
    GLARE_ANGLE_Y,    // x / rel_width, y / rel_height (no stretch)
    GLARE_ROTATE,     // its rotation
    GLARE_CLIP_R,     // FALLOFF, RAYS: nothing beyond this radius of the offset / CLIP_SCALE
    GLARE_CLIP_SCALE, // FALLOFF: the stretch's scale (RAYS: 1)
    GLARE_SECTOR,     // 1: an angular sector (polar_flare, fancy_spot)
    GLARE_CRISP,      // 1: the band's edges over one pixel (polar_flare), else over ~2; 2 (Lens
                      // Flare): a ramp of 1.18 px centred 0.21 px out
    GLARE_POS_X,      // Lens Flare: the element's centre (pixels, y up; Glare: 0)
    GLARE_POS_Y,
    GLARE_SHADOW_ROW,     // Lens Flare: 1 + the row of the shadow that masks it (0: none)
    GLARE_SHADOW_INVERT,  // 1: masked by 1 - the shadow
    GLARE_SHADOW_OPACITY, // 1 - shadow_transparency
    GLARE_HIDDEN,         // 1: a shadow's row, not drawn
    GLARE_TURNED_FRAME,   // 1 (Lens Flare): stretched in its own turned frame (Glare: along x,
                          // y; 2: Glare's renderer 8, the stretch alone turned)
    GLARE_ATMOSPHERE,     // 1 (Lens Flare): x the Atmosphere (not ignore_atmosphere)
    GLARE_RN_OCTAVES,     // Lens Flare, radius noise (r_noise): octaves (0: none)
    GLARE_RN_MIN,         // its radius scale at the noise's 0 and 1
    GLARE_RN_MAX,
    GLARE_RN_CELLS,   // its cells across the sector (octave 0; 0: the noise a constant)
    GLARE_RN_SEED,    // the whole seed (the cells' first draw)
    GLARE_RN_FLAT,    // the constant noise when there is no cell (Glare: CELLS the radius of
                      // the circle its noise is read on, SEED the third coordinate, FLAT the
                      // octaves' scale; glare_elements.h polar_noises)
    GLARE_WAVE_LENS,  // 1 (Lens Flare): the waves x wave_brightness, by width and softness
    GLARE_WAVE_SOFT,  // wave_softness
    GLARE_WAVE_PHASE, // wave_phase
    GLARE_WAVE_BLUR,  // 1 (Lens Flare, blur_theta_map): the waves (with noise_brightness's noise
                      // as GLARE_WAVE_NOISE says) are its angular map, averaged as the noise
    GLARE_NB,         // Lens Flare, noise_brightness: x this x the thresholded noise (0: none)
    GLARE_NB_WIDTH,   // noise_width, noise_softness: the threshold, as the waves'
    GLARE_NB_SOFT,
    GLARE_NB_CELLS, // as GLARE_RN_*: cells, seed, octaves, the constant without cells
    GLARE_NB_SEED,
    GLARE_NB_OCTAVES,
    GLARE_NB_FLAT,
    GLARE_NB_BLUR, // blur_theta_map: the thresholded noise (or GLARE_WAVE_BLUR's map) averaged
                   // over this x the sector
    GLARE_NB_ZX,   // noise_boil_speed: where its draws are read between their layers (x, y)
    GLARE_NB_ZY,
    // Lens Flare: the noises' repeats across the sector (ms_lensflare.c share_noises)
    GLARE_NOISE_REPEATS,
    GLARE_NOISE_SLOT, // Lens Flare: the row of the noise rows with its noises (the rows
                      // of a motion blur's times share them)
    GLARE_TN_AMP,     // Lens Flare, noise_amp: x max(1 + this x a fbm, 0) (0: none), the
    GLARE_TN_FX,      // fbm at (dx x FX, dy x FY, Z) (pixels from the centre), octaves
    GLARE_TN_FY,      // PERSIST^k
    GLARE_TN_Z,       // (Z and U: where it is read, by the element's position)
    GLARE_TN_U,
    GLARE_TN_PERSIST,
    GLARE_STREAK_AMP,  // Lens Flare, RAYS' streaks: each line x max(1 + AMP (mean + k n), 0),
    GLARE_STREAK_FREQ, // n a fbm of t x FREQ, t the offset across it / its width, PERSIST^k
                       // (a table per noise slot, lensflare_generator.cpp)
    GLARE_STREAK_PERSIST,
    GLARE_STREAK_SEED,
    GLARE_BRIGHT_RESPONSE, // Lens Flare: brightness_response, width_response (Occlusion Scale)
    GLARE_WIDTH_RESPONSE,
    GLARE_TEX,       // Lens Flare: 1 when an image multiplies the element (or is it)
    GLARE_TEX_START, // its first texel's index (floats), its size in texels
    GLARE_TEX_W,
    GLARE_TEX_H,
    GLARE_TEX_X, // its centre (pixels, y up)
    GLARE_TEX_Y,
    GLARE_TEX_M00, // a pixel's offset from the centre to texels (column, row), the
    GLARE_TEX_M01, // texel (w / 2, h / 2) at the centre
    GLARE_TEX_M10,
    GLARE_TEX_M11,
    GLARE_REL_X,    // Lens Flare: rel_width, rel_height x Rel Heights, in the screen's
    GLARE_REL_Y,    // frame (GLARE_SCALE_*: the stretch alone)
    GLARE_DISTORT,  // Lens Flare, a spot's stretch_distort: its strength (ms_glare::element_value)
    GLARE_LIMACON,  // Lens Flare, a polar flare's or fancy spot's stretch_distort: b (idem)
    GLARE_LIM_AXIS, // Lens Flare, the latter's: from its x (0), its -y (1)
    GLARE_UNTURN,   // Lens Flare: its shape turned by GLARE_ROTATE less this
    GLARE_RAY_MIN,  // RAYS: the shortest line / the longest (1: all the longest)
    GLARE_RAY_SEED, // RAYS: the lines' random lengths and turns: seed, jitter_angles
    GLARE_RAY_JITTER,
    GLARE_RAY_DRAWS,  // RAYS: 1 the Lens Flare's measured draws (lensflare_draws.h; the seed
                      // then floor(rand_seed) mod 2^20), 0 MillSaph's own (Glare)
    GLARE_START,      // the sector's start angle (and the polygon's first vertex)
    GLARE_WIDTH,      // the sector's angular width (2 pi: whole)
    GLARE_SOFTNESS,   // arc_edge_softness
    GLARE_REPEATS,    // the angular window's repeats
    GLARE_SIDES,      // polygon sides (0: a circle)
    GLARE_POLY_START, // the polygon's first vertex (Glare: GLARE_START; Lens Flare: pi,
                      // whatever start_angle)
    // Lens Flare: 1 when the polygon is irregular (random_side_lengths), its vertices' angles
    // from the first (GLARE_POLY_START), increasing, then 2 pi, then more than 2 pi up to
    // GLARE_MAX_SIDES (else regular: GLARE_SIDES alone)
    GLARE_IRREGULAR,
    GLARE_VERTICES,
    GLARE_VERTICES_END = GLARE_VERTICES + GLARE_MAX_SIDES,
    GLARE_ROUNDNESS, // the polygon's edge radius lerped towards the circle
    GLARE_FADE,      // fade_gradient
    GLARE_SIGMA,     // the radial profile's gaussian blur (Blur Gradient), 0: none
    GLARE_BLUR_CUT,  // Lens Flare: that gaussian cut at this many sigmas (0: not cut)
    GLARE_MIRROR,    // Lens Flare: the share of its mirror its blur takes across the centre
    GLARE_BOOST,     // 1 + offset_bright
    GLARE_WAVE,      // wave_brightness
    GLARE_WAVE_FREQ,
    GLARE_WAVE_WIDTH,
    GLARE_RW_MIN, // radius waves: min, max, frequency, spikyness
    GLARE_RW_MAX,
    GLARE_RW_FREQ,
    GLARE_RW_SPIKE,
    GLARE_WAVE_NOISE, // Lens Flare, a polar flare with waves and noise_brightness: 1 their sum
                      // (mult_brightness_p 0), 2 the waves x (1 + nb (noise - 0.5)) (1); 0 product
    GLARE_SHIFT_EDGE, // Lens Flare's polar flares, shift_edge s: the profile's circle of radius
    GLARE_SHIFT_DIR,  // r centred s r away along this angle (radians, y up) (0: none)
    GLARE_NB_TURN,    // 1: its noise_brightness across a whole turn (else across its sector)
    GLARE_LINES,      // RAYS: number of lines
    GLARE_RAY_WIDTH,  // RAYS: the half width across a line
    GLARE_STOP_COUNT, // STOPS: number of stops
    GLARE_STOP_RADII, // STOPS: GLARE_MAX_STOPS radii (fractions of R)
    GLARE_STOP_COLORS = GLARE_STOP_RADII + GLARE_MAX_STOPS, // their RGB colours
    GLARE_FIELDS = GLARE_STOP_COLORS + 3 * GLARE_MAX_STOPS,
};
