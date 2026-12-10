// Warping an image by a shift per pixel, as MS_Distort does (distort_generator.cpp), shared
// with the Emboss family's warps (emboss_generator.cpp): the level of detail of a shift
// field, the Wrap modes inside a crop, and the bilinear sample of the reduced copies (the
// Filter's levels, DistortLevels).

#pragma once

#include "Halide.h"

namespace ms_distort {

using namespace Halide;

constexpr int MAX_LEVELS = 16; // reduced copies per axis, at most (2^15 pixels)

// Level of detail for a footprint of d pixels: log2 with a linear step between powers of
// two (level n at d = 2^n), 0 below 1. Exact: from the float's exponent and mantissa.
inline Expr fast_log2(Expr d) {
    Expr bits = reinterpret<int>(d);
    Expr exponent = (bits >> 23) - 127;
    Expr mantissa = reinterpret<float>((bits & 0x7fffff) | 0x3f800000); // in [1, 2)
    return select(d <= 1.0f, 0.0f, cast<float>(exponent) + mantissa - 1.0f);
}

// How fast the shift changes along one axis: its two components combined as max + min / 2.
inline Expr footprint(Expr a, Expr b) {
    a = abs(a);
    b = abs(b);
    return max(a, b) + 0.5f * min(a, b);
}

// 2^-n, exactly: GPU code is compiled with fast math, where x / 2^n can be a bit off (and a
// bit off moves a shift rounded to 1/256 pixel). Divisions by powers of two are written as
// products with this.
inline Expr inverse_power_of_two(Expr n) { return reinterpret<float>((127 - n) << 23); }

// Where level n starts along an axis of `length` pixels, in the image of all the levels.
inline Expr level_offset(Expr length, Expr n) {
    Expr o = 0;
    for (int k = 0; k < MAX_LEVELS - 1; ++k)
        o += select(k < n, length >> k, 0);
    return o;
}

// The level of detail per axis of shift field `s` (a Tuple of its x and y, pixels) at (x, y)
// of a width x height image, from its derivatives (central differences, one-sided at the
// borders).
inline Tuple lod(Func s, Expr x, Expr y, Expr width, Expr height) {
    Expr xl = max(x - 1, 0), xr = min(x + 1, width - 1);
    Expr yb = max(y - 1, 0), yt = min(y + 1, height - 1);
    Expr hx = select(xr - xl == 2, 0.5f, 1.0f), hy = select(yt - yb == 2, 0.5f, 1.0f);
    return {
        fast_log2(footprint((s(xr, y)[0] - s(xl, y)[0]) * hx, (s(xr, y)[1] - s(xl, y)[1]) * hx)),
        fast_log2(footprint((s(x, yt)[0] - s(x, yb)[0]) * hy, (s(x, yt)[1] - s(x, yb)[1]) * hy))};
}

// Coordinate s brought inside [lo, hi) with the wrap mode: Tile repeats the pixels, Reflect
// mirrors them about lo and hi. `inside`: false if nothing can be read there (Wrap No, more
// than a pixel outside, or nothing left by the crop).
struct Wrapped {
    Expr s, inside;
};
inline Wrapped wrap(Expr s, Expr lo, Expr hi, Expr mode) {
    Expr n = hi - lo;
    auto mod = [](Expr a, Expr b) { return a - b * floor(a / b); };
    Expr tile = lo + mod(s - lo, n);
    Expr reflect = lo + mod(s - lo, 2.0f * n);
    reflect = select(reflect > hi, 2.0f * hi - reflect, reflect);
    reflect = min(reflect, hi - 1.0f);
    Expr no = s > lo - 1.0f && s < hi;
    return {select(mode == 0, s, mode == 1, tile, reflect), n > 0 && (mode != 0 || no)};
}

// Coordinate s mirrored about lo and hi into [lo, hi] (Reflect without the clamp of wrap).
inline Expr mirror(Expr s, Expr lo, Expr hi) {
    Expr n = hi - lo;
    Expr t = s - lo;
    t = t - 2.0f * n * floor(t / (2.0f * n));
    return lo + select(t > n, 2.0f * n - t, t);
}

// The same about the pixels' outer edges (lo - 1/2 and hi - 1/2, pixel i centred at i): pixel
// lo - 1 reads lo, hi reads hi - 1.
inline Expr reflect_pixels(Expr s, Expr lo, Expr hi) { return mirror(s + 0.5f, lo, hi) - 0.5f; }

// Pixel read for index i of a level `length` pixels long whose pixels cover 2^n Source
// pixels (the crop [lo_s, hi_s) in Source pixels); -1 for transparent (Wrap No).
inline Expr tap(Expr i, Expr length, Expr n, Expr lo_s, Expr hi_s, Expr mode) {
    Expr lo = cast<int>(ceil(lo_s * inverse_power_of_two(n)));
    Expr hi = min(cast<int>(floor(hi_s * inverse_power_of_two(n))), length);
    hi = max(hi, lo + 1);
    Expr outside = select(mode == 0, -1, mode == 1, select(i < lo, i + (hi - lo), i - (hi - lo)),
                          select(i < lo, lo, hi - 1));
    return select(i >= lo && i < hi, i, outside);
}

// What a warp reads: the levels (DistortLevels; without the Filter, the Source alone) of a
// width x height Source, the Wrap modes (0 No, 1 Tile, 2 Reflect), the crop (pixels of the
// Source kept: [lo_x, hi_x) x [lo_y, hi_y)), the Filter and the levels made.
struct Reader {
    Func levels;
    Expr width, height, levels_width, levels_height; // (levels' last pixels)
    Expr wrap_x, wrap_y, lo_x, hi_x, lo_y, hi_y;
    Expr filter, levels_x, levels_y;

    // Bilinear sample of level (nx, ny) at Source position (sx, sy), channel c.
    Expr level(Expr nx, Expr ny, Expr sx, Expr sy, Expr c) const {
        Expr w = width >> nx, h = height >> ny;
        Expr ox = level_offset(width, nx), oy = level_offset(height, ny);
        Expr qx = (sx + 0.5f) * inverse_power_of_two(nx) - 0.5f;
        Expr qy = (sy + 0.5f) * inverse_power_of_two(ny) - 0.5f;
        Expr fx = floor(qx), fy = floor(qy);
        Expr ix = cast<int>(fx), iy = cast<int>(fy);
        Expr sum = 0.0f;
        for (int j = 0; j < 2; ++j) {
            Expr wy = j == 0 ? 1.0f - (qy - fy) : qy - fy;
            Expr ty = tap(iy + j, h, ny, lo_y, hi_y, wrap_y);
            for (int i = 0; i < 2; ++i) {
                Expr wx = i == 0 ? 1.0f - (qx - fx) : qx - fx;
                Expr tx = tap(ix + i, w, nx, lo_x, hi_x, wrap_x);
                Expr value =
                    levels(clamp(ox + tx, 0, levels_width), clamp(oy + ty, 0, levels_height), c);
                sum += select(tx >= 0 && ty >= 0, wx * wy * value, 0.0f);
            }
        }
        return sum;
    }

    // The Source read at (x + shift_x, y + shift_y), channel c, with the levels of detail
    // (lod_x, lod_y) of the shift there (the Filter: levels below and above, blended by the
    // fraction of the larger level); 0 where nothing can be read.
    Expr read(Expr x, Expr y, Expr shift_x, Expr shift_y, Expr lod_x, Expr lod_y, Expr c) const {
        Wrapped px = wrap(cast<float>(x) + shift_x, lo_x, hi_x, wrap_x);
        Wrapped py = wrap(cast<float>(y) + shift_y, lo_y, hi_y, wrap_y);
        return select(px.inside && py.inside, read_at(px.s, py.s, lod_x, lod_y, c), 0.0f);
    }

    // The same at Source position (sx, sy) already brought inside by the caller (its pixels
    // past the edges read as the Wrap modes say).
    Expr read_at(Expr sx, Expr sy, Expr lod_x, Expr lod_y, Expr c) const {
        Expr lx = select(filter != 0, min(lod_x, cast<float>(levels_x - 1)), 0.0f);
        Expr ly = select(filter != 0, min(lod_y, cast<float>(levels_y - 1)), 0.0f);
        Expr nx0 = cast<int>(floor(lx)), ny0 = cast<int>(floor(ly));
        Expr nx1 = cast<int>(ceil(lx)), ny1 = cast<int>(ceil(ly));
        Expr f = select(lx >= ly, lx - cast<float>(nx0), ly - cast<float>(ny0));
        return (1.0f - f) * level(nx0, ny0, sx, sy, c) +
               select(f > 0, f * level(nx1, ny1, sx, sy, c), 0.0f);
    }
};

// A segment of Source positions to average (MS_DistortBlur's blur, MS_Shake's motion blur):
// from (fx, fy) + (cx, cy) - (hx, hy) to + (hx, hy), Reflect bringing its start inside (the
// end follows). Along its major axis: the first sample, the step (+-1), the count, the
// weights' bounds and their total; along its minor: the offset at the first sample and per
// sample; then 1 along x, 0 along y. Subpixel: unit samples weighted by their overlap with the
// segment widened by half a pixel, the minor axis read between pixels; else the pixels from
// the rounded start to the rounded end, each weighing 1.
inline Tuple segment(Expr fx, Expr fy, Expr cx, Expr cy, Expr hx, Expr hy, Expr subpixel,
                     const Reader &reader) {
    Expr start_x =
        select(reader.wrap_x == 2, mirror(fx + cx - hx, reader.lo_x, reader.hi_x) - fx, cx - hx);
    Expr start_y =
        select(reader.wrap_y == 2, mirror(fy + cy - hy, reader.lo_y, reader.hi_y) - fy, cy - hy);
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
    return {select(sub, first_s, a),
            select(sub || b >= a, 1.0f, -1.0f),
            select(sub, floor(hi + 0.5f) - first_s + 1.0f, n),
            lo,
            hi,
            select(sub, hi - lo, n),
            select(sub, m0 + (first_s - s0) * slope, m0),
            select(sub, slope, (m1 - m0) / n),
            select(along_x, 1.0f, 0.0f)};
}

// Sample j of segment `line` (its values at the pixel, as `segment` gives them): its weight.
inline Expr segment_weight(const std::vector<Expr> &line, Expr j, Expr subpixel) {
    Expr major = line[0] + line[1] * j;
    return select(subpixel != 0,
                  clamp(min(line[4], major + 0.5f) - max(line[3], major - 0.5f), 0.0f, 1.0f), 1.0f);
}

// The same: the Source there for pixel (fx, fy), channel c (0 where nothing can be read);
// Reflect mirrors about the pixels' edges (reflect_pixels), or with `centres` as `wrap` does.
inline Expr segment_read(const std::vector<Expr> &line, Expr j, Expr fx, Expr fy, Expr c,
                         Expr subpixel, const Reader &reader,
                         Expr centres = Internal::const_false()) {
    Expr major = line[0] + line[1] * j;
    Expr minor = line[6] + line[7] * j;
    Expr along_x = line[8] != 0.0f;
    minor = select(subpixel != 0, minor, floor(minor + 0.5f));
    Expr dx = select(along_x, major, minor), dy = select(along_x, minor, major);
    Expr sx = fx + dx, sy = fy + dy;
    Wrapped wx = wrap(sx, reader.lo_x, reader.hi_x, reader.wrap_x);
    Wrapped wy = wrap(sy, reader.lo_y, reader.hi_y, reader.wrap_y);
    Expr rx =
        select(reader.wrap_x == 2 && !centres, reflect_pixels(sx, reader.lo_x, reader.hi_x), wx.s);
    Expr ry =
        select(reader.wrap_y == 2 && !centres, reflect_pixels(sy, reader.lo_y, reader.hi_y), wy.s);
    return select(wx.inside && wy.inside, reader.level(0, 0, rx, ry, c), 0.0f);
}

} // namespace ms_distort
