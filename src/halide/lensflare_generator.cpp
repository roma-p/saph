// MS_LensFlare in Halide (effects/ms_lensflare.c runs the kernels; the elements are Glare's,
// glare_elements.h, each at its own place along the flare's axis):
//   ms_lensflare_occlusion  how much of the flare shows: 1 - f^2, f the Occlusion input's
//                           mean alpha (or luma) over a disc at the hotspot (of radius
//                           Occlusion Softness), and the hotspot's shift away from what
//                           hides it, in pixel (0, 0) (run alone, before the rows are laid)
//   ms_lensflare_draw       the flare: the sum of the style's elements (glare_layout.h) at
//                           each pixel, each where it reaches (those that take it x the
//                           Atmosphere, a noise over the frame), x the occlusion's value;
//                           each row's radial profile first, in a table read at each pixel
//   ms_lensflare_glow       the Diffraction Glow added: the Occlusion input's edges (and the
//                           frame's top and right edges over it) near the hotspot, blurred,
//                           x how much of the flare shows
//   ms_lensflare_texture    one of MillSaph's own textures (lens dirt, a prism glint, a
//                           rainbow ramp, an iris, a colour field, or one made from an
//                           image's statistics), generated before the rest (on the CPU)
//   ms_lensflare_finish     Brightness x Color, Hue Shift, Saturation, Blur Flare, then
//                           combined with the Source x Bg Brightness (Screen, Add or the flare
//                           alone), Tint Bg Whites, Affect Alpha
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first (y up).

#include "Halide.h"
#include "blur.h"
#include "glare_elements.h"
#include "glare_layout.h"
#include "hue.h"
#include "noise.h"
#include "shared.h"

using namespace Halide;

namespace {

Var x("x"), y("y"), c("c"), e("e");

Expr luma(Expr r, Expr g, Expr b) { return 0.3125f * r + 0.5f * g + 0.1875f * b; }

// A measured texture's noise cells per cycle of its half-power frequency, its contrast and
// skewness for the image's (what clipping and the floor at 0 take away), its colour noise's
// frequency (the image's colours vary over larger areas than its luma) and its specks'
// brightness over the profile (fitted on the presets' images: the texture measured as they are).
const float MEASURED_FREQUENCY = 1.0f;
const float MEASURED_CONTRAST = 1.3f;
const float MEASURED_SKEW = 1.0f;
const float MEASURED_CHROMA_FREQUENCY = 0.5f;
const float MEASURED_SPECK = 0.5f;
// A measured texture's shards: their length and width for the image's (the taper and the
// threshold the measure cuts them at), their glow's width (the light they leave around
// them, x their width)
const float SHARD_LENGTH = 1.35f;
const float SHARD_WIDTH = 1.3f;
const float SHARD_GLOW = 3.0f;
// (their light for the image's, as the elements show them: fitted on the streak photos'
// elements alone, mean colour 0.7 of the reference's at 1)
const float SHARD_BRIGHT = 1.35f;
// (a listed shard's width and light for those: fitted on the streak photos' elements alone,
// the shards where the images have them, energy 1.01 of the reference's)
const float LISTED_WIDTH = 0.85f;
const float LISTED_BRIGHT = 0.72f;
// The circles about the centre its detail is evened over, the points on each, and the arcs
// of each evened apart.
const int MEASURED_RINGS = 64;
const int MEASURED_ANGLES = 96;
const int MEASURED_SECTORS = 8;

} // namespace

class LensFlareOcclusion : public Generator<LensFlareOcclusion> {
  public:
    Input<Buffer<float, 3>> occluder{"occluder"}; // the part of the image the disc may cover
    Input<int> origin_x{"origin_x"}, origin_y{"origin_y"}; // that part's first pixel
    Input<int> width{"image_width"}, height{"image_height"}; // the whole image's size
    Input<int> from{"from"};     // 0: none, 1: luma, 2: alpha
    Input<int> invert{"invert"}; // its black areas occlude
    Input<float> centre_x{"centre_x"}, centre_y{"centre_y"}; // the disc's centre, y up
    Input<float> radius{"radius"};                           // its radius (pixels, >= 0.5)
    Input<int> reach{"reach"}; // the half side of the square of pixels it may cover
    Output<Buffer<float, 3>> visible{"visible"}; // (visible, shift x, shift y, 1)

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        // f: the occluder's mean (0..1, 0 off the image) over the disc, each pixel by how much
        // of it the disc covers (clamp(radius + 1/2 - its centre's distance, 0, 1)); visible
        // 1 - f^2. The hotspot's shift: to the centroid of the disc's visible part (1 - the
        // occluder), from its centre. Column sums first (one thread each on the GPU), then
        // their sum.
        Var i("i");
        Expr ix = cast<int>(floor(centre_x)) + i;
        RDom j(-reach, 2 * reach + 1, "j");
        Expr iy = cast<int>(floor(centre_y)) + j;
        Expr on = ix >= 0 && ix < width && iy >= 0 && iy < height;
        auto at = [&](int ch) {
            return occluder(clamp(ix - origin_x, 0, occluder.width() - 1),
                            clamp(iy - origin_y, 0, occluder.height() - 1), ch);
        };
        Expr a = select(from == 1, luma(at(0), at(1), at(2)), at(3));
        a = clamp(a, 0.0f, 1.0f);
        a = select(invert != 0, 1.0f - a, a);
        Expr dx = cast<float>(ix) + 0.5f - centre_x, dy = cast<float>(iy) + 0.5f - centre_y;
        Expr w = clamp(radius + 0.5f - sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
        Expr hidden = select(on, a * w, 0.0f), shown = w - hidden;
        Func column("column");
        column(i) = Tuple(0.0f, 0.0f, 0.0f, 0.0f);
        column(i) = Tuple(column(i)[0] + hidden, column(i)[1] + w, column(i)[2] + shown * dx,
                          column(i)[3] + shown * dy);
        RDom k(-reach, 2 * reach + 1, "k");
        Func total("total");
        total() = Tuple(0.0f, 0.0f, 0.0f, 0.0f);
        total() = Tuple(total()[0] + column(k)[0], total()[1] + column(k)[1],
                        total()[2] + column(k)[2], total()[3] + column(k)[3]);
        Expr f = total()[0] / max(total()[1], 1e-6f);
        Expr open = total()[1] - total()[0];
        Expr to = select(open > 1e-6f, 1.0f / max(open, 1e-6f), 0.0f);
        visible(x, y, c) = select(from == 0, select(c == 0 || c == 3, 1.0f, 0.0f),
                                  select(c == 0, clamp(1.0f - f * f, 0.0f, 1.0f), c == 1,
                                         total()[2] * to, c == 2, total()[3] * to, 1.0f));

        ms::interleaved(occluder);
        ms::interleaved(visible);
        visible.bound(x, 0, 1).bound(y, 0, 1).bound(c, 0, 4);
        column.compute_root();
        total.compute_root();
        if (gpu) {
            Var io("io"), ii("ii");
            column.gpu_tile(i, io, ii, 64);
            column.update(0).gpu_tile(i, io, ii, 64);
            total.gpu_single_thread();
            total.update(0).gpu_single_thread();
            visible.gpu_single_thread();
        } else {
            column.parallel(i, 64);
            column.update(0).parallel(i, 64);
        }
    }
};

class LensFlareDraw : public Generator<LensFlareDraw> {
  public:
    Input<Buffer<float, 2>> rows{"rows"}; // (field, element), glare_layout.h
    // The noisy elements' rows (GLARE_MAX_ELEMENTS at most): their noises, computed once for
    // every row whose GLARE_NOISE_SLOT names one
    Input<Buffer<float, 2>> noise_rows{"noise_rows"};
    // The rows drawn, in lists by how (glare_layout.h GLARE_DRAW_*), each in parts
    // (GLARE_PART_*), one after the other from row 0: how many in each part (GLARE_DRAW_LISTS x
    // GLARE_PARTS: parts_0, parts_1, ...)
    Input<int[GLARE_DRAW_LISTS * GLARE_PARTS]> parts{"parts"};
    Input<Buffer<float, 2>> texels{"texels"}; // the images' (glare_layout.h GLARE_TEXEL_ROW)
    // The reference's measured draws for the angular noises (lensflare_noise_layout.h's
    // MS_NOISE_WORDS words, src/effects/lensflare_noise_draws.c), one row
    Input<Buffer<uint32_t, 2>> noise_draws{"noise_draws"};
    Input<Buffer<float, 3>> visible{"visible"}; // ms_lensflare_occlusion's value
    // The rows in use (the lists, then the shadows' rows), and the samples of each one's
    // profile in the table
    Input<int> count{"count"}, samples{"samples"};
    // The most lines of the rays rows (GLARE_MAX_LINES at most, at least 1)
    Input<int> lines{"lines"};
    // The Atmosphere: 1 + amp x a noise (fbm of `octaves`, frequency `freq` per pixel,
    // `persistence`, at time `z`), at least 0
    Input<float> amp{"amp"}, freq{"freq"}, persistence{"persistence"}, z{"z"};
    Input<int> octaves{"octaves"};
    // Occlusion Scale Brightness and Widths, minus 1
    Input<float> occluded_bright{"occluded_bright"}, occluded_width{"occluded_width"};
    // Gamma (1 / its value) and Saturation on the images' texels
    Input<float> tex_gamma{"tex_gamma"}, tex_saturation{"tex_saturation"};
    Output<Buffer<float, 3>> flare{"flare"};

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        Func atmosphere("atmosphere");
        Expr n = ms_noise::fbm((cast<float>(x) + 0.5f) * freq, (cast<float>(y) + 0.5f) * freq, z,
                               octaves, persistence, 12, "octave");
        atmosphere(x, y) = max(1.0f + amp * n, 0.0f);
        ms_glare::Field field = [&](Expr i, Expr el) {
            return rows(clamp(i, 0, GLARE_FIELDS - 1), clamp(el, 0, rows.dim(1).extent() - 1));
        };
        Expr noise_slots = noise_rows.dim(1).extent(); // (at least 1)
        auto noise_field = [&](Expr i, Expr slot) {
            return noise_rows(clamp(i, 0, GLARE_FIELDS - 1),
                              clamp(slot, 0, noise_rows.dim(1).extent() - 1));
        };
        // Each row's stops_profile (ms_glare), sampled from radius 0 to where it ends, read
        // linearly between its samples (the stops' loops once a row, not at each pixel).
        Var k("sample");
        Func profile("profile");
        auto spacing = [&](Expr el) {
            return max(ms_glare::profile_end(field, el), 1.0f) / cast<float>(samples - 1);
        };
        profile(k, c, e) = ms_glare::stops_profile(field, cast<float>(k) * spacing(e), c, e);
        ms_glare::Profile lookup = [&](Expr r, Expr ch, Expr el) {
            el = clamp(el, 0, count - 1);
            ch = clamp(ch, 0, 2);
            Expr u = clamp(r / spacing(el), 0.0f, cast<float>(samples - 1));
            Expr i0 = clamp(cast<int>(floor(u)), 0, samples - 2), w = u - cast<float>(i0);
            return profile(i0, ch, el) * (1.0f - w) + profile(i0 + 1, ch, el) * w;
        };
        // Each row's rays' lines and frame's constants (ms_glare::ray_line, frame_constants:
        // what does not depend on the pixel), once a row, not at each pixel.
        Var line("line"), rk("rk");
        Func ray_table("ray_table"), frame_table("frame_table");
        ray_table(rk, line, e) = mux(rk, ms_glare::ray_line(field, line, e));
        frame_table(rk, e) = mux(rk, ms_glare::frame_constants(field, e));
        ms_glare::Tables tables;
        tables.lines = [&](int k, Expr j, Expr el) {
            return ray_table(k, clamp(j, 0, GLARE_MAX_LINES - 1), clamp(el, 0, count - 1));
        };
        tables.frame = [&](int k, Expr el) { return frame_table(k, clamp(el, 0, count - 1)); };
        tables.most_lines = clamp(lines, 1, GLARE_MAX_LINES);
        // Occlusion Scale Brightness and Widths: each element brighter and wider as the
        // flare is hidden (w = 2 x the hidden part, at most 1), as much as it responds to
        // the triggers.
        Expr hidden = min(2.0f * (1.0f - visible(0, 0, 0)), 1.0f);
        auto wider = [&](Expr el) {
            return max(1.0f + occluded_width * field(GLARE_WIDTH_RESPONSE, el) * hidden, 1e-3f);
        };
        Expr brighter = 1.0f + occluded_bright * field(GLARE_BRIGHT_RESPONSE, e) * hidden;
        // The offset of the pixel's centre from element e's (in its widened frame).
        Expr dx = (cast<float>(x) + 0.5f - field(GLARE_POS_X, e)) / wider(e);
        Expr dy = (cast<float>(y) + 0.5f - field(GLARE_POS_Y, e)) / wider(e);
        // Masked by its shadow (another row, glare_style.c add_shadow), if it has one.
        Expr shadow_row = cast<int>(field(GLARE_SHADOW_ROW, e)) - 1;
        Expr sx = cast<float>(x) + 0.5f - field(GLARE_POS_X, shadow_row);
        Expr sy = cast<float>(y) + 0.5f - field(GLARE_POS_Y, shadow_row);
        // (the three channels at once: what they share computed once, ms_glare::element_values;
        // any shadow (GLARE_DRAW_ANY), or bare stops (GLARE_DRAW_*BARE_SHADOWED))
        auto masks = [&](int part) {
            const std::vector<Expr> shadows = ms_glare::element_values(
                field, sx, sy, shadow_row, nullptr, nullptr, &lookup, nullptr, part, &tables);
            std::vector<Expr> mask;
            for (const Expr &value : shadows) {
                Expr shadow = clamp(value, 0.0f, 1.0f);
                shadow = select(field(GLARE_SHADOW_INVERT, e) != 0.0f, 1.0f - shadow, shadow);
                mask.push_back(1.0f - field(GLARE_SHADOW_OPACITY, e) * (1.0f - shadow));
            }
            return mask;
        };
        const std::vector<Expr> mask = masks(-1), bare_mask = masks(GLARE_PART_BARE_STOPS);
        Expr atmo = select(field(GLARE_ATMOSPHERE, e) != 0.0f, atmosphere(x, y), 1.0f);
        // The noises around each noisy element (glare_elements.h), one slot per noise row.
        ms_glare::PolarNoises pn;
        Func words("noise_words");
        {
            Var n("n");
            words(n) = noise_draws(clamp(n, 0, MS_NOISE_WORDS - 1), 0);
        }
        ms_glare::polar_noises(pn, noise_field, [&](Expr el) {
            return cast<int>(field(GLARE_NOISE_SLOT, el));
        }, true, words, noise_slots);
        const int ANGLES = ms_glare::NOISE_ANGLES;
        Var i = pn.i, which = pn.which;
        Func thresholded = pn.thresholded, noises = pn.noises;
        ms_glare::Angular angular = pn.angular;
        // The rays' streaks (glare_style.c ms_lens_streaks), one table per noise slot: across
        // each line, at t (the offset / the line's width) from -STREAK_REACH to STREAK_REACH,
        // max(1 + amp (STREAK_MEAN + STREAK_K n), 0), n MillSaph's fbm of t x FREQ
        // (STREAK_OCTAVES, persistence PERSIST); read linearly between the samples, 1 for
        // the rows without streaks.
        const int STREAK_SAMPLES = 1024, STREAK_OCTAVES = 5;
        const float STREAK_REACH = 1.05f, STREAK_MEAN = 0.0f, STREAK_K = 0.66f;
        Var si("si");
        Func streak_table("streak_table");
        {
            Expr t = -STREAK_REACH + cast<float>(si) * (2.0f * STREAK_REACH / (STREAK_SAMPLES - 1));
            Expr persist = noise_field(GLARE_STREAK_PERSIST, e);
            Expr rho = noise_field(GLARE_STREAK_FREQ, e), seed = noise_field(GLARE_STREAK_SEED, e);
            Expr n = 0.0f, amplitude = 1.0f;
            for (int k = 0; k < STREAK_OCTAVES; ++k) {
                n += amplitude * ms_noise::perlin3(t * rho * float(1 << k) + 3.7f + 17.3f * k,
                                                   0.37f + 5.1f * k, seed);
                amplitude *= persist;
            }
            streak_table(si, e) =
                max(1.0f + noise_field(GLARE_STREAK_AMP, e) * (STREAK_MEAN + STREAK_K * n), 0.0f);
        }
        ms_glare::Streaks streaks = [&](Expr t, Expr el) {
            Expr slot = clamp(cast<int>(field(GLARE_NOISE_SLOT, el)), 0, noise_slots - 1);
            Expr u = clamp((t + STREAK_REACH) * ((STREAK_SAMPLES - 1) / (2.0f * STREAK_REACH)),
                           0.0f, float(STREAK_SAMPLES - 1));
            Expr i0 = clamp(cast<int>(floor(u)), 0, STREAK_SAMPLES - 2), w = u - cast<float>(i0);
            Expr v = streak_table(i0, slot) * (1.0f - w) + streak_table(i0 + 1, slot) * w;
            return select(field(GLARE_STREAK_AMP, el) != 0.0f, v, 1.0f);
        };
        // The images' texels under Gamma g and Saturation s (as the elements' colours,
        // glare_style.c lit(), lensflare_style.c ms_lens_colour): each value v^(1 / g), then
        // max(l + (v - l) s, 0), l = (5 r + 8 g + 3 b) / 16 (a texel's 3 floats in a row of
        // the buffer, or across two); once, before the elements.
        Var tu_("tu"), tv_("tv");
        Func lit_texels("lit_texels");
        {
            Expr i = tv_ * GLARE_TEXEL_ROW + tu_, ch = i % 3, base = i - ch;
            auto raised = [&](Expr at) {
                Expr t = texels(clamp(at % GLARE_TEXEL_ROW, 0, GLARE_TEXEL_ROW - 1),
                                clamp(at / GLARE_TEXEL_ROW, 0, texels.dim(1).extent() - 1));
                return select(tex_gamma == 1.0f, t, pow(max(t, 0.0f), tex_gamma));
            };
            Expr r = raised(base), g = raised(base + 1), b = raised(base + 2);
            Expr v = select(ch == 0, r, ch == 1, g, b);
            Expr l = (5.0f * r + 8.0f * g + 3.0f * b) * (1.0f / 16.0f);
            lit_texels(tu_, tv_) =
                select(tex_saturation == 1.0f, v, max(l + (v - l) * tex_saturation, 0.0f));
        }
        // The element's image (if any) at the pixel: bilinear between its texels, 0 off it.
        Expr tx = cast<float>(x) + 0.5f - field(GLARE_TEX_X, e);
        Expr ty = cast<float>(y) + 0.5f - field(GLARE_TEX_Y, e);
        Expr tw = field(GLARE_TEX_W, e), th = field(GLARE_TEX_H, e);
        Expr tu = field(GLARE_TEX_M00, e) * tx + field(GLARE_TEX_M01, e) * ty + 0.5f * tw;
        Expr tv = field(GLARE_TEX_M10, e) * tx + field(GLARE_TEX_M11, e) * ty + 0.5f * th;
        Expr u0 = floor(tu), v0 = floor(tv), fu = tu - u0, fv = tv - v0;
        Expr iw = cast<int>(tw), ih = cast<int>(th), start = cast<int>(field(GLARE_TEX_START, e));
        auto texel = [&](Expr du, Expr dv, int ch) {
            Expr i = cast<int>(u0) + du, j = cast<int>(v0) + dv;
            Expr on = i >= 0 && i < iw && j >= 0 && j < ih;
            Expr at = start + (clamp(j, 0, max(ih - 1, 0)) * iw + clamp(i, 0, max(iw - 1, 0))) * 3 +
                      ch;
            Expr value = lit_texels(clamp(at % GLARE_TEXEL_ROW, 0, GLARE_TEXEL_ROW - 1),
                                    clamp(at / GLARE_TEXEL_ROW, 0, texels.dim(1).extent() - 1));
            return select(on, value, 0.0f);
        };
        auto image = [&](int ch) {
            Expr sampled = (texel(0, 0, ch) * (1.0f - fu) + texel(1, 0, ch) * fu) * (1.0f - fv) +
                           (texel(0, 1, ch) * (1.0f - fu) + texel(1, 1, ch) * fu) * fv;
            return select(field(GLARE_TEX, e) != 0.0f, sampled, 1.0f);
        };
        // noise_amp's texture (glare_style.c): MillSaph's fbm
        auto octaves = [&](Expr u, Expr v, Expr w, Expr persistence, int count) {
            Expr total = 0.0f, amplitude = 1.0f;
            for (int k = 0; k < count; ++k) {
                total += amplitude * ms_noise::perlin3(u * float(1 << k) + 17.3f * k,
                                                       v * float(1 << k) + 5.1f * k, w);
                amplitude *= persistence;
            }
            return total;
        };
        // (each computed only for the elements with it: a sum of one term where asked, else 1)
        RDom tn_on(0, 1, "tn_on");
        tn_on.where(field(GLARE_TN_AMP, e) != 0.0f);
        Expr tn = octaves(dx * field(GLARE_TN_FX, e) + field(GLARE_TN_U, e), dy * field(GLARE_TN_FY, e),
                          field(GLARE_TN_Z, e), field(GLARE_TN_PERSIST, e), 6);
        Expr texture_noise =
            1.0f + sum(max(1.0f + field(GLARE_TN_AMP, e) * tn, 0.0f) - 1.0f + 0.0f * tn_on);
        // Part `part` (GLARE_PART_*) of list `l` (GLARE_DRAW_*): its value alone
        // (ms_glare::element_values), plain or special (the noises, the image, the texture
        // noise, the streaks), masked by bare stops' shadow or by none; GLARE_DRAW_ANY: any row
        // (special: the same values without the noises, the image... a row leaves out; masked by
        // any shadow, if it has one).
        auto part_value = [&](int l, int part) {
            const bool any = l == GLARE_DRAW_ANY;
            const bool special =
                any || l == GLARE_DRAW_SPECIAL || l == GLARE_DRAW_SPECIAL_BARE_SHADOWED;
            const bool bare_shadowed =
                l == GLARE_DRAW_BARE_SHADOWED || l == GLARE_DRAW_SPECIAL_BARE_SHADOWED;
            const std::vector<Expr> values =
                special ? ms_glare::element_values(field, dx, dy, e, &angular, image, &lookup,
                                                   &streaks, part, &tables)
                        : ms_glare::element_values(field, dx, dy, e, nullptr, nullptr, &lookup,
                                                   nullptr, part, &tables);
            std::vector<Expr> lit;
            for (size_t ch = 0; ch < values.size(); ++ch) {
                Expr v = values[ch] * atmo * brighter;
                if (special)
                    v = v * texture_noise;
                lit.push_back(any             ? select(shadow_row >= 0, v * mask[ch], v)
                              : bare_shadowed ? v * bare_mask[ch]
                                              : v);
            }
            return Tuple(lit);
        };
        // The sum of the elements, each where it reaches (none of size 0, no shadow's row), list
        // by list (glare_layout.h GLARE_DRAW_*), part by part (GLARE_PART_*): each part's
        // elements with its work alone.
        Func sum_of("sum_of");
        // Each part's rows, where they reach.
        // (each row's centre and reach in a table, once a row, not at each pixel: REACH_*)
        enum { REACH_X, REACH_Y, REACH_ANY, REACH_BARE, REACH_FIELDS };
        Func reach_table("reach_table");
        reach_table(rk, e) =
            mux(rk, {field(GLARE_POS_X, e), field(GLARE_POS_Y, e),
                     ms_glare::element_reach(field, e) * max(wider(e), 1.0f),
                     ms_glare::bare_reach(field, e) * max(wider(e), 1.0f)});
        auto list = [&](Expr first, Expr size, int part, const std::string &name) {
            RDom r(first, size, name);
            auto at = [&](int k) { return reach_table(k, clamp(r, 0, count - 1)); };
            Expr ex = cast<float>(x) + 0.5f - at(REACH_X);
            Expr ey = cast<float>(y) + 0.5f - at(REACH_Y);
            const ms_glare::Part drawn = ms_glare::part_of(part);
            Expr reach = at(drawn.bare && drawn.kind == GLARE_STOPS ? REACH_BARE : REACH_ANY);
            r.where(ex * ex + ey * ey <= reach * reach);
            return r;
        };
        // (the three channels: a Tuple; GLARE_DRAW_ANY's rows apart, in a kernel of their own
        // on the GPU: its code, the largest, would take registers from the others')
        Func sum_any("sum_any");
        sum_of(x, y) = Tuple(0.0f, 0.0f, 0.0f);
        sum_any(x, y) = Tuple(0.0f, 0.0f, 0.0f);
        Expr first = 0;
        for (int l = 0; l < GLARE_DRAW_LISTS; ++l)
            for (int part = 0; part < GLARE_PARTS; ++part) {
                const std::string name = "part_" + std::to_string(l) + "_" + std::to_string(part);
                Expr size = parts[l * GLARE_PARTS + part];
                if (!glare_part_drawn(l, part)) { // (none: ms_lensflare.c row_part)
                    first += size;
                    continue;
                }
                const int drawn = l == GLARE_DRAW_ANY ? -1 : part; // (-1: any row)
                RDom r = list(first, size, drawn, name);
                Func f(name + "_value");
                f(x, y, e) = part_value(l, drawn);
                Func &into = l == GLARE_DRAW_ANY ? sum_any : sum_of;
                into(x, y) = Tuple(into(x, y)[0] + f(x, y, r)[0], into(x, y)[1] + f(x, y, r)[1],
                                   into(x, y)[2] + f(x, y, r)[2]);
                first += size;
            }
        Expr summed =
            mux(c, {sum_of(x, y)[0] + sum_any(x, y)[0], sum_of(x, y)[1] + sum_any(x, y)[1],
                    sum_of(x, y)[2] + sum_any(x, y)[2], sum_of(x, y)[2] + sum_any(x, y)[2]});
        flare(x, y, c) = select(c < 3, summed * visible(0, 0, 0), 0.0f);

        texels.dim(0).set_bounds(0, GLARE_TEXEL_ROW);
        noise_draws.dim(0).set_bounds(0, MS_NOISE_WORDS).dim(1).set_bounds(0, 1);
        rows.dim(0).set_bounds(0, GLARE_FIELDS);
        rows.dim(1).set_min(0); // (the rows in use: `count`, at least 1)
        noise_rows.dim(0).set_bounds(0, GLARE_FIELDS);
        noise_rows.dim(1).set_min(0); // (the noise slots in use, at least 1)
        ms::interleaved(visible);
        ms::interleaved(flare);
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        flare.bound(c, 0, 4).reorder(c, x, y);
        sum_of.compute_at(flare, gpu ? xi : x);
        if (gpu) {
            sum_any.compute_root().gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            sum_any.update().gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
        } else {
            sum_any.compute_at(flare, x);
        }
        // (on the GPU, once for both kernels of the sums)
        if (gpu)
            atmosphere.compute_root().gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
        else
            atmosphere.compute_at(flare, x);
        // (the noises of every row: none but the noisy ones cost anything, their octaves
        // and taps empty)
        profile.compute_root().bound(c, 0, 3).reorder(k, c, e);
        ray_table.compute_root()
            .bound(rk, 0, ms_glare::RAY_FIELDS)
            .bound(line, 0, GLARE_MAX_LINES)
            .reorder(rk, line, e)
            .unroll(rk);
        frame_table.compute_root().bound(rk, 0, ms_glare::FRAME_FIELDS).unroll(rk);
        reach_table.compute_root().bound(rk, 0, REACH_FIELDS).unroll(rk);
        noises.compute_root().bound(i, 0, ANGLES).bound(e, 0, noise_slots).bound(which, 0, 2);
        thresholded.compute_root().bound(i, 0, ANGLES).bound(e, 0, noise_slots);
        // (computed before the running sums: their loop, one place at a time, reads it)
        pn.map.compute_root().bound(i, 0, ANGLES).bound(e, 0, noise_slots);
        pn.sums.compute_root().bound(i, 0, ANGLES + 1).bound(e, 0, noise_slots);
        pn.boxed.compute_root().bound(i, 0, ANGLES).bound(e, 0, noise_slots);
        pn.sums2.compute_root().bound(i, 0, ANGLES + 1).bound(e, 0, noise_slots);
        streak_table.compute_root().bound(si, 0, STREAK_SAMPLES).bound(e, 0, noise_slots);
        lit_texels.compute_root();
        if (gpu) {
            Var io("io"), ii("ii");
            Var to("to"), ti("ti"), tvo("tvo"), tvi("tvi");
            lit_texels.gpu_tile(tu_, tv_, to, tvo, ti, tvi, 64, 4);
            // (one launch for every row, channel, slot: blocks across them too)
            noises.gpu_tile(i, io, ii, 64).gpu_blocks(e, which);
            Var ko("ko"), ki("ki");
            profile.gpu_tile(k, ko, ki, 128).gpu_blocks(c, e);
            Var lo("lo"), li("li");
            ray_table.gpu_tile(line, lo, li, GLARE_MAX_LINES).gpu_blocks(e);
            Var fo("fo"), fi("fi");
            frame_table.gpu_tile(e, fo, fi, 64, TailStrategy::GuardWithIf);
            reach_table.gpu_tile(e, fo, fi, 64, TailStrategy::GuardWithIf);
            thresholded.gpu_tile(i, io, ii, 64).gpu_blocks(e);
            pn.map.gpu_tile(i, io, ii, 64).gpu_blocks(e);
            // (the running sums: a thread per noise slot)
            Var eo("eo"), ei("ei");
            pn.sums.gpu_tile(i, io, ii, 64).gpu_blocks(e);
            pn.sums.update()
                .split(e, eo, ei, 32, TailStrategy::GuardWithIf)
                .gpu_blocks(eo)
                .gpu_threads(ei)
                .unroll(RVar("noise_place$x"), 16);
            pn.boxed.gpu_tile(i, io, ii, 64).gpu_blocks(e);
            pn.sums2.gpu_tile(i, io, ii, 64).gpu_blocks(e);
            pn.sums2.update()
                .split(e, eo, ei, 32, TailStrategy::GuardWithIf)
                .gpu_blocks(eo)
                .gpu_threads(ei)
                .unroll(RVar("noise_place2$x"), 16);
            Var so("so"), sj("sj");
            streak_table.gpu_tile(si, so, sj, 64).gpu_blocks(e);
        } else {
            lit_texels.parallel(tv_).vectorize(tu_, 8);
            noises.parallel(e).vectorize(i, 8);
            profile.parallel(e).vectorize(k, 8);
            ray_table.parallel(e).vectorize(line, 8);
            frame_table.vectorize(e, 8);
            reach_table.vectorize(e, 8);
            thresholded.parallel(e).vectorize(i, 8);
            pn.map.parallel(e).vectorize(i, 8);
            pn.sums.vectorize(i, 8);
            pn.sums.update().parallel(e);
            pn.boxed.parallel(e).vectorize(i, 8);
            pn.sums2.vectorize(i, 8);
            pn.sums2.update().parallel(e);
            streak_table.parallel(e).vectorize(si, 8);
        }
        if (gpu)
            flare.unroll(c).gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
        else
            flare.unroll(c).parallel(y);
    }
};

class LensFlareGlow : public Generator<LensFlareGlow> {
  public:
    Input<Buffer<float, 3>> flare{"flare"};
    Input<Buffer<float, 3>> occluder{"occluder"};
    Input<int> from{"from"};     // 1: luma, 2: alpha
    Input<int> invert{"invert"};
    Input<Buffer<float, 3>> visible{"visible"}; // ms_lensflare_occlusion's value
    Input<float> hotspot_x{"hotspot_x"}, hotspot_y{"hotspot_y"}; // pixels, y up
    Input<float> reach{"reach"}; // the weight around the hotspot: (1 - d / reach)^2 (0: 1)
    Input<int> blur{"blur"};     // the glow's blur (Glow Width): whole pixels of the 3-box
    Input<float> blur_frac{"blur_frac"}; // blur's total radius, fraction
    Input<float> frame_edge{"frame_edge"}; // the frame's top and right edges' weight
    Input<float> gain_r{"gain_r"}, gain_g{"gain_g"}, gain_b{"gain_b"}; // Diffraction Glow x Color
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        // The occluder (0..1); its edges: the gradient's length (central differences, the
        // image's edges repeated), plus frame_edge x the occluder along the frame's top row
        // and right column (the frame's edge counts there, not below nor left of it); weighted
        // by their distance to the hotspot; blurred (mirrored at the image's edges).
        Func occ("occ"), edges("edges");
        Expr a = select(from == 1, luma(occluder(x, y, 0), occluder(x, y, 1), occluder(x, y, 2)),
                        occluder(x, y, 3));
        a = clamp(a, 0.0f, 1.0f);
        occ(x, y) = select(invert != 0, 1.0f - a, a);
        const Expr w = occluder.width(), h = occluder.height();
        Func clamped = BoundaryConditions::repeat_edge(occ, {{0, w}, {0, h}});
        Expr gx = 0.5f * (clamped(x + 1, y) - clamped(x - 1, y));
        Expr gy = 0.5f * (clamped(x, y + 1) - clamped(x, y - 1));
        Expr border = select(x == w - 1, frame_edge, 0.0f) + select(y == h - 1, frame_edge, 0.0f);
        Expr ex = cast<float>(x) + 0.5f - hotspot_x, ey = cast<float>(y) + 0.5f - hotspot_y;
        Expr d = max(1.0f - sqrt(ex * ex + ey * ey) / max(reach, 1e-6f), 0.0f);
        Expr near = select(reach > 0.0f, d * d, 1.0f);
        edges(x, y, c) = (sqrt(gx * gx + gy * gy) + border * clamped(x, y)) * near;
        std::vector<ms_blur::Box> boxes;
        Func glow =
            ms_blur::blur3_subpixel(edges, blur, blur_frac, Expr(0), w, h, gpu, "gblur", boxes);
        Expr gain = select(c == 0, gain_r, c == 1, gain_g, gain_b) * visible(0, 0, 0);
        output(x, y, c) = flare(x, y, c) + select(c < 3, glow(x, y, 0) * gain, 0.0f);

        ms::interleaved(flare);
        ms::interleaved(occluder);
        ms::interleaved(visible);
        ms::interleaved(output);
        ms_blur::schedule(boxes, gpu, 1);
        edges.bound(c, 0, 1);
        ms::schedule_float4(edges.compute_root(), gpu, 32, 8, 1);
        ms::schedule_float4(output, gpu, 32, 8);
    }
};

class LensFlareTexture : public Generator<LensFlareTexture> {
  public:
    Input<int> kind{"kind"}; // glare_layout.h GLARE_TEXTURE_*
    Input<float> seed{"seed"}, amount{"amount"}, scale{"scale"}, detail{"detail"};
    Input<int> sides{"sides"};
    Input<float> edge_x{"edge_x"}, edge_y{"edge_y"}; // FIELD: its fade to the edges
    Input<Buffer<float, 2>> stats{"stats"}; // MEASURED: GLARE_STATS floats (glare_layout.h)
    Output<Buffer<float, 3>> texture{"texture"}; // RGB, row 0 at the top

    void generate() {
        using ms_noise::hash3;
        using ms_noise::perlin3;
        const float PI = ms_glare::PI;
        // (u, v): -1..1 across the texture, v up; r, a: polar
        Expr w = cast<float>(texture.dim(0).extent()), h = cast<float>(texture.dim(1).extent());
        Expr u = (cast<float>(x) + 0.5f) / w * 2.0f - 1.0f;
        Expr v = 1.0f - (cast<float>(y) + 0.5f) / h * 2.0f;
        Expr r = sqrt(u * u + v * v), a = atan2(v, u);
        Expr s = floor(seed * 1000.0f); // the seed's lattice offset
        auto random = [&](Expr i, Expr j, int k) { // 0..1 from the cell (i, j)
            return cast<float>(hash3(i + cast<int>(s), j, k) & ms_noise::u32(0xffffff)) /
                   16777216.0f;
        };
        auto spectrum = [&](Expr t, int ch) { // a rainbow: red 0, green 1/3, blue 2/3
            Expr c6 = t * 6.0f;
            Expr value = ch == 0 ? abs(c6 - 3.0f) - 1.0f
                         : ch == 1 ? 2.0f - abs(c6 - 2.0f)
                                   : 2.0f - abs(c6 - 4.0f);
            return clamp(value, 0.0f, 1.0f);
        };
        auto smooth = [&](Expr t) {
            t = clamp(t, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };

        // DIRT: two layers of specks, one in each cell of a grid (amount: how many cells
        // have one), each a soft disc brighter at its rim; smudges of noise (detail).
        auto specks = [&](float cells, int layer) {
            Expr n = cells * scale;
            Expr gx = (u * 0.5f + 0.5f) * n, gy = (v * 0.5f + 0.5f) * n;
            Expr ci = cast<int>(floor(gx)), cj = cast<int>(floor(gy));
            Expr total = 0.0f;
            for (int dj = -1; dj <= 1; ++dj)
                for (int di = -1; di <= 1; ++di) {
                    Expr i = ci + di, j = cj + dj;
                    Expr there = random(i, j, 10 * layer) < amount;
                    Expr px = cast<float>(i) + random(i, j, 10 * layer + 1);
                    Expr py = cast<float>(j) + random(i, j, 10 * layer + 2);
                    Expr radius = 0.15f + 0.35f * random(i, j, 10 * layer + 3);
                    Expr bright = 0.15f + 0.5f * random(i, j, 10 * layer + 4);
                    Expr d = sqrt((gx - px) * (gx - px) + (gy - py) * (gy - py)) / radius;
                    Expr disc = (1.0f - smooth((d - 0.7f) / 0.3f)) * (0.55f + 0.45f * d * d);
                    total += select(there, bright * disc, 0.0f);
                }
            return total;
        };
        Expr smudge = smooth((ms_noise::fbm(u * 2.0f * scale + 3.1f, v * 2.0f * scale + 7.3f,
                                            s * 0.01f, 5, 0.55f, 5, "smudge") +
                              0.1f) *
                             1.5f) *
                      0.2f * detail;
        Expr dirt = min(specks(7.0f, 1) * 0.8f + specks(17.0f, 2) * 0.5f + smudge, 1.0f);

        // GLINT: a streak along u (amount: its length), thin across (detail: its width),
        // coloured by a rainbow along it, a fainter copy beside it.
        auto streak = [&](Expr shift, Expr strength, int ch) {
            Expr len = 0.3f + 0.7f * clamp(amount, 0.0f, 1.0f);
            Expr width = 0.012f + 0.08f * clamp(detail, 0.0f, 1.0f);
            Expr vv = v - shift;
            Expr along = 1.0f - smooth(abs(u) / len);
            Expr across = exp(-(vv * vv) / (2.0f * width * width * (1.0f + 2.0f * u * u)));
            Expr t = clamp(0.5f + 0.5f * u / len, 0.0f, 1.0f) * 0.85f;
            return strength * along * across * (0.15f + 0.85f * spectrum(t, ch));
        };
        auto glint = [&](int ch) {
            Expr offset = 0.15f + 0.3f * random(0, 0, 20);
            return clamp(streak(0.0f, 1.0f, ch) + streak(offset, 0.35f, ch), 0.0f, 1.0f);
        };

        // RAMP: a rainbow over the radius (sides 0) or across u (sides 1); amount: the share
        // of the rainbow, detail: a fade towards the outer end.
        auto ramp = [&](int ch) {
            Expr t = select(sides == 1, u * 0.5f + 0.5f, r);
            Expr fade = select(sides == 1, 1.0f,
                               (1.0f - detail * smooth((r - 0.6f) / 0.4f)) *
                                   (1.0f - smooth((r - 0.92f) / 0.08f)));
            Expr hue = t * clamp(amount, 0.05f, 1.0f) * 0.85f;
            return spectrum(hue, ch) * fade;
        };

        // IRIS: a polygon of `sides` blades (detail: its corners' roundness), filled with fine
        // radial streaks (amount: their strength) and faint ripples, a brighter rim.
        Expr n_sides = cast<float>(max(sides, 3));
        Expr seg = 2.0f * PI / n_sides;
        Expr phase = a + PI / 2.0f;
        Expr phi = phase - seg * floor(phase / seg) - seg / 2.0f;
        Expr edge = cos(PI / n_sides) / cos(phi);
        edge = edge + (1.0f - edge) * clamp(detail, 0.0f, 1.0f);
        Expr t = r / (0.95f * edge);
        Expr rho = 40.0f * scale;
        Expr rays = 0.5f + 0.5f * clamp(perlin3(cos(a) * rho + 5.0f, sin(a) * rho + 2.0f, s * 0.01f) / 0.3f,
                                        -1.0f, 1.0f);
        Expr ripples = 0.92f + 0.08f * cos(t * 2.0f * PI * 9.0f + s);
        Expr rim = 1.0f + 0.35f * smooth((t - 0.8f) / 0.2f);
        rays = 1.0f + (rays - 1.0f) * smooth(t / 0.35f); // (none at the centre: no moire)
        Expr iris = 0.75f * (1.0f - amount * (1.0f - rays)) * ripples * rim *
                    (1.0f - smooth((t - 0.97f) / 0.03f));

        // FIELD: a plain colour, faded to 0 over edge_x, edge_y of the half side at the edges
        auto fade_to = [&](Expr t, Expr edge) {
            return select(edge > 0.0f, smooth(clamp((1.0f - abs(t)) / max(edge, 1e-4f), 0.0f, 1.0f)), 1.0f);
        };
        Expr field_window = fade_to(u, edge_x) * fade_to(v, edge_y);
        // (or, with its brightness across x and y: x the image's ratio there along x, along y,
        // linear between the bands' centres, held past the outer ones; the reference's field the
        // same colour everywhere, only its brightness varying: Hide And Seek's frame-wide
        // gradient, blue at its sides and dark purple in its middle, drawn as its brightness)
        auto field_band = [&](int at, Expr t) {
            Expr p =
                clamp((t + 1.0f) * 0.5f * GLARE_FIELD_BINS - 0.5f, 0.0f, GLARE_FIELD_BINS - 1.0f);
            Expr k = min(cast<int>(floor(p)), GLARE_FIELD_BINS - 2), f = p - cast<float>(k);
            Expr a = stats(clamp(at + k, 0, GLARE_STATS - 1), 0);
            Expr b = stats(clamp(at + k + 1, 0, GLARE_STATS - 1), 0);
            return a + (b - a) * f;
        };
        Expr field_shade =
            select(stats(GLARE_FIELD_PROFILED, 0) != 0.0f,
                   field_band(GLARE_FIELD_X, u) * field_band(GLARE_FIELD_Y, v), field_window);

        // MEASURED: an image's statistics. Each channel its profile over an elliptical radius
        // around its own centre; x a detail of the image's spectrum (octaves of noise from its
        // half-power frequency, the persistence of its slope), streaks (the noise stretched
        // along their angle), contrast, skewness (lognormal) and colour noise; specks added.
        auto st = [&](int i) { return stats(i, 0); };
        auto st_at = [&](Expr i) { return stats(clamp(i, 0, GLARE_STATS - 1), 0); };
        // q: the centre 0, y up, 1 = half the shorter side
        Expr half = min(w, h) * 0.5f;
        Expr qx = (cast<float>(x) + 0.5f - w * 0.5f) / half;
        Expr qy = (h * 0.5f - cast<float>(y) - 0.5f) / half;
        Expr elong = clamp(st(GLARE_STATS_ELONGATION), 1.0f, 8.0f);
        Expr ea = st(GLARE_STATS_ANGLE);
        // channel ch's profile at (px, py)
        auto profile_at = [&](Expr px, Expr py, Expr ch) {
            Expr cdx = px - st_at(GLARE_STATS_CENTRES + 2 * ch);
            Expr cdy = py - st_at(GLARE_STATS_CENTRES + 2 * ch + 1);
            Expr along = cdx * cos(ea) + cdy * sin(ea), across = -cdx * sin(ea) + cdy * cos(ea);
            Expr radius = sqrt(along * along / elong + across * across * elong);
            Expr bin = clamp(radius * (GLARE_PROFILE_BINS / GLARE_PROFILE_REACH) - 0.5f, 0.0f,
                             float(GLARE_PROFILE_BINS - 1));
            Expr b0 = clamp(cast<int>(floor(bin)), 0, GLARE_PROFILE_BINS - 2);
            Expr bf = bin - cast<float>(b0);
            Expr first = GLARE_STATS_PROFILE + ch * GLARE_PROFILE_BINS + b0;
            return st_at(first) * (1.0f - bf) + st_at(first + 1) * bf;
        };
        Expr profile = profile_at(qx, qy, c);
        // the detail's noise: f0 cells a unit of q, stretched k along the streaks (area kept)
        Expr aniso = clamp(st(GLARE_STATS_ANISOTROPY), 0.0f, 0.95f);
        Expr k = min(sqrt((1.0f + aniso) / (1.0f - aniso)), 6.0f);
        Expr sa = st(GLARE_STATS_STREAKS);
        Expr f0 = clamp(st(GLARE_STATS_FREQUENCY) * MEASURED_FREQUENCY, 0.25f, 64.0f);
        // 2D power per frequency f^(2 log2 p - 2): p from the slope
        Expr persistence = clamp(pow(2.0f, (st(GLARE_STATS_SLOPE) + 2.0f) * 0.5f), 0.15f, 0.7f);
        // octaves up to a cycle per 4 texels at most (finer: aliased into grain where the
        // texture is drawn small)
        Expr octaves =
            clamp(cast<int>(floor(log(half / (4.0f * f0)) / float(std::log(2.0)))) + 1, 1, 6);
        Expr norm = 0.28f * sqrt((1.0f - pow(persistence, 2.0f * cast<float>(octaves))) /
                                 (1.0f - persistence * persistence)); // the fbm's sd
        Expr skew = clamp(st(GLARE_STATS_SKEW) * MEASURED_SKEW, -2.0f, 2.0f);
        Expr contrast = MEASURED_CONTRAST * st(GLARE_STATS_CONTRAST);
        // the detail (lognormal of the noise, x a colour noise) at (px, py) in q, channel ch
        auto detail_at = [&](Expr px, Expr py, Expr ch, const std::string &name) {
            Expr nx = (px * cos(sa) + py * sin(sa)) * f0 / sqrt(k) + s * 0.1237f;
            Expr ny = (-px * sin(sa) + py * cos(sa)) * f0 * sqrt(k) - s * 0.0731f;
            Expr z = ms_noise::fbm(nx, ny, s * 0.01f, octaves, persistence, 6, name) / norm;
            Expr lognormal = (exp(skew * z - 0.5f * skew * skew) - 1.0f) /
                             sqrt(max(exp(skew * skew) - 1.0f, 1e-8f));
            Expr shaped = select(abs(skew) < 0.02f, z, lognormal);
            Expr zc = ms_noise::fbm(nx * MEASURED_CHROMA_FREQUENCY + 11.0f * cast<float>(ch + 1),
                                    ny * MEASURED_CHROMA_FREQUENCY, s * 0.01f + 3.0f,
                                    min(octaves, 3), persistence, 3, name + "_chroma") /
                      norm;
            return max(1.0f + contrast * shaped, 0.0f) *
                   max(1.0f + st(GLARE_STATS_CHROMA) * zc, 0.0f);
        };
        // its mean over each arc of MEASURED_SECTORS around each circle about the centre
        // (MEASURED_RINGS radii, MEASURED_ANGLES points a turn), weighted by the profile there,
        // divided out (read between the arcs' middles): whatever the noise's lumps, every arc
        // about the centre (what an element shows: a disc, a ring, a sector of it, at any
        // image_scale_size) as bright as the profile makes it
        Expr reach = sqrt(w * w + h * h) * 0.5f / half;
        Var ring_i("ring_i"), ring_a("ring_a"), sector("sector");
        Func on_ring("on_ring"), weight("weight"), ring("ring");
        {
            Expr rr = (cast<float>(ring_i) + 0.5f) * reach / float(MEASURED_RINGS);
            Expr angle = (cast<float>(ring_a) + 0.5f) * (2.0f * PI / float(MEASURED_ANGLES));
            Expr px = rr * cos(angle), py = rr * sin(angle);
            Expr p = profile_at(px, py, c) + 1e-4f;
            on_ring(ring_i, ring_a, c) = Tuple(p * detail_at(px, py, c, "ring_noise"), p);
            const int per = MEASURED_ANGLES / MEASURED_SECTORS;
            RDom arc(0, per, "arc");
            Expr at = sector * per + arc;
            weight(ring_i, sector, c) = Tuple(0.0f, 0.0f);
            weight(ring_i, sector, c) =
                Tuple(weight(ring_i, sector, c)[0] + on_ring(ring_i, at, c)[0],
                      weight(ring_i, sector, c)[1] + on_ring(ring_i, at, c)[1]);
            ring(ring_i, sector, c) = weight(ring_i, sector, c)[0] / weight(ring_i, sector, c)[1];
        }
        Expr rt = clamp(sqrt(qx * qx + qy * qy) / reach * float(MEASURED_RINGS) - 0.5f, 0.0f,
                        float(MEASURED_RINGS - 1));
        Expr r0 = clamp(cast<int>(floor(rt)), 0, MEASURED_RINGS - 2);
        Expr rf = rt - cast<float>(r0);
        // (the sectors' middles at (j + 0.5) turns / MEASURED_SECTORS, from +x, around)
        Expr turns = atan2(qy, qx) / (2.0f * PI);
        Expr st_f = (turns - floor(turns)) * float(MEASURED_SECTORS) - 0.5f;
        Expr s0f = floor(st_f);
        Expr sf = st_f - s0f;
        Expr s0 = cast<int>(s0f), s1 = s0 + 1;
        s0 = select(s0 < 0, s0 + MEASURED_SECTORS, s0);
        s1 = select(s1 >= MEASURED_SECTORS, s1 - MEASURED_SECTORS, s1);
        s0 = clamp(s0, 0, MEASURED_SECTORS - 1);
        s1 = clamp(s1, 0, MEASURED_SECTORS - 1);
        auto at_ring = [&](Expr i) {
            return ring(i, s0, c) * (1.0f - sf) + ring(i, s1, c) * sf;
        };
        Expr ring_mean = at_ring(r0) * (1.0f - rf) + at_ring(r0 + 1) * rf;
        Expr variation = detail_at(qx, qy, c, "pixel_noise") / max(ring_mean, 0.05f);
        // specks: one at random in some cells of a grid (half of them lit on average at the
        // density asked), a gaussian of their size, brighter than the profile there
        Expr density = max(st(GLARE_STATS_SPECKS), 0.0f);
        Expr cell = clamp(sqrt(0.5f / max(density, 1e-6f)), 4.0f / half, 4.0f);
        Expr size = clamp(st(GLARE_STATS_SPECK_SIZE), 0.7f / half, cell * 0.3f);
        Expr gx = qx / cell, gy = qy / cell;
        Expr gi = cast<int>(floor(gx)), gj = cast<int>(floor(gy));
        Expr speck = 0.0f;
        for (int dj = -1; dj <= 1; ++dj)
            for (int di = -1; di <= 1; ++di) {
                Expr i = gi + di, j = gj + dj;
                Expr px = cast<float>(i) + random(i, j, 50), py = cast<float>(j) + random(i, j, 51);
                Expr dd = ((gx - px) * (gx - px) + (gy - py) * (gy - py)) * cell * cell;
                Expr lit = random(i, j, 52) < 0.5f;
                speck += select(lit, (0.4f + 0.6f * random(i, j, 53)) *
                                         exp(-dd / (2.0f * size * size)), 0.0f);
            }
        speck = select(density > 0.0f, speck, 0.0f);
        // shards (a streak photo's thin sharp pieces): each where the image has it (its place,
        // turn, length, width and peak, when listed; otherwise at a random place and turn drawn
        // from their statistics), sharp across (a super-gaussian of their sharpness), tapered
        // along, each channel moved across and along as measured (the colour fringes), in a
        // soft glow of the light they leave (instead of the profile, which would smear it
        // along the whole image)
        auto sh = [&](int i) { return st(GLARE_STATS_SHARDS + i); };
        Expr shards_n = cast<int>(sh(0));
        Expr listed_n = cast<int>(st(GLARE_STATS_LISTED));
        Expr shard = 0.0f;
        for (int i = 0; i < GLARE_MAX_SHARDS; ++i) {
            auto u = [&](int k) { return random(i, 977, 60 + k); };
            auto spread = [&](int k) { return (u(k) * 2.0f - 1.0f) * 1.7320508f; }; // sd 1
            // (a listed shard: where the image has it)
            auto li = [&](int k) {
                return st(GLARE_STATS_SHARD_LIST + i * GLARE_LISTED_FIELDS + k);
            };
            Expr listed = i < listed_n;
            Expr turn = select(listed, li(GLARE_LISTED_ANGLE),
                               sh(GLARE_SHARD_ANGLE) + sh(GLARE_SHARD_ANGLE + 1) * spread(0)) *
                        (PI / 180.0f);
            Expr ax = cos(turn), ay = sin(turn);
            Expr dist = max(sh(GLARE_SHARD_DISTANCE) + sh(GLARE_SHARD_DISTANCE + 1) * spread(1),
                            0.0f);
            // where: along its own axis as much as they point at the centre (the sides taking
            // turns, as the shards of one streak through the image), elsewhere at random
            Expr first_side = random(0, 977, 59) < 0.5f;
            Expr side = select(first_side == (i % 2 == 0), 1.0f, -1.0f);
            Expr elsewhere = u(3) * 2.0f * PI;
            Expr aligned = u(4) < sh(GLARE_SHARD_ALIGNED);
            Expr px = select(listed, li(GLARE_LISTED_X),
                             select(aligned, side * ax, cos(elsewhere)) * dist);
            Expr py = select(listed, li(GLARE_LISTED_Y),
                             select(aligned, side * ay, sin(elsewhere)) * dist);
            Expr length =
                SHARD_LENGTH * select(listed, li(GLARE_LISTED_LENGTH),
                                      max(sh(GLARE_SHARD_LENGTH) +
                                              sh(GLARE_SHARD_LENGTH + 1) * spread(5),
                                          sh(GLARE_SHARD_LENGTH) * 0.3f));
            Expr width = max(SHARD_WIDTH * select(listed, LISTED_WIDTH * li(GLARE_LISTED_WIDTH),
                                                  sh(GLARE_SHARD_WIDTH)),
                             0.5f / half);
            // its axis pointing away from the centre (as measured)
            Expr flip = select(ax * px + ay * py < 0.0f, -1.0f, 1.0f);
            Expr moved_along = flip * length * st_at(GLARE_STATS_SHARDS + GLARE_SHARD_ALONG + c);
            Expr moved_across = flip * width * st_at(GLARE_STATS_SHARDS + GLARE_SHARD_ACROSS + c);
            Expr dx = qx - px - ax * moved_along + ay * moved_across;
            Expr dy = qy - py - ay * moved_along - ax * moved_across;
            Expr t = (dx * ax + dy * ay) / (0.5f * length);
            Expr n = (-dx * ay + dy * ax) / (0.5f * width);
            // (lens shaped: narrowing to points at its ends)
            Expr sharp = clamp(sh(GLARE_SHARD_SHARPNESS), 1.5f, 4.0f);
            Expr lens = sqrt(max(1.0f - t * t, 0.0f));
            Expr nl = n / max(lens, 0.05f);
            Expr across = exp(-0.6931472f * pow(abs(nl), sharp));
            Expr glow = exp(-0.6931472f * (nl * nl) / (SHARD_GLOW * SHARD_GLOW));
            Expr along = select(abs(t) < 1.0f, sqrt(lens), 0.0f);
            Expr bright = SHARD_BRIGHT *
                          select(listed, LISTED_BRIGHT * li(GLARE_LISTED_PEAK),
                                 sh(GLARE_SHARD_PEAK) * (0.85f + 0.15f * u(6))) *
                          st_at(GLARE_STATS_SHARDS + GLARE_SHARD_COLOUR + c);
            // (the glow as much light as the image has outside its shards: its share of
            // theirs, over its width's)
            Expr share = clamp(sh(GLARE_SHARD_SHARE), 0.2f, 1.0f);
            Expr glow_gain = (1.0f - share) / share / SHARD_GLOW;
            shard += select(listed || (listed_n == 0 && i < shards_n),
                            bright * (across + glow_gain * glow) * along, 0.0f);
        }
        Expr measured = select(shards_n > 0, shard,
                               profile * (variation + MEASURED_SPECK * speck));

        Func out("out");
        Expr grey = select(kind == GLARE_TEXTURE_DIRT, dirt, iris);
        out(x, y, c) = select(kind == GLARE_TEXTURE_GLINT,
                              select(c == 0, glint(0), c == 1, glint(1), glint(2)),
                              kind == GLARE_TEXTURE_RAMP,
                              select(c == 0, ramp(0), c == 1, ramp(1), ramp(2)),
                              kind == GLARE_TEXTURE_FIELD,
                              select(c == 0, amount, c == 1, scale, detail) * field_shade,
                              kind == GLARE_TEXTURE_MEASURED, measured, grey);
        // (a field's brightness across it may pass 1: scaled to its image's mean after)
        texture(x, y, c) = select(kind == GLARE_TEXTURE_FIELD, max(out(x, y, c), 0.0f),
                                  clamp(out(x, y, c), 0.0f, 1.0f));

        texture.dim(0).set_stride(3);
        texture.dim(2).set_stride(1).set_bounds(0, 3);
        texture.bound(c, 0, 3).reorder(c, x, y).unroll(c).parallel(y);
        ring.compute_root()
            .bound(ring_i, 0, MEASURED_RINGS)
            .bound(sector, 0, MEASURED_SECTORS)
            .bound(c, 0, 3);
        weight.compute_root();
        on_ring.compute_root();
    }
};

class LensFlareFinish : public Generator<LensFlareFinish> {
  public:
    GeneratorParam<bool> blurred{"blurred", true}; // Blur Flare (else none: blur, blur_frac unused)
    Input<Buffer<float, 3>> flare{"flare"};
    Input<Buffer<float, 3>> source{"source"};
    Input<float> gain_r{"gain_r"}, gain_g{"gain_g"}, gain_b{"gain_b"}; // Brightness x Color
    Input<float> hue{"hue"}, saturation{"saturation"};
    Input<int> blur{"blur"}; // Blur Flare: whole pixels
    Input<float> blur_frac{"blur_frac"};
    Input<float> bg{"bg"};          // Bg Brightness
    Input<int> combine{"combine"};  // 0: Screen, 1: Add, 2: Flare Only
    Input<int> tint{"tint"};        // Tint Bg Whites
    Input<float> affect_alpha{"affect_alpha"};
    // Flicker: the flare's brightness x 1 + amp F, F MillSaph's noise over time (at z) with a
    // dead zone (dead) and a scale (scale) by Flicker Randomness
    Input<float> flicker_amp{"flicker_amp"}, flicker_z{"flicker_z"};
    Input<float> flicker_dead{"flicker_dead"}, flicker_scale{"flicker_scale"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        Func lit("lit"), hued("hued"), turned("turned");
        // (sd 0.18: the reference's at Randomness 0; the noise's own sd 0.2816)
        Expr n = ms_noise::perlin3(0.37f, 0.71f, flicker_z) * (0.18f / 0.2816f);
        Expr past = max(abs(n) - flicker_dead, 0.0f) * flicker_scale;
        Expr flicker = max(1.0f + flicker_amp * select(n < 0.0f, -past, past), 0.0f);
        Expr gain = select(c == 0, gain_r, c == 1, gain_g, gain_b) * flicker;
        lit(x, y, c) = select(c < 3, flare(x, y, min(c, 2)) * gain, 0.0f);
        hued(x, y, c) = ms::hue_shifted(lit(x, y, 0), lit(x, y, 1), lit(x, y, 2), c, hue,
                                        lit(x, y, c));
        Expr l = luma(hued(x, y, 0), hued(x, y, 1), hued(x, y, 2));
        turned(x, y, c) = select(c < 3, l + (hued(x, y, c) - l) * saturation, 0.0f);
        std::vector<ms_blur::Box> boxes;
        Func f("f");
        if (blurred)
            f(x, y, c) = ms_blur::blur3_subpixel(turned, blur, blur_frac, Expr(0), source.width(),
                                                 source.height(), gpu, "fblur", boxes)(x, y, c);
        else
            f(x, y, c) = turned(x, y, c);
        // Screen: s + f (1 - s); Add: s + f; Flare Only: f, alpha 0. Tint Bg Whites: the
        // background tinted by the flare's colour, s x (f - its luma).
        Expr s = source(x, y, c) * bg, a = source(x, y, 3);
        Expr fc = f(x, y, c);
        Expr fl = luma(f(x, y, 0), f(x, y, 1), f(x, y, 2));
        Expr screen = s + fc * max(1.0f - s, 0.0f);
        Expr rgb = select(combine == 0, screen, combine == 1, s + fc, fc);
        rgb = rgb + select(tint != 0 && combine != 2, s * (fc - fl), 0.0f);
        Expr flare_alpha = max(f(x, y, 0), max(f(x, y, 1), f(x, y, 2))) * affect_alpha;
        Expr base = select(combine == 2, 0.0f, a);
        output(x, y, c) = select(c == 3, base + (1.0f - base) * flare_alpha, rgb);

        ms::interleaved(flare);
        ms::interleaved(source);
        ms::interleaved(output);
        ms_blur::schedule(boxes, gpu, 4);
        for (Func fn : {turned, f})
            if (blurred || fn.name() == turned.name())
                ms::schedule_float4(fn.compute_root(), gpu, 32, 8);
        ms::schedule_float4(output, gpu, 32, 8);
    }
};

HALIDE_REGISTER_GENERATOR(LensFlareOcclusion, ms_lensflare_occlusion)
HALIDE_REGISTER_GENERATOR(LensFlareDraw, ms_lensflare_draw)
HALIDE_REGISTER_GENERATOR(LensFlareGlow, ms_lensflare_glow)
HALIDE_REGISTER_GENERATOR(LensFlareTexture, ms_lensflare_texture)
HALIDE_REGISTER_GENERATOR(LensFlareFinish, ms_lensflare_finish)
