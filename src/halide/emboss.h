// The Emboss effects' bumps and lighting (emboss_generator.cpp): MS_Emboss, MS_EmbossShiny.
//
// The bumps: the luma of the Bumps input (else the Source's), less Bumps Threshold (at least
// 0; none at 0: negative bumps kept), x the mask value, blurred by Bumps Smooth (3 boxes,
// blur.h). Their slope: central differences (2 pixels apart), at the borders twice the
// one-sided one. The light: the Light Dir point's offset (dx, dy) from the frame's centre,
// pixels, y up.

#pragma once

#include "Halide.h"
#include "blur.h"
#include "mask.h"

namespace ms_emboss {

using namespace Halide;

// What the bumps are made with (all pixels).
struct BumpSettings {
    Expr threshold;
    Expr nx, ny, fx, fy; // Bumps Smooth's total radii: whole pixels, fraction
};

// The bumps (one channel, c ignored) of heights `h` (x, y) through `mask` (mask value, 2D),
// x `scale`.
inline Func bumps_of(Func h, Func mask, const BumpSettings &s, Expr scale, Expr width, Expr height,
                     bool gpu, std::vector<ms_blur::Box> &boxes) {
    Var x("x"), y("y"), c("c");
    Func raw("bumps_raw");
    Expr l = h(x, y);
    l = select(s.threshold > 0.0f, max(l - s.threshold, 0.0f), l);
    raw(x, y, c) = scale * l * mask(x, y);
    return ms_blur::blur3_subpixel(raw, s.nx, s.fx, s.nx, s.ny, s.fy, s.ny, Expr(0), width, height,
                                   gpu, "bumps", boxes);
}

// The bumps of the luma of `bumps_rgba` (RGBA).
inline Func bumps(Func bumps_rgba, Func mask, const BumpSettings &s, Expr width, Expr height,
                  bool gpu, std::vector<ms_blur::Box> &boxes) {
    Var x("x"), y("y");
    Func l("bumps_luma");
    l(x, y) = ms_mask::luma(bumps_rgba, x, y);
    return bumps_of(l, mask, s, 1.0f, width, height, gpu, boxes);
}

// The bumps' slope at (x, y): along x and along y (up).
inline std::pair<Expr, Expr> slope(Func b, Expr x, Expr y, Expr width, Expr height) {
    auto at = [&](Expr u, Expr v) { return b(clamp(u, 0, width - 1), clamp(v, 0, height - 1), 0); };
    auto diff = [&](Expr lo, Expr mid, Expr hi, Expr i, Expr n) {
        // (one pixel past an end: extended along the line through the last two)
        return select(i == 0, 2.0f * (hi - mid), i == n - 1, 2.0f * (mid - lo), hi - lo);
    };
    Expr gx = diff(at(x - 1, y), at(x, y), at(x + 1, y), x, width);
    Expr gy = diff(at(x, y - 1), at(x, y), at(x, y + 1), y, height);
    return {gx, gy};
}

// The shiny light of slope (gx, gy) (MS_EmbossShiny's, from the surface's normal): n =
// normalize(-k gx, -k gy, 1), the light l = normalize(dx, dy, lz); `diffuse` max(n.l, 0) and
// Phong's highlight towards the viewer (0, 0, 1): max(2 (n.l) n_z - l_z, 0)^exponent.
struct Shiny {
    Expr diffuse, highlight;
};
inline Shiny shiny(Expr gx, Expr gy, Expr k, Expr dx, Expr dy, Expr lz, Expr exponent) {
    Expr nxv = -k * gx, nyv = -k * gy;
    Expr inv_n = 1.0f / sqrt(nxv * nxv + nyv * nyv + 1.0f);
    Expr inv_l = 1.0f / sqrt(dx * dx + dy * dy + lz * lz);
    Expr ndl = (nxv * dx + nyv * dy + lz) * inv_n * inv_l;
    Expr reflected = max(2.0f * ndl * inv_n - lz * inv_l, 0.0f);
    return {max(ndl, 0.0f), pow(reflected, exponent)};
}

} // namespace ms_emboss
