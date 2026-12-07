// The Emboss family in Halide (emboss.h: the bumps and their slope; effects/ms_emboss.c runs
// the kernels):
//   ms_emboss        the light (MS_Emboss's, or the shiny one), mixed over the Source by the
//                    mask value (ms_mask)
//   ms_emboss_shift  MS_EmbossDistort / Glass: the shift of each pixel by the bumps' slope,
//                    how fast it changes (the Filter's levels: distort.h)
//   ms_emboss_warp   the Source read at the shifted places (a step; Glass: steps of shifts
//                    in their colours), lit by ms_emboss after
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first.

#include "Halide.h"
#include "distort.h"
#include "emboss.h"
#include "shared.h"

using namespace Halide;

namespace {

Var x("x"), y("y"), c("c");

enum class Light { flat, shiny };

} // namespace

class Emboss : public Generator<Emboss> {
  public:
    // flat: MS_Emboss's light, linear in the slope; shiny: MS_EmbossShiny's, from the
    // surface's normal, with a highlight
    GeneratorParam<Light> light{
        "light", Light::flat, {{"flat", Light::flat}, {"shiny", Light::shiny}}};
    Input<Buffer<float, 3>> source{"source"}; // what is lit (the warped Source: ms_emboss_warp)
    Input<Buffer<float, 3>> base{"base"};     // the Source: under the mask, its alpha kept
    Input<Buffer<float, 3>> bumps{"bumps"};   // (the Source without a Bumps input)
    Input<Buffer<float, 2>> mask_value{"mask_value"}; // ms_mask; none: 1 (strides 0)
    Input<float> threshold{"threshold"};
    Input<int> nx{"nx"}, ny{"ny"}; // Bumps Smooth (blur.h)
    Input<float> fx{"fx"}, fy{"fy"};
    // The slope's gain: Bumps Scale x (1 + 80 x Bumps Smooth / frame width)
    Input<float> gain{"gain"};
    Input<float> dx{"dx"}, dy{"dy"}; // the light's offset from the frame's centre (pixels)
    Input<float> frame{"frame"};     // the frame's width (pixels)
    Input<float> gain_r{"gain_r"}, gain_g{"gain_g"}, gain_b{"gain_b"}; // Brightness x Light Color
    Input<float> hilight{"hilight"};                                   // shiny: Hilight Brightness
    Input<float> exponent{"exponent"};                                 // shiny: 8 / Hilight Size
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        Expr width = source.width(), height = source.height();
        Func bmp("bmp"), msk("msk");
        bmp(x, y, c) = bumps(x, y, c);
        msk(x, y) = mask_value(x, y);
        std::vector<ms_blur::Box> boxes;
        Func b = ms_emboss::bumps(bmp, msk, {threshold, nx, ny, fx, fy}, width, height, gpu, boxes);
        auto [gx, gy] = ms_emboss::slope(b, x, y, width, height);

        Expr s = source(x, y, c);
        Expr colour = mux(c, {gain_r, gain_g, gain_b, 1.0f});
        Expr lit;
        if (light == Light::flat) {
            // 1 at the centre, 0 half the frame's width away; the slope across the light's
            // direction, 0.01 per pixel of its offset
            Expr shade = 1.0f - sqrt(dx * dx + dy * dy) / (0.5f * frame) -
                         0.01f * gain * (gx * dx + gy * dy);
            lit = s * shade * colour;
        } else {
            // n = normalize(-k gx, -k gy, 1), k = gain x frame / 200; l = normalize(dx, dy,
            // frame / 4); the Source x max(n.l, 0) plus Phong's highlight towards the viewer
            // (0, 0, 1): max(2 (n.l) n_z - l_z, 0)^exponent
            Expr k = gain * frame / 200.0f;
            Expr nxv = -k * gx, nyv = -k * gy;
            Expr inv_n = 1.0f / sqrt(nxv * nxv + nyv * nyv + 1.0f);
            Expr lz = 0.25f * frame;
            Expr inv_l = 1.0f / sqrt(dx * dx + dy * dy + lz * lz);
            Expr ndl = (nxv * dx + nyv * dy + lz) * inv_n * inv_l;
            Expr reflected = max(2.0f * ndl * inv_n - lz * inv_l, 0.0f);
            lit = (s * max(ndl, 0.0f) + hilight * pow(reflected, exponent)) * colour;
        }
        // (alpha: the lit image's, the warped Source's for the warps)
        Expr mk = mask_value(x, y), under = base(x, y, c);
        output(x, y, c) = under * (1.0f - mk) + select(c == 3, s, lit) * mk;

        ms::interleaved(source);
        ms::interleaved(base);
        ms::interleaved(bumps);
        mask_value.dim(0).set_stride(Expr()); // without a mask: one value (stride 0)
        ms::interleaved(output);
        ms_blur::schedule(boxes, gpu, 1);
        ms::schedule_rgba(output, gpu);
    }
};

// The shift of each pixel: amount x the bumps' slope (emboss.h, 2 pixels apart; each step
// rounds its own: ms_emboss_warp); with the footprint per axis (how fast it changes, distort.h) and
// the largest footprints over the image.
class EmbossShift : public Generator<EmbossShift> {
  public:
    Input<Buffer<float, 3>> bumps{"bumps"};
    Input<Buffer<float, 2>> mask_value{"mask_value"};
    Input<float> threshold{"threshold"};
    Input<int> nx{"nx"}, ny{"ny"};
    Input<float> fx{"fx"}, fy{"fy"};
    Input<float> amount{"amount"};               // pixels per unit of slope
    Output<Buffer<float, 3>> shift{"shift"};     // x, y, footprint x, y
    Output<Buffer<float, 1>> largest{"largest"}; // the largest footprints [x, y]

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        Expr width = bumps.width(), height = bumps.height();
        Func bmp("bmp"), msk("msk");
        bmp(x, y, c) = bumps(x, y, c);
        msk(x, y) = mask_value(x, y);
        std::vector<ms_blur::Box> boxes;
        Func b = ms_emboss::bumps(bmp, msk, {threshold, nx, ny, fx, fy}, width, height, gpu, boxes);
        auto [gx, gy] = ms_emboss::slope(b, x, y, width, height);
        Func s("s");
        s(x, y) = {amount * gx, amount * gy};
        // (footprints, not their levels: Glass reads each step's, scaled)
        Expr xl = max(x - 1, 0), xr = min(x + 1, width - 1);
        Expr yb = max(y - 1, 0), yt = min(y + 1, height - 1);
        Expr hx = select(xr - xl == 2, 0.5f, 1.0f), hy = select(yt - yb == 2, 0.5f, 1.0f);
        Func fp("fp");
        fp(x, y) = {ms_distort::footprint((s(xr, y)[0] - s(xl, y)[0]) * hx,
                                          (s(xr, y)[1] - s(xl, y)[1]) * hx),
                    ms_distort::footprint((s(x, yt)[0] - s(x, yb)[0]) * hy,
                                          (s(x, yt)[1] - s(x, yb)[1]) * hy)};
        shift(x, y, c) = mux(c, {s(x, y)[0], s(x, y)[1], fp(x, y)[0], fp(x, y)[1]});
        Func row("row");
        RDom rx(0, width, "rx"), ry(0, height, "ry");
        row(y) = {maximum(fp(rx, y)[0]), maximum(fp(rx, y)[1])};
        largest(c) = mux(c, {maximum(row(ry)[0]), maximum(row(ry)[1])});

        ms::interleaved(bumps);
        mask_value.dim(0).set_stride(Expr());
        ms::interleaved(shift);
        largest.dim(0).set_bounds(0, 2);
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        ms_blur::schedule(boxes, gpu, 1);
        if (gpu) {
            s.compute_root().gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            shift.bound(c, 0, 4).reorder(c, x, y).unroll(c).gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            row.compute_root().gpu_tile(y, yo, yi, 64);
            largest.bound(c, 0, 2).gpu_single_thread();
        } else {
            s.compute_root().vectorize(x, 8).parallel(y);
            shift.bound(c, 0, 4).reorder(c, x, y).unroll(c).vectorize(x, 8).parallel(y);
            row.compute_root().parallel(y, 16);
            largest.bound(c, 0, 2);
        }
    }
};

// The Source read at the shifted places (distort.h's Reader: Wrap modes in the crop, the
// Filter's levels), step by step: step i at f_i x the shift, its RGB weighed by its colour
// (`steps`: f, then the red, green and blue weights, each colour's summing to 1 over the
// steps; alpha by their mean); each step's shift rounded to 1/256 pixel. The Filter: the
// levels of 1 + each step's footprint (some blur from the smallest shrink on, unlike
// MS_Distort's).
class EmbossWarp : public Generator<EmbossWarp> {
  public:
    Input<Buffer<float, 3>> source{"source"};
    Input<Buffer<float, 3>> shift{"shift"};   // ms_emboss_shift
    Input<Buffer<float, 3>> levels{"levels"}; // DistortLevels; without the Filter, the Source
    Input<Buffer<float, 2>> steps{"steps"};   // (4, count)
    Input<int> count{"count"};
    Input<int> filter{"filter"}, levels_x{"levels_x"}, levels_y{"levels_y"};
    Input<int> wrap_x{"wrap_x"}, wrap_y{"wrap_y"}; // 0 No, 1 Tile, 2 Reflect
    Input<float> crop_l{"crop_l"}, crop_r{"crop_r"}, crop_b{"crop_b"}, crop_t{"crop_t"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        Expr width = source.width(), height = source.height();
        const ms_distort::Reader reader{Func(levels),
                                        width,
                                        height,
                                        levels.width() - 1,
                                        levels.height() - 1,
                                        wrap_x,
                                        wrap_y,
                                        crop_l,
                                        cast<float>(width) - crop_r,
                                        crop_b,
                                        cast<float>(height) - crop_t,
                                        filter,
                                        levels_x,
                                        levels_y};
        RDom i(0, count, "i");
        Expr f = steps(0, i);
        Expr weight = select(c < 3, steps(1 + min(c, 2), i),
                             (steps(1, i) + steps(2, i) + steps(3, i)) * (1.0f / 3.0f));
        auto round = [](Expr e) { return floor(e * 256.0f + 0.5f) * (1.0f / 256.0f); };
        Expr sx = round(f * shift(x, y, 0)), sy = round(f * shift(x, y, 1));
        Expr lx = ms_distort::fast_log2(1.0f + abs(f) * shift(x, y, 2));
        Expr ly = ms_distort::fast_log2(1.0f + abs(f) * shift(x, y, 3));
        Func warped("warped");
        warped(x, y, c) = 0.0f;
        warped(x, y, c) += weight * reader.read(x, y, sx, sy, lx, ly, c);
        output(x, y, c) = warped(x, y, c);

        ms::interleaved(source);
        ms::interleaved(shift);
        ms::interleaved(levels);
        steps.dim(0).set_bounds(0, 4);
        ms::interleaved(output);
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        output.bound(c, 0, 4).reorder(c, x, y).unroll(c);
        warped.compute_at(output, get_target().has_gpu_feature() ? xi : x).bound(c, 0, 4).unroll(c);
        warped.update().reorder(c, i).unroll(c);
        if (get_target().has_gpu_feature())
            output.gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
        else
            output.vectorize(x, 8).parallel(y, 4);
    }
};

HALIDE_REGISTER_GENERATOR(Emboss, ms_emboss)
HALIDE_REGISTER_GENERATOR(EmbossShift, ms_emboss_shift)
HALIDE_REGISTER_GENERATOR(EmbossWarp, ms_emboss_warp)
