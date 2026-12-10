// The elements of the glare effects (Glare, Lens Flare): one element's value at an offset
// from its centre, from its row of the style (glare_layout.h).

#pragma once

#include <functional>
#include <vector>

#include "Halide.h"
#include "glare_layout.h"
#include "lensflare_draws.h"
#include "lensflare_noise_layout.h"
#include "noise.h"

namespace ms_glare {

using namespace Halide;

const float PI = 3.14159265358979f;

inline Expr smoothstep(Expr t) {
    t = clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// erf(x), Abramowitz and Stegun 7.1.26 (error 1.5e-7).
inline Expr erf_approx(Expr v) {
    Expr a = abs(v);
    Expr t = 1.0f / (1.0f + 0.3275911f * a);
    Expr p = ((((1.061405429f * t - 1.453152027f) * t + 1.421413741f) * t - 0.284496736f) * t +
              0.254829592f) *
             t;
    Expr r = 1.0f - p * exp(-a * a);
    return select(v < 0.0f, -r, r);
}

// Lens Flare's waves and noise: v (0..1) thresholded by a width w (1: all of it) and a
// softness s (0: hard), w + (v + w - 1) / s, within 0..1.
inline Expr threshold(Expr v, Expr w, Expr s) {
    return select(s > 0.0f, clamp(w + (v + w - 1.0f) / select(s > 0.0f, s, 1.0f), 0.0f, 1.0f),
                  select(v + w - 1.0f > 0.0f, 1.0f, 0.0f));
}

// A band's edge at distance d (pixels) outside it.
inline Expr band_edge(Expr d) { return 1.0f - smoothstep((d + 0.35f) / 2.2f); }

// Field i of element e (both may be computed; read clamped: Halide's bounds of computed
// fields would be unbounded).
using Field = std::function<Expr(Expr, Expr)>;

// The noises around element e at u (0..1 across its sector, sector_u; Lens Flare) or at the angle
// th (radians, -pi..pi; Glare): which 0, the radius noise (0..1), which 1, noise_brightness's
// thresholded noise.
using Angular = std::function<Expr(int, Expr, Expr, Expr)>;

// The noises around noisy elements (lensflare_style.c ms_lens_polar_noises), for each noise
// slot e of `nf` (a row of fields) at NOISE_ANGLES places: which 0, the radius noise (0..1),
// which 1, noise_brightness's, thresholded and averaged over blur_theta_map x the sector.
// `angular` reads them for an element, its slot `slot_of(element)`, linearly between the
// places; noises, thresholded and (lens) sums to schedule.
//  - lens (Lens Flare): a periodic quadratic B-spline across the sector of the draws of CELLS
//    cells (cell p's draw p + the seed, lensflare_noise_draws.c, centred on the cell); octave k
//    2^k x the cells, 0.5^k x the weight (the weights summing to 1), its own draws;
//    noise_brightness's draws read between their layers (the boil: GLARE_NB_ZX, ZY, x 2^k,
//    bilinear); no cell: octave 0 the spline read at its start (draws seed - 1 and seed,
//    between the layers likewise), the others the constant FLAT (their part). Places across
//    the sector; blur_theta_map a
//    triangle of half-width 0.21 x it (two boxes, from running sums).
//  - else (Glare): MillSaph's fbm read around a circle of radius CELLS at SEED, FLAT x it +
//    its mean; places a turn from -pi; blur_theta_map NOISE_TAPS places averaged.
const int NOISE_ANGLES = 4096, NOISE_TAPS = 24, NOISE_OCTAVES = 8;
struct PolarNoises {
    Var i{"i"}, e{"e"}, which{"which"};
    Func raw{"raw"}, thresholded{"thresholded"}, noises{"noises"}, draws{"draws"}, index{"index"};
    Func sums{"noise_sums"}, boxed{"noise_boxed"}, sums2{"noise_sums2"};
    Func map{"angular_map"}; // (Lens Flare) what is averaged: the noise, or the waves with it
    Angular angular;
};

inline Expr sector_waves(const Field &field, Expr e, Expr u, Expr v);

// The draw n of a noise (which 0: radius, 1: brightness), octave k, boil layer (lx, ly).
// (`index`: (field 0 draw 0's place / 1 count / 2 first draw, lx - LX0, ly - LY0, which x
// OCTAVES + octave), from lensflare_noise_layout.h's index)
inline Expr noise_draw(const Func &table, const Func &index, Expr which, Expr k, Expr lx, Expr ly,
                       Expr n) {
    const int OCTAVES = MS_NOISE_OCTAVES, LX0 = MS_NOISE_LX0, NX = MS_NOISE_NX;
    const int LY0 = MS_NOISE_LY0, NY = MS_NOISE_NY, COUNT = MS_NOISE_COUNT;
    Expr x = lx - LX0, y = ly - LY0;
    Expr inside = x >= 0 && x < NX && y >= 0 && y < NY && k < OCTAVES;
    Expr slot = which * OCTAVES + min(k, OCTAVES - 1);
    Expr cx = clamp(x, 0, NX - 1), cy = clamp(y, 0, NY - 1);
    Expr start = index(0, cx, cy, slot), count = select(inside, index(1, cx, cy, slot), 0);
    Expr first = index(2, cx, cy, slot);
    Expr own = ms_noise::uniform(ms_noise::hash3(n, which * 64 + k, lx * 4096 + ly + 1234567));
    return select(n >= first && n < count, table(clamp(start + n, 0, COUNT - 1)), own);
}

// lens: Lens Flare's, reading the reference's measured draws from `words`
// (lensflare_noise_layout.h's 32-bit words, an input of the kernel).
// (`slots`: how many noise slots there are, GLARE_MAX_ELEMENTS when undefined)
inline void polar_noises(PolarNoises &p, const Field &nf, std::function<Expr(Expr)> slot_of,
                         bool lens, Func words = Func(), Expr slots = Expr()) {
    const int ANGLES = NOISE_ANGLES, TAPS = NOISE_TAPS;
    Var i = p.i, e = p.e, which = p.which;
    auto field_of = [&](int rn, int nb) { return select(which == 0, nf(rn, e), nf(nb, e)); };
    Expr cells = field_of(GLARE_RN_CELLS, GLARE_NB_CELLS);
    Expr octaves = clamp(cast<int>(field_of(GLARE_RN_OCTAVES, GLARE_NB_OCTAVES)), 1, NOISE_OCTAVES);
    if (lens) {
        {
            Var n("n"), f("f"), ix("ix"), iy("iy"), is("is");
            // (draw n: the low or high half of word INDEX_WORDS + n / 2)
            Expr half = (words(MS_NOISE_INDEX_WORDS + n / 2) >> cast<uint32_t>(16 * (n % 2))) &
                        cast<uint32_t>(0xffff);
            p.draws(n) = cast<float>(half) * (1.0f / 65535.0f);
            p.index(f, ix, iy, is) = cast<int>(
                reinterpret<int32_t>(words(f + 3 * (ix + MS_NOISE_NX * (iy + MS_NOISE_NY * is)))));
        }
        Expr u = (cast<float>(i) + 0.5f) / ANGLES;
        Expr seed = cast<int>(field_of(GLARE_RN_SEED, GLARE_NB_SEED));
        RDom o(0, NOISE_OCTAVES, "noise_octave");
        o.where(o < octaves);
        // (octave o's draws read at 2^o x the boil's position)
        Expr zx = select(which == 1, nf(GLARE_NB_ZX, e), 0.0f) * cast<float>(1 << o);
        Expr zy = select(which == 1, nf(GLARE_NB_ZY, e), 0.0f) * cast<float>(1 << o);
        Expr lx = cast<int>(floor(zx)), ly = cast<int>(floor(zy));
        Expr fx = zx - cast<float>(lx), fy = zy - cast<float>(ly);
        // (octave o: K = cells x 2^o cells across the sector, x = u K; with y = x - 1,
        // j = floor(y), t = y - j: controls j, j + 1, j + 2 (modulo K) weighted (1 - t)^2 / 2,
        // 1/2 + t - t^2, t^2 / 2)
        Expr K = max(cast<int>(cells) << o, 1);
        Expr y = u * cast<float>(K) - 1.0f;
        Expr j = cast<int>(floor(y)), t = y - floor(y);
        auto control = [&](Expr m) {
            Expr q = m % K + seed; // (Halide's %: 0 .. K - 1)
            auto at = [&](int ax, int ay) {
                return noise_draw(p.draws, p.index, which, o, lx + ax, ly + ay, q);
            };
            return (at(0, 0) * (1.0f - fx) + at(1, 0) * fx) * (1.0f - fy) +
                   (at(0, 1) * (1.0f - fx) + at(1, 1) * fx) * fy;
        };
        Expr spline = 0.5f * (1.0f - t) * (1.0f - t) * control(j) +
                      (0.5f + t - t * t) * control(j + 1) + 0.5f * t * t * control(j + 2);
        // (weights 0.5^o / (2 (1 - 0.5^octaves)))
        Expr weight = pow(0.5f, cast<float>(o)) / (2.0f * (1.0f - pow(0.5f, cast<float>(octaves))));
        // No cell: octave 0 the spline read at its start, (draw seed - 1 + draw seed) / 2,
        // between the layers like the controls; the other octaves' part in FLAT
        Expr bz_x = select(which == 1, nf(GLARE_NB_ZX, e), 0.0f);
        Expr bz_y = select(which == 1, nf(GLARE_NB_ZY, e), 0.0f);
        Expr bx = cast<int>(floor(bz_x)), by = cast<int>(floor(bz_y));
        Expr gx = bz_x - floor(bz_x), gy = bz_y - floor(bz_y);
        auto start_at = [&](int ax, int ay) {
            return 0.5f * (noise_draw(p.draws, p.index, which, 0, bx + ax, by + ay, seed - 1) +
                           noise_draw(p.draws, p.index, which, 0, bx + ax, by + ay, seed));
        };
        Expr flat0 = (start_at(0, 0) * (1.0f - gx) + start_at(1, 0) * gx) * (1.0f - gy) +
                     (start_at(0, 1) * (1.0f - gx) + start_at(1, 1) * gx) * gy;
        Expr weight0 = 1.0f / (2.0f * (1.0f - pow(0.5f, cast<float>(octaves))));
        p.raw(i, e, which) =
            select(cells < 1.0f, field_of(GLARE_RN_FLAT, GLARE_NB_FLAT) + weight0 * flat0,
                   sum(weight * spline, "noise_octave_sum"));
    } else {
        Expr at = -PI + (cast<float>(i) + 0.5f) * (2.0f * PI / ANGLES);
        auto around = [&](int rho, int seed, int octs, int scale, float mean, float shift) {
            Expr n =
                ms_noise::fbm(cos(at) * nf(rho, e) + shift, sin(at) * nf(rho, e) + 3.3f,
                              nf(seed, e), nf(octs, e), 0.43f, 8, "octave" + std::to_string(rho));
            return clamp(mean + nf(scale, e) * n, 0.0f, 1.0f);
        };
        p.raw(i, e, which) = select(
            which == 0,
            around(GLARE_RN_CELLS, GLARE_RN_SEED, GLARE_RN_OCTAVES, GLARE_RN_FLAT, 0.39f, 11.1f),
            around(GLARE_NB_CELLS, GLARE_NB_SEED, GLARE_NB_OCTAVES, GLARE_NB_FLAT, 0.5f, 7.7f));
    }
    p.thresholded(i, e) = threshold(p.raw(i, e, 1), nf(GLARE_NB_WIDTH, e), nf(GLARE_NB_SOFT, e));
    Func map = p.map;
    if (lens) {
        // (GLARE_WAVE_BLUR: the waves at the place, with the noise as GLARE_WAVE_NOISE says,
        // averaged below as the noise alone otherwise; the element then x this map alone)
        Expr v = (cast<float>(i) + 0.5f) / ANGLES;
        Expr waves = sector_waves(nf, e, v, v), nb = nf(GLARE_NB, e), t = p.thresholded(i, e);
        Expr mode = nf(GLARE_WAVE_NOISE, e);
        Expr with_noise = select(mode == 1.0f, waves + nb * t, mode == 2.0f,
                                 waves * (1.0f + nb * (t - 0.5f)), waves * nb * t);
        map(i, e) = select(nf(GLARE_WAVE_BLUR, e) == 0.0f, t, nb == 0.0f, waves, with_noise);
    } else {
        map(i, e) = p.thresholded(i, e);
    }
    Expr blur = nf(GLARE_NB_BLUR, e);
    Expr averaged;
    if (lens) {
        // (a triangle of half-width 0.21 blur x the places: a box of that width twice, from
        // running sums S(k) of the places before k, S(k + ANGLES) = S(k) + the total, read
        // linearly between the places)
        Expr width = 0.21f * blur * ANGLES;
        auto box = [&](Func &sums, Func in, const std::string &name) {
            sums(i, e) = 0.0f;
            RDom r(1, ANGLES, name);
            sums(r, e) = sums(r - 1, e) + in(r - 1, e);
            auto S = [&](Expr x) {
                Expr k = cast<int>(floor(x)), f = x - floor(x);
                Expr m = k % ANGLES;
                return sums(m, e) + cast<float>(k / ANGLES) * sums(ANGLES, e) + f * in(m, e);
            };
            Expr c = cast<float>(i) + 0.5f;
            return select(width > 1.0f, (S(c + width * 0.5f) - S(c - width * 0.5f)) / width,
                          in(i, e));
        };
        p.boxed(i, e) = box(p.sums, map, "noise_place");
        averaged = box(p.sums2, p.boxed, "noise_place2");
    } else {
        RDom tap(0, TAPS, "tap");
        Expr step = cast<int>(round(blur * ANGLES * ((cast<float>(tap) + 0.5f) / TAPS - 0.5f)));
        averaged =
            select(blur > 0.0f, sum(p.thresholded((i + step + 4 * ANGLES) % ANGLES, e)) / TAPS,
                   p.thresholded(i, e));
    }
    p.noises(i, e, which) = select(which == 0, p.raw(i, e, 0), averaged);
    Func noises = p.noises;
    // (Lens Flare: in each of the sector's repeats, GLARE_NOISE_REPEATS)
    Expr last_slot = slots.defined() ? slots - 1 : Expr(GLARE_MAX_ELEMENTS - 1);
    p.angular = [noises, slot_of, lens, nf, ANGLES, last_slot](int k, Expr u, Expr th, Expr el) {
        Func n = noises;
        Expr row = clamp(slot_of(el), 0, last_slot);
        Expr ur = u * max(nf(GLARE_NOISE_REPEATS, row), 1.0f);
        Expr t =
            lens ? (ur - floor(ur)) * ANGLES - 0.5f : (th + PI) * (ANGLES / (2.0f * PI)) - 0.5f;
        Expr t0 = floor(t), w = t - t0;
        Expr i0 = (cast<int>(t0) + ANGLES) % ANGLES, i1 = (i0 + 1) % ANGLES;
        return n(i0, row, k) * (1.0f - w) + n(i1, row, k) * w;
    };
}

// Element e's stops_profile at radius r, channel c, read from a table (Lens Flare,
// lensflare_generator.cpp): the same profile, interpolated.
using Profile = std::function<Expr(Expr, Expr, Expr)>;

// Lens Flare's rays' streaks: element e's factor at t, the offset across one of its lines / the
// line's width (the same on each line, along all of it).
using Streaks = std::function<Expr(Expr, Expr)>;

// Element e's constants (FRAME_*: the cosines and sines of its angles), from the row alone.
enum { FRAME_SHIFT_C, FRAME_SHIFT_S, FRAME_ROT_C, FRAME_ROT_S, FRAME_UNTURNED_C, FRAME_UNTURNED_S,
       FRAME_SIDE, FRAME_FIELDS };
inline std::vector<Expr> frame_constants(const Field &field, Expr e) {
    auto f = [&](int i) { return field(i, e); };
    Expr rot = f(GLARE_ROTATE), u_rot = rot - f(GLARE_UNTURN);
    return {cos(f(GLARE_SHIFT_DIR)), sin(f(GLARE_SHIFT_DIR)), cos(rot), sin(rot), cos(u_rot),
            sin(u_rot), cos(PI / max(f(GLARE_SIDES), 3.0f))};
}

// ray_line's value k for line j of element e, frame_constants' value k for element e, read
// from tables (Lens Flare, lensflare_generator.cpp): the same, once a render, not at each
// pixel; most_lines: the most lines of the rows (GLARE_MAX_LINES at most), the rays' loop's.
struct Tables {
    std::function<Expr(int, Expr, Expr)> lines;
    std::function<Expr(int, Expr)> frame;
    Expr most_lines;
};

// Element e's frame at offset (dx, dy) (pixels, y up) from its centre: the offset scaled,
// turned and stretched (ex, ey: r0, th), its angle without the stretch (sectors, waves, the
// rays' width), the radius its band is cut at.
// What a part of Lens Flare's draw draws (glare_layout.h GLARE_PART_*), or any element (-1):
// `kind`, the elements' kind when they all have it, their value alone computed (-1: any, every
// kind's value computed for the one kept); `bare`, without the options ElementFrame::pick tests
// (those left out: ms_lensflare.c row_part sorts the rows); `sector`, bare stops with their
// sector.
struct Part {
    int kind = -1;
    bool bare = false, sector = false;
};
inline Part part_of(int part) {
    switch (part) {
    case GLARE_PART_BARE_STOPS:
        return {GLARE_STOPS, true, false};
    case GLARE_PART_SECTOR_STOPS:
        return {GLARE_STOPS, true, true};
    case GLARE_PART_BARE_RAYS:
        return {GLARE_RAYS, true, false};
    default:
        return {part, false, false};
    }
}

struct ElementFrame {
    Expr rot, cr, sr, turned;
    Expr sx, sy, qx, qy; // scaled by the stretch (Glare); by rel_width, rel_height (Lens Flare)
    Expr ax, ay;         // scaled without the stretch
    Expr r0, th, angle, clip_r;
    Expr side; // cos(pi / the polygon's sides)
    // (Lens Flare) a bare part's element (Part: none of the options pick() tests, each left
    // out), else any element's
    bool bare = false;
    Expr pick(Expr option, Expr value, Expr otherwise) const {
        return bare ? otherwise : select(option, value, otherwise);
    }
};

inline ElementFrame element_frame(const Field &field, Expr dx, Expr dy, Expr e,
                                  const Tables *tables = nullptr, Part part = Part()) {
    auto f = [&](int i) { return field(i, e); };
    std::vector<Expr> computed;
    if (!tables)
        computed = frame_constants(field, e);
    auto constant = [&](int k) { return tables ? tables->frame(k, e) : computed[k]; };
    ElementFrame m;
    m.bare = part.bare;
    Expr kind = f(GLARE_KIND);
    // (Lens Flare's shift_edge s: the shape's radius on the screen x s cos(a) + sqrt(1 - s^2
    // sin^2(a)), a the pixel's angle from the shift's direction (in rel_width, rel_height's
    // frame): each radius r a circle centred s r along it at stretch 1, and the same factor on
    // the stretched shape (rings at stretches 0.5 to 2, s 0.3 to 0.7, with stretch_distort))
    Expr s_e = f(GLARE_SHIFT_EDGE), s_c = constant(FRAME_SHIFT_C), s_s = constant(FRAME_SHIFT_S);
    Expr s_qx = dx / max(f(GLARE_REL_X), 1e-6f), s_qy = dy / max(f(GLARE_REL_Y), 1e-6f);
    Expr s_len = sqrt(s_qx * s_qx + s_qy * s_qy);
    Expr s_cos = select(s_len > 0.0f, (s_qx * s_c + s_qy * s_s) / max(s_len, 1e-12f), 0.0f);
    Expr s_disc = 1.0f - s_e * s_e * (1.0f - s_cos * s_cos);
    Expr s_h = s_e * s_cos + sqrt(max(s_disc, 0.0f));
    Expr s_k = select(s_disc >= 0.0f && s_h > 1e-6f, 1.0f / max(s_h, 1e-6f), 1e9f);
    const Expr dx0 = dx, dy0 = dy; // (the angles still around the element's centre)
    dx = m.pick(s_e != 0.0f, dx * s_k, dx);
    dy = m.pick(s_e != 0.0f, dy * s_k, dy);
    m.rot = f(GLARE_ROTATE);
    m.sx = dx / f(GLARE_SCALE_X), m.sy = dy / f(GLARE_SCALE_Y);
    // (Lens Flare: scaled by rel_width, rel_height in the screen's frame (q), then turned by
    // its rotation and stretched in that frame)
    // (bare parts: always, ms_lensflare.c row_part)
    m.turned = part.bare ? Expr(true) : f(GLARE_TURNED_FRAME) == 1.0f;
    m.cr = constant(FRAME_ROT_C), m.sr = constant(FRAME_ROT_S);
    m.qx = dx / max(f(GLARE_REL_X), 1e-6f), m.qy = dy / max(f(GLARE_REL_Y), 1e-6f);
    // (its shape's turn: GLARE_UNTURN less, its angles' the whole of it)
    Expr u_c = constant(FRAME_UNTURNED_C), u_s = constant(FRAME_UNTURNED_S);
    Expr tx = m.qx * u_c + m.qy * u_s, ty = -m.qx * u_s + m.qy * u_c;
    // (Glare's renderer 8 (2): Rel Width / Height along x, y, turned, then the stretch: the
    // angle frame's point over the stretch alone, SCALE / ANGLE)
    Expr spun = f(GLARE_TURNED_FRAME) == 2.0f;
    Expr gx = dx / f(GLARE_ANGLE_X), gy = dy / f(GLARE_ANGLE_Y);
    Expr sx2 = (gx * m.cr + gy * m.sr) * f(GLARE_ANGLE_X) / f(GLARE_SCALE_X);
    Expr sy2 = (-gx * m.sr + gy * m.cr) * f(GLARE_ANGLE_Y) / f(GLARE_SCALE_Y);
    Expr ex = select(m.turned, tx / f(GLARE_SCALE_X), spun, sx2, m.sx * m.cr + m.sy * m.sr);
    Expr ey = select(m.turned, ty / f(GLARE_SCALE_Y), spun, sy2, -m.sx * m.sr + m.sy * m.cr);
    // (Lens Flare, a spot's stretch_distort of strength k: the shape (not its image), in units
    // of R, from y to y + k (0.213 - 0.311 y + 0.515 y^2), x x (1 + 0.472 k y); fitted at 7
    // stretches and strengths, 1-5 % of the pixels)
    // A polar flare's or fancy spot's (GLARE_LIMACON b): the shape's radius on the screen x 1 -
    // b (1 - 1 / sqrt 2) - b / sqrt 2 cos(a), a the angle from its x without the stretch (from
    // its -y with polygon_offset90_p, GLARE_LIM_AXIS 1): a cardioid at b 1
    Expr dk = f(GLARE_DISTORT), Rd = max(f(GLARE_R), 1e-6f);
    Expr pb = f(GLARE_LIMACON);
    Expr l_ax = select(m.turned, tx / f(GLARE_ANGLE_X), m.sx * m.cr + m.sy * m.sr);
    Expr l_ay = select(m.turned, ty / f(GLARE_ANGLE_Y), -m.sx * m.sr + m.sy * m.cr);
    Expr l_r = sqrt(l_ax * l_ax + l_ay * l_ay);
    Expr l_c =
        select(l_r > 0.0f, select(f(GLARE_LIM_AXIS) == 1.0f, -l_ay, l_ax) / max(l_r, 1e-12f), 0.0f);
    Expr rho = 1.0f - pb * (1.0f - 0.70710678f) - pb * 0.70710678f * l_c;
    Expr pscale = select(rho > 1e-4f, 1.0f / rho, 1e6f);
    Expr qa = dk * 0.515f, qb = 1.0f - dk * 0.311f, qc = dk * 0.213f - ey / Rd;
    Expr root = -2.0f * qc / (qb + sqrt(max(qb * qb - 4.0f * qa * qc, 0.0f)));
    Expr ex_d = m.pick(dk != 0.0f || pb != 0.0f,
                       select(dk != 0.0f, ex / (1.0f + dk * 0.472f * root), ex * pscale), ex);
    ey = m.pick(dk != 0.0f || pb != 0.0f, select(dk != 0.0f, root * Rd, ey * pscale), ey);
    ex = ex_d;
    m.r0 = sqrt(ex * ex + ey * ey);
    m.th = atan2(ey, ex);
    // The angles of sectors and waves, and the rays' width: without the stretch.
    m.ax = dx / f(GLARE_ANGLE_X), m.ay = dy / f(GLARE_ANGLE_Y);
    Expr aex = select(m.turned, tx / f(GLARE_ANGLE_X), m.ax * m.cr + m.ay * m.sr);
    Expr aey = select(m.turned, ty / f(GLARE_ANGLE_Y), -m.ax * m.sr + m.ay * m.cr);
    m.angle = atan2(aey, aex);
    {
        Expr bx = dx0 / f(GLARE_ANGLE_X), by = dy0 / f(GLARE_ANGLE_Y);
        Expr ox = select(m.turned,
                         (dx0 / max(f(GLARE_REL_X), 1e-6f)) * m.cr +
                             (dy0 / max(f(GLARE_REL_Y), 1e-6f)) * m.sr,
                         bx * m.cr + by * m.sr);
        Expr oy = select(m.turned,
                         -(dx0 / max(f(GLARE_REL_X), 1e-6f)) * m.sr +
                             (dy0 / max(f(GLARE_REL_Y), 1e-6f)) * m.cr,
                         -bx * m.sr + by * m.cr);
        Expr around = atan2(oy, ox);
        m.angle = m.pick(s_e != 0.0f, around, m.angle);
        m.th = m.pick(s_e != 0.0f, around, m.th);
    }
    m.side = constant(FRAME_SIDE);
    // (the part's kind, when its elements all have it)
    Expr q_r = sqrt(m.qx * m.qx + m.qy * m.qy);
    Expr turned_clip = part.kind == GLARE_RAYS ? q_r
                       : part.kind >= 0        ? m.r0
                                               : select(kind == GLARE_RAYS, q_r, m.r0);
    m.clip_r = select(m.turned, turned_clip, sqrt(dx * dx + dy * dy) / f(GLARE_CLIP_SCALE));
    return m;
}

// FALLOFF: (1 - t)^1.965 exp(-0.475 t), inside its circle.
inline Expr falloff_value(const Field &field, const ElementFrame &m, Expr e) {
    Expr tb = m.r0 / field(GLARE_FALLOFF_R, e);
    return pow(max(1.0f - tb, 0.0f), 1.965f) * exp(-0.475f * tb) *
           band_edge(m.clip_r - field(GLARE_CLIP_R, e));
}

// Where the element's angle is across its sector: 0 at its start, 1 at its end (a whole
// turn: 0..1 around from the start), as sector_window's u.
inline Expr sector_u(const Field &field, const ElementFrame &m, Expr e) {
    Expr aphase = m.angle - field(GLARE_START, e);
    return (aphase - 2.0f * PI * floor(aphase / (2.0f * PI))) / max(field(GLARE_WIDTH, e), 1e-6f);
}

// STOPS: the radius through the polygon (regular, or Lens Flare's irregular ones with the
// noisy elements), the radius waves, and Lens Flare's radius noise.
inline Expr stops_radius(const Field &field, const ElementFrame &m, Expr e, const Angular *noise) {
    auto f = [&](int i) { return field(i, e); };
    Expr start = f(GLARE_START);
    Expr sides = f(GLARE_SIDES);
    Expr seg = 2.0f * PI / max(sides, 3.0f);
    Expr phase = m.th - start;
    Expr poly_phase = m.th - f(GLARE_POLY_START);
    Expr phi = poly_phase - seg * floor(poly_phase / seg) - seg / 2.0f;
    Expr edge = m.side / cos(phi);
    if (noise) {
        // (Lens Flare's irregular polygons, with the noisy elements: the side the angle is on,
        // the last vertex before it by halving, its half angle and middle)
        Expr turn_at = poly_phase - 2.0f * PI * floor(poly_phase / (2.0f * PI));
        Expr side = 0;
        for (int step = GLARE_MAX_SIDES / 2; step >= 1; step /= 2)
            side = select(field(GLARE_VERTICES + side + step, e) <= turn_at, side + step, side);
        Expr v0 = field(GLARE_VERTICES + side, e), v1 = field(GLARE_VERTICES + side + 1, e);
        edge = select(f(GLARE_IRREGULAR) != 0.0f,
                      cos(0.5f * (v1 - v0)) / cos(turn_at - 0.5f * (v0 + v1)), edge);
    }
    // (a strongly negative roundness: thin spikes at the vertices, nothing between them; the
    // edge kept above 0)
    edge = max(edge + (1.0f - edge) * f(GLARE_ROUNDNESS), 1e-4f);
    Expr r1 = select(sides >= 3.0f, m.r0 / edge, m.r0);
    Expr lo = f(GLARE_RW_MIN), hi = f(GLARE_RW_MAX);
    // (their frequency across the sector's width; a whole turn: per turn. Lens Flare, a polar
    // flare with a shift_edge (any): its radius waves and noise across a whole turn from where
    // start_angle 0 puts a sector, whatever its sector (rings at sectors 180 and 360, starts 0,
    // 45, 90, rotate 0 and 30, with and without rotate_to_pivot, shift_edge 0.001 and 0.5))
    Expr shifted = f(GLARE_SHIFT_EDGE) != 0.0f;
    Expr turn_phase = select(shifted, m.th - PI, phase);
    Expr whole = turn_phase - 2.0f * PI * floor(turn_phase / (2.0f * PI));
    Expr wave_width = select(shifted, 2.0f * PI, f(GLARE_WIDTH));
    Expr wave_c = 0.5f + 0.5f * cos(f(GLARE_RW_FREQ) * whole * (2.0f * PI / wave_width));
    Expr r = m.pick(lo != 1.0f || hi != 1.0f,
                    r1 / (lo + (hi - lo) * pow(max(wave_c, 0.0f), f(GLARE_RW_SPIKE))), r1);
    if (noise) {
        // (Lens Flare: the radius x r_noise_min..max by the radius noise; bare elements' too)
        Expr lo_n = f(GLARE_RN_MIN), hi_n = f(GLARE_RN_MAX);
        r = select(f(GLARE_RN_OCTAVES) > 0.0f,
                   r / max(lo_n + (hi_n - lo_n) * (*noise)(0,
                                                           select(shifted, whole / (2.0f * PI),
                                                                  sector_u(field, m, e)),
                                                           m.th, e),
                           1e-3f),
                   r);
    }
    return r;
}

// STOPS: the colour at radius r: linear between the stops (held beyond them), in its band
// (edges as the row says), or blurred (Blur Gradient); then faded (fade_gradient).
inline Expr stops_profile(const Field &field, Expr r, Expr c, Expr e) {
    auto f = [&](int i) { return field(i, e); };
    Expr R = f(GLARE_R);
    Expr t = r / R;
    Expr stops = f(GLARE_STOP_COUNT);
    auto radius = [&](Expr k) { return field(GLARE_STOP_RADII + k, e); };
    auto colour = [&](Expr k) { return field(GLARE_STOP_COLORS + 3 * k + c, e); };
    Expr last = cast<int>(stops) - 1;
    RDom k(0, GLARE_MAX_STOPS - 1, "k");
    k.where(k < last);
    Expr ka = radius(k), kb = radius(k + 1);
    Expr inside = t >= ka && t < kb && kb > ka;
    Expr between = sum(select(inside,
                              colour(k) + (colour(k + 1) - colour(k)) *
                                              ((t - ka) / select(kb > ka, kb - ka, 1.0f)),
                              0.0f));
    Expr held = select(t < radius(0), colour(0), t >= radius(last), colour(last), between);
    auto edge_of = [&](Expr d) {
        return select(f(GLARE_CRISP) == 2.0f, clamp(0.5f - (d - 0.21f) / 1.18f, 0.0f, 1.0f),
                      f(GLARE_CRISP) != 0.0f, clamp(0.57f - d, 0.0f, 1.0f), band_edge(d));
    };
    Expr outer = edge_of(r - radius(last) * R);
    Expr inner = select(radius(0) > 0.0f, edge_of(radius(0) * R - r), 1.0f);
    // Blur Gradient: that profile (0 outside the band) blurred by a gaussian of sigma: its
    // jumps through Phi, its slope changes through x Phi(x / sigma) + sigma phi(x / sigma).
    // (Lens Flare: the gaussian cut at +-c sigma (GLARE_BLUR_CUT), and the profile on the
    // centre's other side (blurred across it) its value at the centre, less m (GLARE_MIRROR)
    // x that value, plus m x its mirror: G(r) + m (G(-r) - G(-inf)), G the profile blurred)
    Expr sigma = f(GLARE_SIGMA), sig = select(sigma > 0.0f, sigma, 1.0f);
    Expr cut = f(GLARE_BLUR_CUT), cuts = cut > 0.0f, cc = select(cuts, cut, 1.0f);
    auto Phi0 = [&](Expr u) { return 0.5f * (1.0f + erf_approx(u * 0.70710678f)); };
    auto phi0 = [&](Expr u) { return exp(-0.5f * u * u) * 0.39894228f; };
    Expr tail = Phi0(-cc), mass = 1.0f - 2.0f * tail;
    Expr edge_ramp = sig * (-cc * tail + phi0(cc)); // (x Phi + sigma phi at x = -c sigma)
    auto Phi = [&](Expr d) {
        Expr u = d / sig;
        return select(cuts, (Phi0(clamp(u, -cc, cc)) - tail) / mass, Phi0(u));
    };
    auto ramp = [&](Expr d) {
        Expr u = d / sig, uc = clamp(u, -cc, cc);
        Expr inside = (sig * (uc * Phi0(uc) + phi0(uc)) - edge_ramp - tail * (d + cc * sig)) / mass;
        return select(cuts, select(u <= -cc, 0.0f, u >= cc, d, inside),
                      d * Phi0(u) + sig * phi0(u));
    };
    auto knot = [&](Expr i) { return radius(i) * R; };
    auto slope = [&](Expr i) { // of the segment from stop i to i + 1
        Expr gap = knot(i + 1) - knot(i);
        Expr rise = (colour(i + 1) - colour(i)) / select(gap > 0.0f, gap, 1.0f);
        return select(i >= 0 && gap > 0.0f, rise, 0.0f);
    };
    Expr far_in = select(radius(0) > 0.0f, 0.0f, colour(0)); // G(-inf)
    auto blur_at = [&](Expr rr) {
        RDom q(0, GLARE_MAX_STOPS - 1, "q");
        q.where(q < last);
        Expr bends = sum((slope(q) - slope(q - 1)) * ramp(rr - knot(q)));
        return select(radius(0) > 0.0f, colour(0) * Phi(rr - knot(0)), colour(0)) + bends -
               slope(last - 1) * ramp(rr - knot(last)) - colour(last) * Phi(rr - knot(last));
    };
    Expr mirror = f(GLARE_MIRROR);
    Expr blurred = blur_at(r) + select(mirror != 0.0f, mirror * (blur_at(-r) - far_in), 0.0f);
    Expr disc = select(r <= radius(0) * R, colour(0), 0.0f); // one stop
    Expr col = select(stops < 2.0f, disc, sigma > 0.0f, blurred, held * outer * inner);
    // fade_gradient f: x 1 - f t outwards; f < 0: x 1 + f (1 - t), darker at the centre
    // (Lens Flare's measures at -0.75, -0.3, 0.5, 0.89)
    Expr fade = f(GLARE_FADE), tc = clamp(t, 0.0f, 1.0f);
    return col * select(fade < 0.0f, 1.0f + fade * (1.0f - tc), 1.0f - fade * tc);
}

// Sectors: the angular window (repeated), soft edges; its position in the window (u: 0..1
// across it, v: in its repeat) for the waves.
inline Expr sector_window(const Field &field, const ElementFrame &m, Expr e, Expr &u, Expr &v) {
    auto f = [&](int i) { return field(i, e); };
    Expr width = f(GLARE_WIDTH), soft = f(GLARE_SOFTNESS);
    Expr aphase = m.angle - f(GLARE_START);
    Expr turn = aphase - 2.0f * PI * floor(aphase / (2.0f * PI));
    u = turn / width;
    v = u * f(GLARE_REPEATS) - floor(u * f(GLARE_REPEATS));
    // Sharp edges (no softness): the start edge itself left out, the end edge over one
    // pixel of arc.
    Expr past = (turn - width) * m.r0;
    Expr sharp = select(u <= 1e-5f, 0.0f, u <= 1.0f, 1.0f, clamp(0.57f - past, 0.0f, 1.0f));
    Expr window =
        select(soft > 0.0f,
               smoothstep(min(v, 1.0f - v) / (0.5f * soft)) * select(u <= 1.0f, 1.0f, 0.0f), sharp);
    return select(width >= 2.0f * PI - 1e-5f && soft == 0.0f, 1.0f, window);
}

// A polar flare's waves at (u, v) of its sector (sector_window).
inline Expr sector_waves(const Field &field, Expr e, Expr u, Expr v) {
    auto f = [&](int i) { return field(i, e); };
    Expr wave = f(GLARE_WAVE), ww = f(GLARE_WAVE_WIDTH);
    Expr ph = (u - 0.5f) * f(GLARE_WAVE_FREQ) + 0.5f;
    ph = ph - floor(ph) - 0.5f;
    Expr pulse = 1.0f - smoothstep(abs(ph) / (0.5f * select(ww > 0.0f, ww, 1.0f)));
    Expr waves = select(wave == 0.0f, 1.0f, ww >= 1.0f, 1.0f + wave, 1.0f + wave * pulse);
    // (Lens Flare: x wave_brightness x the cosine wave thresholded by width and softness,
    // a peak at the sector's start, shifted by wave_phase)
    // (in each of the sector's repeats)
    Expr cosine = 0.5f + 0.5f * cos(2.0f * PI * (v * f(GLARE_WAVE_FREQ) - f(GLARE_WAVE_PHASE)));
    return select(f(GLARE_WAVE_LENS) == 0.0f || wave == 0.0f, waves,
                  wave * threshold(cosine, ww, f(GLARE_WAVE_SOFT)));
}

// RAYS: lines through the centre, 1 - d / L along (stretched), 1 - smoothstep(d / w) across
// (not stretched); cut at L unstretched. streaks: Lens Flare's, x by the offset across.
// Ray line j of rays element e: what does not depend on the pixel (RAY_*), from the row alone.
enum { RAY_CA, RAY_SA, RAY_LENGTH, RAY_VX, RAY_VY, RAY_VLEN, RAY_WIDTH, RAY_THIN, RAY_FIELDS };
inline std::vector<Expr> ray_line(const Field &field, Expr j, Expr e) {
    auto f = [&](int i) { return field(i, e); };
    Expr L = f(GLARE_R), w = f(GLARE_RAY_WIDTH), lines = f(GLARE_LINES);
    Expr rot = f(GLARE_ROTATE), turned = f(GLARE_TURNED_FRAME) == 1.0f; // (element_frame's)
    // (each line's length and turn: MillSaph's random by the line and the seed, its whole
    // part: the reference's lines the same from 0 to 0.48)
    Expr seed = cast<int>(floor(f(GLARE_RAY_SEED))) * 1000;
    auto rnd = [&](int k) {
        return cast<float>(ms_noise::hash3(j, seed, k) & ms_noise::u32(0xffffff)) / 16777216.0f;
    };
    // (Lens Flare: the reference's own draws, line j's u = frac(c + a s'), in 32-bit integers)
    static const Halide::Buffer<uint32_t> table = [] {
        Halide::Buffer<uint32_t> t(4, LENS_DRAW_LINES, "lens_ray_draws");
        for (int k = 0; k < LENS_DRAW_LINES; ++k)
            for (int i = 0; i < 4; ++i)
                t(i, k) = lens_ray_draws[k][i];
        return t;
    }();
    Expr measured_seed = cast<uint32_t>(max(f(GLARE_RAY_SEED), 0.0f));
    Expr line = clamp(j, 0, LENS_DRAW_LINES - 1);
    auto measured = [&](int which) {
        Expr u = table(2 * which + 1, line) + table(2 * which, line) * measured_seed;
        return cast<float>(u >> 8) / 16777216.0f;
    };
    Expr lens = f(GLARE_RAY_DRAWS) > 0.5f;
    Expr u_length = select(lens, measured(1), rnd(1)), u_turn = select(lens, measured(0), rnd(2));
    Expr lmin = f(GLARE_RAY_MIN);
    Expr Lj = L * select(lmin < 1.0f, lmin + (1.0f - lmin) * u_length, 1.0f);
    Expr spacing = PI / select(lines > 0.0f, lines, 1.0f);
    Expr ang = rot + cast<float>(j) * spacing + f(GLARE_RAY_JITTER) * (u_turn - 0.5f) * spacing;
    Expr ca = cos(ang), sa = sin(ang); // (Lens Flare's frame q: the screen's, the same angle)
    // (Lens Flare: each line as long as the element's stretched ellipse along its angle in the
    // element's frame, the angle kept: L / sqrt((cos / kx)^2 + (sin / ky)^2); the reference's
    // lengths at 12 angles, stretch 0.25-4, rotate 0 and 30)
    Expr phi = ang - rot;
    Expr ex_ = cos(phi) / max(f(GLARE_SCALE_X), 1e-6f),
         ey_ = sin(phi) / max(f(GLARE_SCALE_Y), 1e-6f);
    Lj = select(turned, Lj / max(sqrt(ex_ * ex_ + ey_ * ey_), 1e-6f), Lj);
    // (Lens Flare: each line turned by the rotation in the frame q, its length there; its
    // width across it as the squeeze makes it: x rel_width rel_height / |v|)
    Expr vx = f(GLARE_REL_X) * ca, vy = f(GLARE_REL_Y) * sa;
    Expr vlen = max(sqrt(vx * vx + vy * vy), 1e-6f);
    // (on the screen: x rel_height cos^2 + rel_width sin^2 of the line's angle there (fitted
    // at 4 angles), at least 0.75 px wide, as bright in all)
    Expr squeezed = w * (f(GLARE_REL_Y) * ca * ca + f(GLARE_REL_X) * sa * sa);
    Expr shown = max(squeezed, 0.75f);
    Expr ray_w = select(turned, shown, w), thin = select(turned, squeezed / shown, 1.0f);
    Expr safe_w = select(ray_w > 0.0f, ray_w, 1.0f); // no width: no rays
    return {ca, sa, Lj, vx, vy, vlen, safe_w, thin};
}

inline Expr rays_value(const Field &field, const ElementFrame &m, Expr dx, Expr dy, Expr e,
                       const Streaks *streaks = nullptr, const Tables *tables = nullptr) {
    auto f = [&](int i) { return field(i, e); };
    Expr w = f(GLARE_RAY_WIDTH);
    RDom j(0, tables ? tables->most_lines : Expr(GLARE_MAX_LINES), "j");
    j.where(cast<float>(j) < f(GLARE_LINES));
    std::vector<Expr> computed;
    if (!tables)
        computed = ray_line(field, j, e);
    auto line = [&](int k) { return tables ? tables->lines(k, j, e) : computed[k]; };
    Expr ca = line(RAY_CA), sa = line(RAY_SA), Lj = line(RAY_LENGTH);
    Expr vx = line(RAY_VX), vy = line(RAY_VY), vlen = line(RAY_VLEN);
    Expr safe_w = line(RAY_WIDTH), thin = line(RAY_THIN);
    Expr along_q = (dx * vx + dy * vy) / (vlen * vlen);
    Expr across_s = (-dx * vy + dy * vx) / vlen;
    Expr along = select(m.turned, along_q, m.sx * ca + m.sy * sa);
    Expr across = select(m.turned, across_s, -m.ax * sa + m.ay * ca);
    Expr streak = streaks ? (*streaks)(across / safe_w, e) : Expr(1.0f);
    return select(w > 0.0f,
                  sum(max(1.0f - abs(along) / Lj, 0.0f) *
                      (1.0f - smoothstep(abs(across) / safe_w)) * thin * streak),
                  0.0f) *
           band_edge(m.clip_r - f(GLARE_CLIP_R));
}

// Element e's value, channel c, at offset (dx, dy) (pixels, y up) from its centre; noise:
// with Lens Flare's radius noise and noise_brightness (the elements without them are
// cheaper without); image: Lens Flare's image there (it multiplies the element, or is it);
// profile: its stops_profile from a table (else computed here); streaks: the rays' (Lens
// Flare).
inline Expr element_value(const Field &field, Expr dx, Expr dy, Expr c, Expr e,
                          const Angular *noise = nullptr, Expr image = Expr(),
                          const Profile *profile = nullptr, const Streaks *streaks = nullptr) {
    auto f = [&](int i) { return field(i, e); };
    Expr kind = f(GLARE_KIND);
    const ElementFrame m = element_frame(field, dx, dy, e);
    Expr gain = select(c == 0, f(GLARE_GAIN_R), c == 1, f(GLARE_GAIN_G), f(GLARE_GAIN_B));
    Expr falloff = falloff_value(field, m, e);
    Expr r = stops_radius(field, m, e, noise);
    Expr col = profile ? (*profile)(r, c, e) : stops_profile(field, r, c, e);
    Expr u, v;
    Expr window = sector_window(field, m, e, u, v);
    Expr waves = sector_waves(field, e, u, v);
    Expr shape = col * select(f(GLARE_SECTOR) != 0.0f, window, 1.0f) * f(GLARE_BOOST);
    Expr gradient = shape * waves;
    if (noise) { // (Lens Flare: x noise_brightness x its noise; with waves, as GLARE_WAVE_NOISE)
        // (a polar flare with a shift_edge, without rotate_to_pivot: across a whole turn, as its
        // radius noise, GLARE_NB_TURN; Robo Rampage's Soft rainbow rays, shift_edge 1, sector 60,
        // without rotate_to_pivot at 3 hotspots: 0.0000-0.0005 (across its sector: 0.008))
        Expr turn = m.th - PI;
        Expr whole_u = (turn - 2.0f * PI * floor(turn / (2.0f * PI))) / (2.0f * PI);
        Expr nb_u = select(f(GLARE_NB_TURN) != 0.0f, whole_u, sector_u(field, m, e));
        Expr nb = f(GLARE_NB), nv = (*noise)(1, nb_u, m.th, e);
        Expr mode = f(GLARE_WAVE_NOISE);
        Expr both = nb != 0.0f && f(GLARE_WAVE) != 0.0f;
        gradient = select(f(GLARE_WAVE_BLUR) != 0.0f, shape * nv, nb == 0.0f, gradient,
                          both && mode == 1.0f, shape * (waves + nb * nv), both && mode == 2.0f,
                          gradient * (1.0f + nb * (nv - 0.5f)), gradient * nb * nv);
    }
    Expr ray = rays_value(field, m, dx, dy, e, streaks);
    Expr value = select(kind == GLARE_FALLOFF, falloff, kind == GLARE_RAYS, ray, gradient);
    if (image.defined())
        value = select(kind == GLARE_IMAGE, image, value * image);
    return value * gain;
}

// element_value's three channels at once (Lens Flare): what does not depend on the channel
// (the frame, the radius, the sectors, the noises, the rays) once, the channels' parts (the
// profile, the image (image(c), or none), the gain) each, with the same operations. `part`:
// what part_of(part) says (the same values); -1, any element. `tables`: the rays' lines and the
// frames' constants from tables (else computed here).
inline std::vector<Expr> element_values(const Field &field, Expr dx, Expr dy, Expr e,
                                        const Angular *noise, const std::function<Expr(int)> &image,
                                        const Profile *profile, const Streaks *streaks = nullptr,
                                        int part = -1, const Tables *tables = nullptr) {
    auto f = [&](int i) { return field(i, e); };
    Expr kind = f(GLARE_KIND);
    const Part drawn = part_of(part);
    const int only = drawn.kind;
    const ElementFrame m = element_frame(field, dx, dy, e, tables, drawn);
    Expr falloff = falloff_value(field, m, e);
    Expr r = stops_radius(field, m, e, noise);
    Expr u, v;
    // (a sector of a whole turn without softness: 1, as sector_window's; no waves: 1, as
    // sector_waves')
    Expr whole = f(GLARE_WIDTH) >= 2.0f * PI - 1e-5f && f(GLARE_SOFTNESS) == 0.0f;
    Expr sector = f(GLARE_SECTOR) != 0.0f && !whole;
    Expr window = drawn.sector ? select(sector, sector_window(field, m, e, u, v), 1.0f)
                               : m.pick(sector, sector_window(field, m, e, u, v), 1.0f);
    Expr waves = m.pick(f(GLARE_WAVE) != 0.0f, sector_waves(field, e, u, v), 1.0f);
    Expr nb, nv, mode, both;
    if (noise) {
        Expr turn = m.th - PI;
        Expr whole_u = (turn - 2.0f * PI * floor(turn / (2.0f * PI))) / (2.0f * PI);
        Expr nb_u = select(f(GLARE_NB_TURN) != 0.0f, whole_u, sector_u(field, m, e));
        nb = f(GLARE_NB), nv = (*noise)(1, nb_u, m.th, e);
        mode = f(GLARE_WAVE_NOISE);
        both = nb != 0.0f && f(GLARE_WAVE) != 0.0f;
    }
    Expr ray = rays_value(field, m, dx, dy, e, streaks, tables);
    const int gains[3] = {GLARE_GAIN_R, GLARE_GAIN_G, GLARE_GAIN_B};
    std::vector<Expr> values;
    for (int c = 0; c < 3; ++c) {
        Expr col = profile ? (*profile)(r, c, e) : stops_profile(field, r, c, e);
        Expr shape = col * window * f(GLARE_BOOST);
        Expr gradient = shape * waves;
        if (noise)
            gradient = select(f(GLARE_WAVE_BLUR) != 0.0f, shape * nv, nb == 0.0f, gradient,
                              both && mode == 1.0f, shape * (waves + nb * nv), both && mode == 2.0f,
                              gradient * (1.0f + nb * (nv - 0.5f)), gradient * nb * nv);
        Expr value = only == GLARE_FALLOFF ? falloff
                     : only == GLARE_RAYS  ? ray
                     : only >= 0           ? gradient
                                 : select(kind == GLARE_FALLOFF, falloff, kind == GLARE_RAYS, ray,
                                          gradient);
        if (image) {
            Expr im = image(c);
            value = only == GLARE_IMAGE ? im
                    : only >= 0         ? value * im
                                        : select(kind == GLARE_IMAGE, im, value * im);
        }
        values.push_back(value * f(gains[c]));
    }
    return values;
}

// The radius past which element e's stops_profile is 0 (Blur Gradient: nearly): its last
// stop, at least R, + its edge (2 pixels at most) and 5 sigma of the blur.
inline Expr profile_end(const Field &field, Expr e) {
    Expr last = max(cast<int>(field(GLARE_STOP_COUNT, e)) - 1, 0);
    Expr R = field(GLARE_R, e);
    return R * max(field(GLARE_STOP_RADII + last, e), 1.0f) + 5.0f * field(GLARE_SIGMA, e) + 4.0f;
}

// How far element e reaches (pixels): its radius x its stretch, x 1.6 for the radius waves
// and blurred edges.
inline Expr element_reach(const Field &field, Expr e) {
    Expr rel = max(max(field(GLARE_REL_X, e), field(GLARE_REL_Y, e)), 1.0f); // (Lens Flare)
    rel *= 1.0f + abs(field(GLARE_SHIFT_EDGE, e)); // (its shift_edge's off-centre circles)
    return field(GLARE_R, e) * 1.6f * max(field(GLARE_SCALE_X, e), field(GLARE_SCALE_Y, e)) * rel +
           4.0f * field(GLARE_SIGMA, e) + 4.0f;
}

// How far bare stops (GLARE_PART_BARE_STOPS, _SECTOR_STOPS; Lens Flare) reach (pixels): their
// profile's end (profile_end), stretched, without element_reach's room for the options. Their
// radius r0 is the offset over the stretch, at least; a regular polygon's radius at least r0
// (roundness at most 1), an irregular one's not always: element_reach for those. At most
// element_reach.
inline Expr bare_reach(const Field &field, Expr e) {
    Expr rel = max(max(field(GLARE_REL_X, e), field(GLARE_REL_Y, e)), 1.0f);
    Expr reach = profile_end(field, e) * max(field(GLARE_SCALE_X, e), field(GLARE_SCALE_Y, e)) * rel;
    return select(field(GLARE_IRREGULAR, e) != 0.0f, element_reach(field, e),
                  min(reach, element_reach(field, e)));
}

} // namespace ms_glare
