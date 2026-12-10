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

// What the kaleidoscopes share: the Source read at an unfolded place (ux, uy: continuous,
// pixel i covering [i, i + 1]), blended with the pixel's own by Kaleido Amount, folded into
// the frame as MS_Distort's warp folds (distort.h wrap, at pixel centres: Reflect, Tile, or No:
// nothing read outside), read by its Reader (the Filter's levels from how fast the place
// changes), mixed over the Source by the mask value (or, `mask_moves`, the move from the pixel
// scaled by it).
template <typename T> class KaleidoWarp : public Generator<T> {
  public:
    GeneratorInput<Buffer<float, 3>> source{"source"};
    GeneratorInput<Buffer<float, 2>> mask_value{"mask_value"}; // ms_mask; none: 1 (strides 0)
    GeneratorInput<Buffer<float, 3>> levels{
        "levels"}; // DistortLevels; without the Filter, the Source
    GeneratorInput<int> filter{"filter"}, levels_x{"levels_x"}, levels_y{"levels_y"};
    GeneratorInput<int> wrap_x{"wrap_x"}, wrap_y{"wrap_y"}; // 0 No, 1 Tile, 2 Reflect
    GeneratorInput<float> crop_l{"crop_l"}, crop_r{"crop_r"}, crop_b{"crop_b"}, crop_t{"crop_t"};
    GeneratorInput<float> cx{"cx"}, cy{"cy"}; // Center (pixels)
    GeneratorInput<float> rotate{"rotate"};   // degrees
    GeneratorInput<float> amount{"amount"};   // Kaleido Amount

  protected:
    // (`output`: the derived generator's, declared after all its Inputs)
    void finish(GeneratorOutput<Buffer<float, 3>> &output, Expr ux, Expr uy,
                bool mask_moves = false) {
        Expr width = source.width(), height = source.height();
        Expr w = cast<float>(width), h = cast<float>(height);
        Expr a = mask_moves ? amount * mask_value(x, y) : Expr(amount);
        ux = cast<float>(x) + 0.5f + a * (ux - (cast<float>(x) + 0.5f));
        uy = cast<float>(y) + 0.5f + a * (uy - (cast<float>(y) + 0.5f));
        const ms_distort::Wrapped px_ = ms_distort::wrap(ux - 0.5f, 0.0f, w, wrap_x);
        const ms_distort::Wrapped py_ = ms_distort::wrap(uy - 0.5f, 0.0f, h, wrap_y);
        Expr sx = px_.s, sy = py_.s;
        const ms_distort::Reader reader{
            Func(levels), width, height, levels.width() - 1, levels.height() - 1,
            // (the taps past the edges: as the Wrap modes say)
            wrap_x, wrap_y, crop_l, w - crop_r, crop_b, h - crop_t, filter, levels_x, levels_y};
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
        Expr s = source(x, y, c), mk = mask_moves ? Expr(1.0f) : mask_value(x, y);
        output(x, y, c) = s + (read - s) * mk;

        ms::interleaved(source);
        ms::interleaved(levels);
        ms::interleaved(output);
        mask_value.dim(0).set_stride(Expr());
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        output.bound(c, 0, 4).reorder(c, x, y).unroll(c);
        if (this->get_target().has_gpu_feature()) {
            place.compute_root().gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            output.gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
        } else {
            place.compute_root().parallel(y);
            output.parallel(y, 4);
        }
    }
};

// MS_KaleidoPolar, MS_KaleidoRadial.
class Kaleido : public KaleidoWarp<Kaleido> {
  public:
    GeneratorParam<Fold> fold{
        "fold", Fold::polar, {{"polar", Fold::polar}, {"radial", Fold::radial}}};
    Input<float> zoom{"zoom"};       // the source's pixels per pixel: 2 x Z Dist
    Input<float> repeats{"repeats"}; // polar: Angle Repeats; radial: Slices
    Input<float> stretch_x{"stretch_x"}, stretch_y{"stretch_y"}; // polar
    // polar: y only; radial: the source's centre
    Input<float> shift_x{"shift_x"}, shift_y{"shift_y"};
    Input<float> turn{"turn"}; // radial: the source's turn (degrees)
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        Expr w = cast<float>(source.width());
        Expr px = cast<float>(x) + 0.5f - cx, py = cast<float>(y) + 0.5f - cy;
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
        finish(output, ux, uy);
    }
};

// MS_Kaleido: the plane tiled by mirrors (`pattern`: 0 Triangles, equilateral triangles of
// inradius `cell` centred on Center, a side at the bottom; 1 Squares, of half side `cell`; 2
// Diamonds, mirrors x + y and y - x = k cell, a corner at Center; 3 Oct, mirrors x, y = k
// cell and their squares' diagonals), the pixel (less Center, turned back by Rotate) folded
// into the tile at the origin; the Source at origin + scale x the folded place (turned by
// `source_turn`), zoomed about `pivot` by Inside Z Dist, turned about the frame's centre by
// -Inside Rotate, less Inside Shift.
class KaleidoTiles : public KaleidoWarp<KaleidoTiles> {
  public:
    Input<int> pattern{"pattern"};
    Input<float> cell{"cell"}, scale{"scale"};
    Input<float> origin_x{"origin_x"}, origin_y{"origin_y"};
    Input<float> source_turn{"source_turn"}; // degrees
    Input<float> inside_zoom{"inside_zoom"}, pivot_x{"pivot_x"}, pivot_y{"pivot_y"};
    Input<float> inside_turn{"inside_turn"}; // degrees
    Input<float> inside_x{"inside_x"}, inside_y{"inside_y"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        const float deg = 3.14159265358979f / 180.0f;
        Expr w = cast<float>(source.width()), h = cast<float>(source.height());
        Expr px = cast<float>(x) + 0.5f - cx, py = cast<float>(y) + 0.5f - cy;
        Expr cr = cos(-rotate * deg), sr = sin(-rotate * deg);
        Expr qx = cr * px - sr * py, qy = sr * px + cr * py;
        Expr u = cell;
        // Fold t into [lo, lo + n] by mirrors at its ends.
        auto into = [](Expr t, Expr lo, Expr n) { return lo + n * tri((t - lo) / n); };
        // Triangles: rounds of folds into the strips of the 3 mirror families (normals at
        // -90, 30 and 150 degrees: n.p within [-2 cell, cell])
        Expr tx = qx, ty = qy;
        for (int round = 0; round < 5; ++round)
            for (float a : {-90.0f, 30.0f, 150.0f}) {
                const float nx = std::cos(a * deg), ny = std::sin(a * deg);
                Expr d = tx * nx + ty * ny, f = into(d, -2.0f * u, 3.0f * u);
                tx = tx + (f - d) * nx;
                ty = ty + (f - d) * ny;
            }
        // Squares: each axis within [-cell, cell]
        Expr sx_ = into(qx, -u, 2.0f * u), sy_ = into(qy, -u, 2.0f * u);
        // Diamonds: (x + y) / sqrt 2 and (y - x) / sqrt 2 within [0, cell / sqrt 2]
        const float r = std::sqrt(0.5f);
        Expr da = into((qx + qy) * r, 0.0f, u * r), db = into((qy - qx) * r, 0.0f, u * r);
        Expr dx_ = (da - db) * r, dy_ = (da + db) * r;
        // Oct: each axis within [0, cell], then y <= x
        Expr ox_ = into(qx, 0.0f, u), oy_ = into(qy, 0.0f, u);
        Expr fx = select(pattern == 0, tx, pattern == 1, sx_, pattern == 2, dx_, max(ox_, oy_));
        Expr fy = select(pattern == 0, ty, pattern == 1, sy_, pattern == 2, dy_, min(ox_, oy_));
        Expr ct = cos(source_turn * deg), st = sin(source_turn * deg);
        Expr ux = origin_x + scale * (ct * fx - st * fy),
             uy = origin_y + scale * (st * fx + ct * fy);
        ux = pivot_x + (ux - pivot_x) * inside_zoom;
        uy = pivot_y + (uy - pivot_y) * inside_zoom;
        Expr ci = cos(-inside_turn * deg), si = sin(-inside_turn * deg);
        Expr vx = ux - 0.5f * w, vy = uy - 0.5f * h;
        finish(output, 0.5f * w + ci * vx - si * vy - inside_x,
               0.5f * h + si * vx + ci * vy - inside_y);
    }
};

// MS_WarpPolar and MS_WarpFishEye (effects/ms_kaleido.c): the Source's place from the pixel's
// polar coordinates round Center (q: the pixel less Center over Stretch X, Y).
//   polar: x = W repeats frac(0.75 - (angle of q - Rotate) / 360), y = (|q| - inner) H /
//          (outer - inner)
//   fisheye: Center + q z (1 + amount u^2) / (1 + max(amount, 0)), u = |q| / (W / 2), turned
//          by -Rotate, less Shift Orig
//   waves: Center + z q + the sum of two waves: wave w moves the place by its amplitude (a
//          vector, pixels) x sin(its wave vector . z q - its phase) (MS_WarpWaves2)
//   drops: Center + z q + the sum of the drops (MS_WarpDrops): drop i (the list's centre c,
//          weight w) moves the place by d = (the pixel - c) turned by -Rotate, its y over Rel
//          Height, times -amplitude w sin(k |d| - phase) / |d| x fade(|d|): fade the inner
//          ease in x the outer ease out, each a quadratic ease over [radius - softness / 2,
//          radius + softness / 2]; the mask scales the move
enum class Map { polar, fisheye, waves, drops };
class PlaceWarp : public KaleidoWarp<PlaceWarp> {
  public:
    GeneratorParam<Map> map{"map",
                            Map::polar,
                            {{"polar", Map::polar},
                             {"fisheye", Map::fisheye},
                             {"waves", Map::waves},
                             {"drops", Map::drops}}};
    Input<float> repeats{"repeats"};                             // polar: Angle Repeats
    Input<float> stretch_x{"stretch_x"}, stretch_y{"stretch_y"}; // polar
    Input<float> inner{"inner"}, outer{"outer"};                 // polar: the radii (pixels)
    Input<float> strength{"strength"}, zoom{"zoom"};             // fisheye: Amount, Z Dist
    Input<float> shift_x{"shift_x"}, shift_y{"shift_y"};         // fisheye: Shift Orig
    // waves: each wave's wave vector (radians per pixel), amplitude (pixels) and phase
    Input<float> a_kx{"a_kx"}, a_ky{"a_ky"}, a_x{"a_x"}, a_y{"a_y"}, a_phase{"a_phase"};
    Input<float> b_kx{"b_kx"}, b_ky{"b_ky"}, b_x{"b_x"}, b_y{"b_y"}, b_phase{"b_phase"};
    // drops: the list (drops_generator.cpp; x, y, weight per drop), the amplitude (pixels per
    // weight), wavenumber (radians per pixel), phase, 1 / Rel Height, the softnesses (the
    // radii: inner, outer)
    Input<Buffer<float, 2>> drops{"drops"};
    Input<float> drop_amp{"drop_amp"}, drop_k{"drop_k"}, drop_phase{"drop_phase"};
    Input<float> drop_aspect{"drop_aspect"}, inner_soft{"inner_soft"}, outer_soft{"outer_soft"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        Expr w = cast<float>(source.width()), h = cast<float>(source.height());
        Expr px = cast<float>(x) + 0.5f - cx, py = cast<float>(y) + 0.5f - cy;
        Expr ux, uy;
        if (map == Map::polar) {
            Expr qx = px / stretch_x, qy = py / stretch_y;
            // (one turn from the bottom, clockwise, then x Angle Repeats: past one, beyond the
            // Source's right edge, as Wrap X says)
            Expr t = 0.75f - (degrees(qy, qx) - rotate) / 360.0f;
            ux = w * repeats * (t - floor(t));
            uy = (sqrt(qx * qx + qy * qy) - inner) * h / (outer - inner);
        } else if (map == Map::waves) {
            Expr qx = zoom * px, qy = zoom * py;
            Expr a = sin(a_kx * qx + a_ky * qy - a_phase), b = sin(b_kx * qx + b_ky * qy - b_phase);
            ux = cx + qx + a * a_x + b * b_x;
            uy = cy + qy + a * a_y + b * b_y;
        } else if (map == Map::drops) {
            Func moves("moves");
            moves(x, y) = {0.0f, 0.0f};
            RDom i(0, drops.dim(1).extent(), "i");
            Expr dx = cast<float>(x) + 0.5f - drops(0, i), dy = cast<float>(y) + 0.5f - drops(1, i);
            const float deg = 3.14159265358979f / 180.0f;
            Expr cr = cos(rotate * deg), sr = sin(rotate * deg);
            Expr u = cr * dx + sr * dy, v = (cr * dy - sr * dx) * drop_aspect;
            Expr r = sqrt(u * u + v * v);
            auto ease = [](Expr t) {
                t = clamp(t, 0.0f, 1.0f);
                return select(t < 0.5f, 2.0f * t * t, 1.0f - 2.0f * (1.0f - t) * (1.0f - t));
            };
            Expr fade = ease((r - (inner - 0.5f * inner_soft)) / inner_soft) *
                        (1.0f - ease((r - (outer - 0.5f * outer_soft)) / outer_soft));
            Expr f = -drop_amp * drops(2, i) * fade * sin(drop_k * r - drop_phase) / max(r, 1e-6f);
            moves(x, y) = {moves(x, y)[0] + f * u, moves(x, y)[1] + f * v};
            ux = cx + zoom * px + moves(x, y)[0];
            uy = cy + zoom * py + moves(x, y)[1];
            Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
            moves.compute_root();
            if (get_target().has_gpu_feature()) {
                moves.gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
                moves.update().gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            } else {
                moves.vectorize(x, 8).parallel(y, 4);
                moves.update().vectorize(x, 8).parallel(y, 4);
            }
            drops.dim(0).set_bounds(0, 3);
        } else {
            Expr u2 = (px * px + py * py) / (0.25f * w * w);
            Expr g = zoom * (1.0f + strength * u2) / (1.0f + max(strength, 0.0f));
            const float deg = 3.14159265358979f / 180.0f;
            Expr cr = cos(-rotate * deg), sr = sin(-rotate * deg);
            ux = cx + g * (cr * px - sr * py) - shift_x;
            uy = cy + g * (sr * px + cr * py) - shift_y;
        }
        finish(output, ux, uy, map == Map::drops);
    }
};

HALIDE_REGISTER_GENERATOR(Kaleido, ms_kaleido)
HALIDE_REGISTER_GENERATOR(PlaceWarp, ms_place_warp)
HALIDE_REGISTER_GENERATOR(KaleidoTiles, ms_kaleido_tiles)
