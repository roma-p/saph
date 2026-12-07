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

// The bumps (one channel, c ignored) of `bumps` (RGBA) through `mask` (mask value, 2D).
inline Func bumps(Func bumps_rgba, Func mask, const BumpSettings &s, Expr width, Expr height,
                  bool gpu, std::vector<ms_blur::Box> &boxes) {
    Var x("x"), y("y"), c("c");
    Func raw("bumps_raw");
    Expr l = ms_mask::luma(bumps_rgba, x, y);
    l = select(s.threshold > 0.0f, max(l - s.threshold, 0.0f), l);
    raw(x, y, c) = l * mask(x, y);
    return ms_blur::blur3_subpixel(raw, s.nx, s.fx, s.nx, s.ny, s.fy, s.ny, Expr(0), width, height,
                                   gpu, "bumps", boxes);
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

} // namespace ms_emboss
