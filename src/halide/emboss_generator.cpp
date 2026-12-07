// MS_Emboss and MS_EmbossShiny in Halide (emboss.h: the bumps and their slope), mixed over
// the Source by the mask value (ms_mask). effects/ms_emboss.c calls them.
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first.

#include "Halide.h"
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
    Input<Buffer<float, 3>> source{"source"};
    Input<Buffer<float, 3>> bumps{"bumps"};           // (the Source without a Bumps input)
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
        Expr mk = mask_value(x, y);
        output(x, y, c) = select(c == 3, s, s * (1.0f - mk) + lit * mk);

        ms::interleaved(source);
        ms::interleaved(bumps);
        mask_value.dim(0).set_stride(Expr()); // without a mask: one value (stride 0)
        ms::interleaved(output);
        ms_blur::schedule(boxes, gpu, 1);
        ms::schedule_rgba(output, gpu);
    }
};

HALIDE_REGISTER_GENERATOR(Emboss, ms_emboss)
