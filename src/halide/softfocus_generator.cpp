// MS_SoftFocus in Halide: the geometric mean of the Source and its blur, mixed with the
// blur and with the Source, scaled and offset, mixed over the Source by the mask value
// (ms_mask, mask_generator.cpp). effects/ms_softfocus.c calls it.
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first.

#include "Halide.h"
#include "blur.h"
#include "shared.h"

using namespace Halide;

namespace {

Var x("x"), y("y"), c("c");

} // namespace

class SoftFocus : public Generator<SoftFocus> {
  public:
    Input<Buffer<float, 3>> source{"source"};
    Input<Buffer<float, 2>> mask_value{"mask_value"}; // ms_mask; none: 1 (strides 0)
    // The blur's total radii (whole pixels, and the fraction past them: blur.h)
    Input<int> nx{"nx"}, ny{"ny"};
    Input<float> fx{"fx"}, fy{"fy"};
    Input<float> mix_blurred{"mix_blurred"}, mix_source{"mix_source"};
    Input<float> brightness{"brightness"}, offset_darks{"offset_darks"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        Func src("src");
        src(x, y, c) = source(x, y, c);
        std::vector<ms_blur::Box> boxes;
        Func blurred = ms_blur::blur3_subpixel(src, nx, fx, nx, ny, fy, ny, Expr(0), source.width(),
                                               source.height(), gpu, "soft", boxes);

        // sqrt(Source x blur) (0 where either is not positive), towards the blur by Mix With
        // Blurred, towards the Source by Mix With Source; Brightness x v + Offset Darks x
        // (1 - v); over the Source by the mask. Alpha: the Source's.
        Expr s = source(x, y, c), b = blurred(x, y, c);
        Expr v = sqrt(max(s, 0.0f) * max(b, 0.0f));
        v = v + (b - v) * mix_blurred;
        v = v + (s - v) * mix_source;
        Expr effect = brightness * v + offset_darks * (1.0f - v);
        Expr mk = mask_value(x, y);
        output(x, y, c) = select(c == 3, s, s * (1.0f - mk) + effect * mk);

        ms::interleaved(source);
        mask_value.dim(0).set_stride(Expr()); // without a mask: one value (stride 0)
        ms::interleaved(output);
        ms_blur::schedule(boxes, gpu, 4);
        ms::schedule_rgba(output, gpu);
    }
};

HALIDE_REGISTER_GENERATOR(SoftFocus, ms_softfocus)
