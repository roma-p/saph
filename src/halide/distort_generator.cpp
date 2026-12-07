// MS_Distort in Halide, pipelines that effects/ms_distort.c runs one after the other (on the
// GPU the images stay there between them):
//   ms_mask            the mask value (only with a Mask; mask_generator.cpp)
//   ms_distort_shift   lens, shift per pixel, level of detail (Filter)
//   ms_distort_levels  the reduced copies of the Source the Filter reads, in one image
//   ms_distort_warp    the warped Source, mixed with the Source by the mask
//   ms_distort_blur    instead, MS_DistortBlur's: the Source averaged along the shift
// See effects/ms_distort.c for what the effect does.
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first.

#include "Halide.h"
#include "blur.h"
#include "distort.h"
#include "mask.h"
#include "shared.h"

using namespace Halide;

namespace {

Var x("x"), y("y"), c("c");

using namespace ms_distort;

} // namespace

// The lens (luma of the Lens, times the mask with Mask Lens, blurred by Blur Lens) and from
// it the shift of each pixel, rounded to 1/256 pixel; with the level of detail per axis (how
// fast the shift changes), and their largest values over the image (the level of detail's,
// the shift's size).
class DistortShift : public Generator<DistortShift> {
  public:
    Input<Buffer<float, 3>> lens{"lens"}; // the Source when no Lens is connected
    Input<Buffer<float, 2>> mask_value{"mask_value"}; // DistortMask; none: one value (stride 0)
    Input<int> mask_lens{"mask_lens"};                // and a mask connected
    Input<int> blur_lens{"blur_lens"};                // total radius in pixels
    Input<float> amount{"amount"}; // pixels of shift per unit of lens slope (gain included)
    Input<float> rel_x{"rel_x"}, rel_y{"rel_y"}, cos_r{"cos_r"}, sin_r{"sin_r"};
    Output<Buffer<float, 3>> shift{"shift"};             // x, y, level of detail x, y
    Output<Buffer<float, 1>> largest{"largest"};         // lod x, y, |shift x|, |shift y|

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        Expr width = lens.width(), height = lens.height();
        std::vector<ms_blur::Box> boxes;

        // Lens, blurred.
        Func l("l");
        l(x, y, c) = ms_mask::luma(lens, x, y) * select(mask_lens != 0, mask_value(x, y), 1.0f);
        Func lb = ms_blur::blur3(l, blur_lens, blur_lens, width, height, gpu, "lensb_", boxes,
                                 ms_blur::Boxes::sliding);

        // Shift: slope of the lens (central difference, one-sided at the borders) times
        // amount, per axis, turned by the warp direction, rounded to 1/256 pixel.
        Func s("s");
        Expr xl = max(x - 1, 0), xr = min(x + 1, width - 1);
        Expr yb = max(y - 1, 0), yt = min(y + 1, height - 1);
        // The neighbours are 2 pixels apart, or 1 at a border: a product, exact (see
        // inverse_power_of_two).
        auto per_pixel = [](Expr gap) { return select(gap == 2, 0.5f, gap == 1, 1.0f, 0.0f); };
        Expr gx = (lb(xr, y, 0) - lb(xl, y, 0)) * per_pixel(xr - xl);
        Expr gy = (lb(x, yt, 0) - lb(x, yb, 0)) * per_pixel(yt - yb);
        Expr vx = amount * rel_x * gx, vy = amount * rel_y * gy;
        auto round = [](Expr e) { return floor(e * 256.0f + 0.5f) * (1.0f / 256.0f); };
        s(x, y) = {round(cos_r * vx - sin_r * vy), round(sin_r * vx + cos_r * vy)};

        // Level of detail per axis, from the derivatives of the shift (distort.h).
        Func lod("lod");
        lod(x, y) = ms_distort::lod(s, x, y, width, height);
        shift(x, y, c) = mux(c, {s(x, y)[0], s(x, y)[1], lod(x, y)[0], lod(x, y)[1]});

        // Largest level of detail and shift: per row, then over the rows.
        Func row("row");
        RDom rx(0, width, "rx"), ry(0, height, "ry");
        row(y) = {maximum(lod(rx, y)[0]), maximum(lod(rx, y)[1]), maximum(abs(s(rx, y)[0])),
                  maximum(abs(s(rx, y)[1]))};
        largest(c) = mux(c, {maximum(row(ry)[0]), maximum(row(ry)[1]), maximum(row(ry)[2]),
                             maximum(row(ry)[3])});

        ms::interleaved(lens);
        mask_value.dim(0).set_stride(Expr()); // without a mask: one value (stride 0)
        ms::interleaved(shift);
        largest.dim(0).set_bounds(0, 4);

        // Schedule.
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        ms_blur::schedule(boxes, gpu, 1);
        if (gpu) {
            s.compute_root().gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            shift.bound(c, 0, 4).reorder(c, x, y).unroll(c).gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            row.compute_root().gpu_tile(y, yo, yi, 64);
            largest.bound(c, 0, 4).gpu_single_thread();
        } else {
            s.compute_root().vectorize(x, 8).parallel(y);
            shift.bound(c, 0, 4).reorder(c, x, y).unroll(c).vectorize(x, 8).parallel(y);
            row.compute_root().parallel(y, 16);
            largest.bound(c, 0, 4);
        }
    }
};

// The reduced copies of the Source the Filter reads, in one image: level (nx, ny) is the
// mean of blocks of 2^nx x 2^ny pixels (an odd last row or column dropped at each halving),
// (W >> nx) x (H >> ny) pixels, at (level_offset(W, nx), level_offset(H, ny)). Levels up to
// levels_x - 1 and levels_y - 1; the output must be exactly as large as they need.
class DistortLevels : public Generator<DistortLevels> {
  public:
    Input<Buffer<float, 3>> source{"source"};
    Input<int> levels_x{"levels_x"}, levels_y{"levels_y"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        Expr width = source.width(), height = source.height();
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        const TailStrategy guard = TailStrategy::GuardWithIf;

        // Level 0 is the Source; along x, level n halves level n - 1, side by side (rows of
        // the Source); then along y, level n halves level n - 1 of every column of that. All
        // in the output (no image of Halide's own on the GPU, where it would be allocated at
        // every call). A level not needed is one pixel of level 0 written back unchanged: the
        // accesses stay inside the image (Halide checks them whatever the levels).
        output(x, y, c) = select(x < width && y < height,
                                 source(clamp(x, 0, width - 1), clamp(y, 0, height - 1), c), 0.0f);
        std::vector<RDom> rx, ry;
        for (int n = 1; n < MAX_LEVELS; ++n) {
            Expr used = n < levels_x;
            RDom r(0, select(used, max(width >> n, 1), 1), 0, select(used, height, 1),
                   "rx" + std::to_string(n));
            Expr to = select(used, level_offset(width, n), 0) + r.x;
            Expr from = select(used, level_offset(width, n - 1) + 2 * r.x, 0);
            output(to, r.y, c) = select(used, 0.5f * (output(from, r.y, c) + output(from + 1, r.y, c)),
                                        output(to, r.y, c));
            rx.push_back(r);
        }
        Expr all_width = output.width();
        for (int n = 1; n < MAX_LEVELS; ++n) {
            Expr used = n < levels_y;
            RDom r(0, select(used, all_width, 1), 0, select(used, max(height >> n, 1), 1),
                   "ry" + std::to_string(n));
            Expr to = select(used, level_offset(height, n), 0) + r.y;
            Expr from = select(used, level_offset(height, n - 1) + 2 * r.y, 0);
            output(r.x, to, c) = select(used, 0.5f * (output(r.x, from, c) + output(r.x, from + 1, c)),
                                        output(r.x, to, c));
            ry.push_back(r);
        }

        ms::interleaved(source);
        ms::interleaved(output);

        // Schedule: each level is a pass over its pixels (they only read the level before:
        // no race between them).
        output.bound(c, 0, 4).reorder(c, x, y).vectorize(c);
        if (gpu)
            output.gpu_tile(x, y, xo, yo, xi, yi, 16, 16, guard);
        else
            output.parallel(y, 16);
        RVar rxo("rxo"), ryo("ryo"), rxi("rxi"), ryi("ryi");
        for (int k = 0; k < 2 * (MAX_LEVELS - 1); ++k) {
            RDom &r = k < MAX_LEVELS - 1 ? rx[k] : ry[k - (MAX_LEVELS - 1)];
            Stage st = output.update(k);
            st.allow_race_conditions().reorder(c, r.x, r.y).vectorize(c);
            if (gpu)
                st.gpu_tile(r.x, r.y, rxo, ryo, rxi, ryi, 16, 16, guard);
            else
                st.parallel(r.y, 16);
        }
    }
};

// Output pixel p = Source at p + shift, bilinear, with the Wrap modes inside the crop. With
// Filter, it reads the reduced copies (DistortLevels) where the warp shrinks the image,
// blending two levels. Then the mask: mixed after the warp (Post-effect) or moved with it
// (Pre-effect).
class DistortWarp : public Generator<DistortWarp> {
  public:
    Input<Buffer<float, 3>> source{"source"};
    Input<Buffer<float, 3>> shift{"shift"}; // DistortShift
    Input<Buffer<float, 2>> mask_value{"mask_value"};
    Input<Buffer<float, 3>> levels{"levels"}; // DistortLevels; without Filter, the Source
    Input<int> filter{"filter"}, levels_x{"levels_x"}, levels_y{"levels_y"};
    Input<int> wrap_x{"wrap_x"}, wrap_y{"wrap_y"}; // 0 No, 1 Tile, 2 Reflect
    Input<float> crop_l{"crop_l"}, crop_r{"crop_r"}, crop_b{"crop_b"}, crop_t{"crop_t"};
    Input<int> has_mask{"has_mask"}, pre_effect{"pre_effect"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        Expr width = source.width(), height = source.height();
        Expr lo_x = crop_l, hi_x = cast<float>(width) - crop_r;
        Expr lo_y = crop_b, hi_y = cast<float>(height) - crop_t;
        Expr levels_width = levels.width() - 1, levels_height = levels.height() - 1;

        const Reader reader{Func(levels), width,  height,   levels_width, levels_height,
                            wrap_x,       wrap_y, lo_x,     hi_x,         lo_y,
                            hi_y,         filter, levels_x, levels_y};
        Expr sh_x = shift(x, y, 0), sh_y = shift(x, y, 1);
        Expr warped = reader.read(x, y, sh_x, sh_y, shift(x, y, 2), shift(x, y, 3), c);

        // The mask: at this pixel (Post-effect), or moved with the image (Pre-effect).
        Wrapped mx = wrap(cast<float>(x) + sh_x, 0.0f, cast<float>(width), select(wrap_x == 1, 1, 2));
        Wrapped my = wrap(cast<float>(y) + sh_y, 0.0f, cast<float>(height), select(wrap_y == 1, 1, 2));
        Expr ax = cast<int>(floor(mx.s)), ay = cast<int>(floor(my.s));
        Expr cx = select(ax + 1 < width, ax + 1, ax), cy = select(ay + 1 < height, ay + 1, ay);
        Expr fx = mx.s - cast<float>(ax), fy = my.s - cast<float>(ay);
        auto mv = [&](Expr px_, Expr py_) {
            return mask_value(clamp(px_, 0, width - 1), clamp(py_, 0, height - 1));
        };
        Expr moved = lerp(lerp(mv(ax, ay), mv(cx, ay), fx), lerp(mv(ax, cy), mv(cx, cy), fx), fy);
        moved = select(mx.inside && my.inside, moved, 0.0f);
        Expr m = select(has_mask == 0, 1.0f, pre_effect != 0, moved, mask_value(x, y));

        Expr src = source(x, y, c);
        output(x, y, c) = src + (warped - src) * m;

        ms::interleaved(source);
        ms::interleaved(shift);
        ms::interleaved(levels);
        ms::interleaved(output);
        mask_value.dim(0).set_stride(Expr()); // without a mask: one value (stride 0)

        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        output.bound(c, 0, 4).reorder(c, x, y).vectorize(c);
        if (get_target().has_gpu_feature())
            output.gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
        else
            output.parallel(y, 4);
    }
};

// MS_DistortBlur: the Source averaged along a segment of the shift v of each pixel (DistortShift
// at Amount 1): from p + (warp - blur) v to p + (warp + blur) v, `blur` half the Blur Amount.
// Along the segment's longer axis (major), one sample per pixel; across it (minor), the
// segment's point there:
//   - Subpixel: the major pixels the segment covers, widened by half a pixel each side, each
//     weighted by how much of it is covered; the minor point read bilinearly. A segment of
//     no length is then a bilinear warp.
//   - else: the major pixels from the start's (rounded) to the end's, all weighted alike; the
//     minor point of sample j of n at start + j (end - start) / n, rounded.
// With Wrap Reflect, a segment starting outside the crop starts at that point mirrored (and
// goes on the same way), and each sample is mirrored about the pixels' edges; Tile repeats,
// No reads transparent outside. The mask scales the shift (none where it is black).
class DistortBlur : public Generator<DistortBlur> {
  public:
    Input<Buffer<float, 3>> source{"source"};
    Input<Buffer<float, 3>> shift{"shift"}; // DistortShift (Amount 1)
    Input<Buffer<float, 2>> mask_value{"mask_value"};
    Input<float> blur{"blur"}, warp{"warp"};
    Input<int> subpixel{"subpixel"};
    Input<int> samples{"samples"};                 // at least the most samples of a pixel
    Input<int> wrap_x{"wrap_x"}, wrap_y{"wrap_y"}; // 0 No, 1 Tile, 2 Reflect
    Input<float> crop_l{"crop_l"}, crop_r{"crop_r"}, crop_b{"crop_b"}, crop_t{"crop_t"};
    Input<int> has_mask{"has_mask"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        Expr width = source.width(), height = source.height();
        Expr lo_x = crop_l, hi_x = cast<float>(width) - crop_r;
        Expr lo_y = crop_b, hi_y = cast<float>(height) - crop_t;
        const Reader reader{Func(source), width, height, width - 1, height - 1, wrap_x,  wrap_y,
                            lo_x,         hi_x,  lo_y,   hi_y,      Expr(0),    Expr(1), Expr(1)};

        // The segment, along its major axis (first sample, step +-1, count, weights' bounds,
        // total weight) and its minor (point at the first sample, per sample).
        Func line("line");
        {
            // (the mask scales the shift)
            Expr m = select(has_mask == 0, 1.0f, mask_value(x, y));
            Expr vx = m * shift(x, y, 0), vy = m * shift(x, y, 1);
            Expr hx = blur * vx, hy = blur * vy, cx = warp * vx, cy = warp * vy;
            // Reflect: the start brought inside (the end follows).
            Expr fx = cast<float>(x), fy = cast<float>(y);
            Expr start_x = select(wrap_x == 2, mirror(fx + cx - hx, lo_x, hi_x) - fx, cx - hx);
            Expr start_y = select(wrap_y == 2, mirror(fy + cy - hy, lo_y, hi_y) - fy, cy - hy);
            cx = start_x + hx;
            cy = start_y + hy;
            Expr along_x = abs(hx) >= abs(hy);
            Expr s0 = select(along_x, cx - hx, cy - hy), s1 = select(along_x, cx + hx, cy + hy);
            Expr m0 = select(along_x, cy - hy, cx - hx), m1 = select(along_x, cy + hy, cx + hx);
            // Subpixel.
            Expr lo = min(s0, s1) - 0.5f, hi = max(s0, s1) + 0.5f;
            Expr first_s = floor(lo + 0.5f);
            Expr slope = select(s1 != s0, (m1 - m0) / (s1 - s0), 0.0f);
            // Not.
            Expr a = floor(s0 + 0.5f), b = floor(s1 + 0.5f);
            Expr n = abs(b - a) + 1.0f;
            Expr sub = subpixel != 0;
            line(x, y) = {select(sub, first_s, a),
                          select(sub || b >= a, 1.0f, -1.0f),
                          select(sub, floor(hi + 0.5f) - first_s + 1.0f, n),
                          lo,
                          hi,
                          select(sub, hi - lo, n),
                          select(sub, m0 + (first_s - s0) * slope, m0),
                          select(sub, slope, (m1 - m0) / n),
                          select(along_x, 1.0f, 0.0f)};
        }

        // (only the pixel's samples: the rest skipped)
        RDom r(0, samples, "r");
        Func sum("sum");
        Expr first = line(x, y)[0], step = line(x, y)[1], count = line(x, y)[2];
        r.where(cast<float>(r) < count);
        Expr lo = line(x, y)[3], hi = line(x, y)[4];
        Expr minor0 = line(x, y)[6], minor_step = line(x, y)[7];
        Expr along_x = line(x, y)[8] != 0.0f;
        Expr j = cast<float>(r);
        Expr major = first + step * j;
        Expr minor = minor0 + minor_step * j;
        Expr weight = select(
            subpixel != 0, clamp(min(hi, major + 0.5f) - max(lo, major - 0.5f), 0.0f, 1.0f), 1.0f);
        minor = select(subpixel != 0, minor, floor(minor + 0.5f));
        Expr dx = select(along_x, major, minor), dy = select(along_x, minor, major);
        Expr sx = cast<float>(x) + dx, sy = cast<float>(y) + dy;
        Wrapped wx = wrap(sx, lo_x, hi_x, wrap_x), wy = wrap(sy, lo_y, hi_y, wrap_y);
        Expr rx = select(wrap_x == 2, reflect_pixels(sx, lo_x, hi_x), wx.s);
        Expr ry = select(wrap_y == 2, reflect_pixels(sy, lo_y, hi_y), wy.s);
        Expr value = select(wx.inside && wy.inside, reader.level(0, 0, rx, ry, c), 0.0f);
        sum(x, y, c) = 0.0f;
        sum(x, y, c) += weight * value;

        output(x, y, c) = sum(x, y, c) / line(x, y)[5];

        ms::interleaved(source);
        ms::interleaved(shift);
        ms::interleaved(output);
        mask_value.dim(0).set_stride(Expr()); // without a mask: one value (stride 0)

        // Schedule: per pixel, its segment, then its samples (the four channels together).
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        output.bound(c, 0, 4).reorder(c, x, y).unroll(c);
        if (get_target().has_gpu_feature()) {
            output.gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            sum.bound(c, 0, 4).compute_at(output, xi).reorder(c, x, y).unroll(c);
            sum.update().reorder(c, r, x, y).unroll(c);
            line.compute_at(output, xi);
        } else {
            output.parallel(y, 4);
            sum.bound(c, 0, 4).compute_at(output, x).reorder(c, x, y).vectorize(c);
            sum.update().reorder(c, r, x, y).vectorize(c);
            line.compute_at(output, x);
        }
    }
};

HALIDE_REGISTER_GENERATOR(DistortShift, ms_distort_shift)
HALIDE_REGISTER_GENERATOR(DistortLevels, ms_distort_levels)
HALIDE_REGISTER_GENERATOR(DistortWarp, ms_distort_warp)
HALIDE_REGISTER_GENERATOR(DistortBlur, ms_distort_blur)
