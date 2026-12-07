// MS_KaleidoPolar and MS_KaleidoRadial in Halide: each pixel reads the Source at a place
// folded from its own (effects/ms_kaleido.c: what each does), mixed over the Source by the
// mask value (ms_mask). The read: distort.h's Reader (the Filter's levels, DistortLevels).
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first.

#include "Halide.h"
#include "distort.h"
#include "shared.h"

using namespace Halide;

namespace {

Var x("x"), y("y"), c("c");

enum class Fold { polar, radial };

// tri: a triangle wave folding t into [0, 1] (mirrors at every whole number): the wedges.
Expr tri(Expr t) {
    Expr m = t - 2.0f * floor(t * 0.5f);
    return select(m > 1.0f, 2.0f - m, m);
}

// Degrees in [0, 360) of the angle of (dx, dy).
Expr degrees(Expr dy, Expr dx) {
    Expr a = atan2(dy, dx) * (180.0f / 3.14159265358979f);
    return a - 360.0f * floor(a / 360.0f);
}

} // namespace

class Kaleido : public Generator<Kaleido> {
  public:
    GeneratorParam<Fold> fold{
        "fold", Fold::polar, {{"polar", Fold::polar}, {"radial", Fold::radial}}};
    Input<Buffer<float, 3>> source{"source"};
    Input<Buffer<float, 2>> mask_value{"mask_value"}; // ms_mask; none: 1 (strides 0)
    Input<Buffer<float, 3>> levels{"levels"}; // DistortLevels; without the Filter, the Source
    Input<int> filter{"filter"}, levels_x{"levels_x"}, levels_y{"levels_y"};
    Input<int> wrap_x{"wrap_x"}, wrap_y{"wrap_y"}; // 0 No, 1 Tile, 2 Reflect
    Input<float> crop_l{"crop_l"}, crop_r{"crop_r"}, crop_b{"crop_b"}, crop_t{"crop_t"};
    Input<float> cx{"cx"}, cy{"cy"}; // Center (pixels)
    Input<float> zoom{"zoom"};       // the source's pixels per pixel: 2 x Z Dist
    Input<float> rotate{"rotate"};   // degrees
    Input<float> amount{"amount"};   // Kaleido Amount
    Input<float> repeats{"repeats"}; // polar: Angle Repeats; radial: Slices
    Input<float> stretch_x{"stretch_x"}, stretch_y{"stretch_y"}; // polar
    Input<float> shift_x{"shift_x"},
        shift_y{"shift_y"};    // polar: y only; radial: the source's centre
    Input<float> turn{"turn"}; // radial: the source's turn (degrees)
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        Expr width = source.width(), height = source.height();
        Expr w = cast<float>(width), h = cast<float>(height);
        Expr px = cast<float>(x) + 0.5f - cx, py = cast<float>(y) + 0.5f - cy;
        // The unfolded source place (continuous: pixel i covers [i, i + 1]), then blended with
        // the pixel's own by Kaleido Amount.
        Expr ux, uy;
        if (fold == Fold::polar) {
            Expr qx = px / stretch_x, qy = py / stretch_y;
            Expr a = degrees(qy, qx) - rotate;
            a = a - 360.0f * floor(a / 360.0f);
            ux = w * a * repeats / 360.0f;
            uy = zoom * sqrt(qx * qx + qy * qy) - shift_y;
        } else {
            Expr a = degrees(py, px);
            Expr half = 180.0f / repeats;
            Expr folded = half * tri((a - rotate) / half) + turn;
            Expr r = zoom * sqrt(px * px + py * py), t = folded * (3.14159265358979f / 180.0f);
            ux = shift_x + r * cos(t);
            uy = shift_y + r * sin(t);
        }
        ux = cast<float>(x) + 0.5f + amount * (ux - (cast<float>(x) + 0.5f));
        uy = cast<float>(y) + 0.5f + amount * (uy - (cast<float>(y) + 0.5f));
        // Folded into the frame as MS_Distort's warp (distort.h wrap, at pixel centres):
        // Reflect, Tile, or No (nothing read outside)
        const ms_distort::Wrapped px_ = ms_distort::wrap(ux - 0.5f, 0.0f, w, wrap_x);
        const ms_distort::Wrapped py_ = ms_distort::wrap(uy - 0.5f, 0.0f, h, wrap_y);
        Expr sx = px_.s, sy = py_.s;
        const ms_distort::Reader reader{
            Func(levels), width, height, levels.width() - 1, levels.height() - 1,
            // (the taps past the edges: clamped)
            Expr(2), Expr(2), crop_l, w - crop_r, crop_b, h - crop_t, filter, levels_x, levels_y};
        // The Filter's level of detail: of how fast the place changes, from its neighbours.
        Func place("place");
        place(x, y) = {sx, sy};
        Expr xl = max(x - 1, 0), xr = min(x + 1, width - 1), yb = max(y - 1, 0),
             yt = min(y + 1, height - 1);
        Expr hx = select(xr - xl == 2, 0.5f, 1.0f), hy = select(yt - yb == 2, 0.5f, 1.0f);
        auto rate = [](Expr d, Expr n) {
            return min(abs(d), n - abs(d));
        }; // (across a fold: small)
        Expr lod_x = ms_distort::fast_log2(
            ms_distort::footprint(rate(place(xr, y)[0] - place(xl, y)[0], w) * hx,
                                  rate(place(xr, y)[1] - place(xl, y)[1], h) * hx));
        Expr lod_y = ms_distort::fast_log2(
            ms_distort::footprint(rate(place(x, yt)[0] - place(x, yb)[0], w) * hy,
                                  rate(place(x, yt)[1] - place(x, yb)[1], h) * hy));
        Expr read = select(px_.inside && py_.inside, reader.read_at(sx, sy, lod_x, lod_y, c), 0.0f);
        Expr s = source(x, y, c), mk = mask_value(x, y);
        output(x, y, c) = s + (read - s) * mk;

        ms::interleaved(source);
        ms::interleaved(levels);
        ms::interleaved(output);
        mask_value.dim(0).set_stride(Expr());
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        output.bound(c, 0, 4).reorder(c, x, y).unroll(c);
        if (get_target().has_gpu_feature()) {
            place.compute_root().gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            output.gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
        } else {
            place.compute_root().parallel(y);
            output.parallel(y, 4);
        }
    }
};

HALIDE_REGISTER_GENERATOR(Kaleido, ms_kaleido)
