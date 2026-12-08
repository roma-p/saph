// MS_Shake in Halide (effects/ms_shake.c runs the kernels):
//   ms_shake_moves  where each channel's pixels are read from at this frame: per axis (X, Y, Z,
//                   Tilt) a wave and a random motion over time, per channel its amplitude, its
//                   phase and its own random part (RGB Randomness), the whole a scale, a turn
//                   and a move round the frame's centre; at the frame's time and at the end of
//                   the motion blur; and the longest motion blur (pixels, along an axis)
//   ms_shake_warp   the Source read there (averaged along the motion blur; the alpha the
//                   mean of its reads at the colour channels' places, times 0.99 when the
//                   channels' settings set them apart, as the reference's), mixed over the Source
//                   by the mask (Post-effect), or the masked Source moved over it (Pre-effect: the
//                   mask moves with it)
//
// The motion of an axis at time t (seconds, phases taken off; all MillSaph's own randomness,
// noise.h, by the Seed, its statistics the reference's):
//   Amplitude x amp_c x (Wave Amp sin(2 pi Frequency Wave Freq t)
//                        + Rand Amp (R(u) + RGB Randomness x R_c(c u)))
// u = Frequency x Rand Freq x t; c 1, 2, 3 for red, green, blue; R by
// the Style:
//   Normal   time_noise(u)
//   Twitchy  a new uniform value every 1/12 of u (sd 0.325), still while a slow noise at
//            0.58 Twitch Frequency t is under Stillness (that fraction of the time, about)
//   Jumpy    jumps (about one per unit of u, at uniform places in half units of u) to a
//            uniform -0.5..0.5, then drifting at 0.5 sign(r) max(|r| - (1 - Drift), 0) per u (r
//            uniform -1..1 per jump); Center Bias: the jumps' targets times the share of three
//            uniform 0..1 draws above it (redrawn every half unit of u)
// X, Y move by their values (pixels), Z scales by Z Dist + Z / (W / 2), Tilt turns by its value
// (degrees): the place read is the centre + scale x turn x (the pixel - the centre + move).
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first; the moves (k + 6 e,
// c): k the 2 x 2 matrix (row by row) and the offset, c the colour channel, e 0 at the frame, 1 at
// the motion blur's end.

#include "Halide.h"
#include "distort.h"
#include "noise.h"
#include "shared.h"

using namespace Halide;
using namespace ms_distort;

namespace {

Var x("x"), y("y"), c("c"), k("k"), e("e"), a("a"), i("i");

const float PI = 3.14159265358979f;

// Uniform -1..1 drawn for lattice point `n` of draw `salt`.
Expr draw(Expr n, Expr salt, Expr seed) {
    return ms_noise::symmetric(ms_noise::hash3(n, salt, seed));
}

// Noise over time at u, salt `salt`, seed `seed`, mapped to a gate value 0..1 (about uniform).
Expr gate_noise(Expr u, Expr salt, Expr seed) {
    return clamp(ms_noise::time_noise_at(u, salt, seed) / 1.1f + 0.5f, 0.0f, 1.0f);
}

} // namespace

class ShakeMoves : public Generator<ShakeMoves> {
  public:
    Input<float> time{"time"};               // the frame's time (seconds)
    Input<float> frame_step{"frame_step"};   // a frame (seconds)
    Input<float> blur_length{"blur_length"}; // Mo Blur Length (frames)
    Input<int> seed{"seed"}, style{"style"}; // style: 0 Normal, 1 Twitchy, 2 Jumpy
    Input<float> amplitude{"amplitude"}, frequency{"frequency"}, phase{"phase"};
    Input<float> stillness{"stillness"}, twitch{"twitch"}, drift{"drift"}, bias{"bias"};
    Input<float> z_dist{"z_dist"};
    Input<float> half_w{"half_w"}, half_h{"half_h"}; // the frame's centre (pixels)
    // Per axis (X, Y, Z, Tilt): Rand Amp, Rand Freq, Wave Amp, Wave Freq, Phase.
    Input<Buffer<float, 2>> axes{"axes"};
    // Per channel (red, green, blue): amplitude, phase; RGB Randomness, RGB Frequency.
    Input<float> amp_r{"amp_r"}, amp_g{"amp_g"}, amp_b{"amp_b"};
    Input<float> phase_r{"phase_r"}, phase_g{"phase_g"}, phase_b{"phase_b"};
    Input<float> rgb{"rgb"}, rgb_frequency{"rgb_frequency"};
    Output<Buffer<float, 2>> moves{"moves"};
    Output<Buffer<float, 1>> longest{"longest"};

    // The Style's random motion at u (t: seconds, for the Twitchy gate), draws 16 salt to
    // 16 salt + 12 (time_noise's salt s: draws 2 s and 2 s + 1).
    Expr random(Expr u, Expr t, Expr salt) {
        Expr d = 16 * salt;
        // Normal.
        Expr normal = ms_noise::time_noise_at(u, 8 * salt, seed);
        // Twitchy.
        Expr white = 0.563f * draw(cast<int>(floor(u * 12.0f)), d + 2, seed);
        Expr g = gate_noise(0.58f * twitch * t, 8 * salt + 2, seed);
        Expr open = select(stillness <= 0.0f, 1.0f, stillness >= 1.0f, 0.0f,
                           clamp((g - stillness) * 25.0f, 0.0f, 1.0f));
        Expr twitchy = open * white;
        // Jumpy: the last jump at or before u (half units, each with a jump or not).
        Expr half = floor(u * 2.0f);
        RDom back(0, 32, "back");
        Expr cell = cast<int>(half) - back;
        auto jump_at = [&](Expr n) {
            return (cast<float>(n) + 0.5f + 0.5f * draw(n, d + 6, seed)) * 0.5f;
        };
        Expr jumped = draw(cell, d + 7, seed) > 0.0f && jump_at(cell) <= u;
        Expr last = cast<int>(half) - argmax(back, select(jumped, 1, 0))[0];
        // (its drift: none unless its draw r is beyond 1 - Drift; Center Bias: the target times
        // the share of three draws above it, drawn every half unit of u)
        Expr r = draw(last, d + 9, seed);
        Expr speed = 0.5f * select(r < 0.0f, -1.0f, 1.0f) * max(abs(r) - (1.0f - drift), 0.0f);
        Expr share = 0.0f;
        for (int n = 0; n < 3; ++n)
            share +=
                select(draw(cast<int>(half), d + 10 + n, seed) > 2.0f * bias - 1.0f, 1.0f, 0.0f);
        Expr jumpy =
            share * (1.0f / 3.0f) * 0.5f * draw(last, d + 8, seed) + speed * (u - jump_at(last));
        return select(style == 1, twitchy, style == 2, jumpy, normal);
    }

    void generate() {
        // value(a, c, e): axis a of channel c (0..2) at end e.
        Func value("value");
        {
            Expr amp = select(c == 0, amp_r, c == 1, amp_g, amp_b);
            Expr chan_phase = select(c == 0, phase_r, c == 1, phase_g, phase_b);
            Expr t = time + cast<float>(e) * frame_step - phase - axes(4, a) - chan_phase;
            Expr wave = axes(2, a) * sin(2.0f * PI * frequency * axes(3, a) * t);
            Expr u = frequency * axes(1, a) * t;
            Expr own = random(u, t, a);
            Expr scale = cast<float>(c + 1);
            Expr colour = random(scale * u + 7.3f * rgb_frequency, scale * t, 4);
            value(a, c, e) = amplitude * amp * (wave + axes(0, a) * (own + rgb * colour));
        }
        // The place read: scale x turn x (p + move), p from the frame's centre.
        Func transform("transform");
        {
            Expr mx = value(0, c, e), my = value(1, c, e);
            Expr s = z_dist + value(2, c, e) / half_w;
            Expr angle = value(3, c, e) * (PI / 180.0f);
            Expr m00 = s * cos(angle), m10 = s * sin(angle);
            transform(c, e) = {m00, -m10, m10, m00, m00 * mx - m10 * my, m10 * mx + m00 * my};
        }
        // The motion blur's end: the frame's moves to the next frame's, Mo Blur Length along.
        Func ends("ends");
        {
            std::vector<Expr> v;
            for (int n = 0; n < 6; ++n) {
                Expr t0 = transform(c, 0)[n];
                v.push_back(select(e == 0, t0, t0 + blur_length * (transform(c, 1)[n] - t0)));
            }
            ends(c, e) = Tuple(v);
        }
        std::vector<Expr> all;
        for (int ee = 0; ee < 2; ++ee)
            for (int n = 0; n < 6; ++n)
                all.push_back(ends(c, ee)[n]);
        moves(k, c) = mux(k, all);

        // The longest motion blur along x or y: at the frame's corners, over the channels.
        RDom r(0, 3, 0, 4, "r"); // channel, corner
        Expr px = select(r.y % 2 == 0, -half_w, half_w), py = select(r.y < 2, -half_h, half_h);
        auto place = [&](Expr ee, int axis) {
            Tuple m = ends(r.x, ee);
            return axis == 0 ? m[0] * px + m[1] * py + m[4] : m[2] * px + m[3] * py + m[5];
        };
        longest(i) = maximum(max(abs(place(1, 0) - place(0, 0)), abs(place(1, 1) - place(0, 1))));

        axes.dim(0).set_bounds(0, 5).dim(1).set_bounds(0, 4);
        moves.bound(k, 0, 12).bound(c, 0, 3);
        value.bound(a, 0, 4).bound(c, 0, 3).bound(e, 0, 2).compute_root();
        transform.bound(c, 0, 3).bound(e, 0, 2).compute_root();
        ends.bound(c, 0, 3).bound(e, 0, 2).compute_root();
        if (get_target().has_gpu_feature()) {
            value.gpu_single_thread();
            transform.gpu_single_thread();
            ends.gpu_single_thread();
            moves.gpu_single_thread();
            longest.gpu_single_thread();
        }
    }
};

class ShakeWarp : public Generator<ShakeWarp> {
  public:
    Input<Buffer<float, 3>> source{"source"};
    Input<Buffer<float, 2>> mask_value{"mask_value"}; // ms_mask; none: 1 (strides 0)
    Input<Buffer<float, 2>> moves{"moves"};           // ms_shake_moves
    Input<int> blur{"blur"};       // motion blur: the average from the frame's place to the end
    Input<int> samples{"samples"}; // at least the most samples of a pixel
    Input<float> half_w{"half_w"}, half_h{"half_h"}; // the frame's centre (pixels)
    Input<int> wrap_x{"wrap_x"}, wrap_y{"wrap_y"};   // 0 No, 1 Tile, 2 Reflect
    Input<float> crop_l{"crop_l"}, crop_r{"crop_r"}, crop_b{"crop_b"}, crop_t{"crop_t"};
    Input<int> pre_effect{"pre_effect"};
    Input<float> alpha_gain{"alpha_gain"}; // the alpha's (0.99 with the channels apart)
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        Expr width = source.width(), height = source.height();
        Expr lo_x = crop_l, hi_x = cast<float>(width) - crop_r;
        Expr lo_y = crop_b, hi_y = cast<float>(height) - crop_t;
        const Reader reader{Func(source), width, height, width - 1, height - 1, wrap_x,  wrap_y,
                            lo_x,         hi_x,  lo_y,   hi_y,      Expr(0),    Expr(1), Expr(1)};
        Func mask_rgba("mask_rgba");
        mask_rgba(x, y, c) = mask_value(x, y);
        Reader mask_reader = reader;
        mask_reader.levels = mask_rgba;

        // Each colour channel's segment: from its place at the frame to the end (without the
        // blur: a point), as offsets from the pixel.
        Expr fx = cast<float>(x), fy = cast<float>(y);
        Expr px = fx + 0.5f - half_w, py = fy + 0.5f - half_h;
        auto at = [&](int ee, int axis) {
            Expr m0 = moves(6 * ee + 2 * axis, k), m1 = moves(6 * ee + 2 * axis + 1, k);
            Expr o = moves(6 * ee + 4 + axis, k);
            return m0 * px + m1 * py + o - (axis == 0 ? px : py);
        };
        Expr x0 = at(0, 0), y0 = at(0, 1);
        // (a motion under 1/1000 pixel: none, its direction only rounding)
        Expr still = blur == 0 || abs(at(1, 0) - x0) + abs(at(1, 1) - y0) < 0.001f;
        Expr x1 = select(still, x0, at(1, 0)), y1 = select(still, y0, at(1, 1));
        Func line("line");
        line(x, y, k) = segment(fx, fy, 0.5f * (x0 + x1), 0.5f * (y0 + y1), 0.5f * (x1 - x0),
                                0.5f * (y1 - y0), Expr(1), reader);

        // Along channel k's segment: the channel, the alpha (the alpha: the mean of the
        // colour channels' reads) and the weights, each times the mask there (Pre-effect: the
        // masked Source moved, the mask with it).
        std::vector<Expr> l;
        for (int n = 0; n < 9; ++n)
            l.push_back(line(x, y, k)[n]);
        RDom r(0, samples, "r");
        // (the GPU skips the samples past the pixel's; the CPU, in vectors of pixels, weighs
        // them 0)
        const bool gpu = get_target().has_gpu_feature();
        Expr inside = cast<float>(r) < l[2];
        if (gpu)
            r.where(inside);
        Expr j = cast<float>(r);
        Expr pre = pre_effect != 0;
        Expr w = select(inside, segment_weight(l, j, Expr(1)), 0.0f);
        Expr centres = blur != 0; // (the motion blur mirrors as MS_Distort's warp)
        w = w * select(pre, segment_read(l, j, fx, fy, 0, Expr(1), mask_reader, centres), 1.0f);
        Func sum("sum");
        sum(x, y, k) = {0.0f, 0.0f, 0.0f};
        sum(x, y,
            k) = {sum(x, y, k)[0] + w * segment_read(l, j, fx, fy, k, Expr(1), reader, centres),
                  sum(x, y, k)[1] + w * segment_read(l, j, fx, fy, 3, Expr(1), reader, centres),
                  sum(x, y, k)[2] + w};

        // The moved channel (c: 0..2, 3 the alpha) and its mask there, over the segment's length.
        auto moved = [&](Expr kk, int n) { return sum(x, y, kk)[n] / line(x, y, kk)[5]; };
        Expr third = 1.0f / 3.0f;
        Expr value = select(c < 3, moved(min(c, 2), 0),
                            (moved(0, 1) + moved(1, 1) + moved(2, 1)) * third * alpha_gain);
        Expr carried =
            select(c < 3, moved(min(c, 2), 2), (moved(0, 2) + moved(1, 2) + moved(2, 2)) * third);
        Expr s = source(x, y, c);
        output(x, y, c) =
            select(pre, value + (1.0f - carried) * s, s + (value - s) * mask_value(x, y));

        ms::interleaved(source);
        ms::interleaved(output);
        mask_value.dim(0).set_stride(Expr()); // without a mask: one value (stride 0)
        moves.dim(0).set_bounds(0, 12).dim(1).set_bounds(0, 3);

        // Schedule: per pixel, its three segments and their samples, then its four channels.
        Var xo("xo"), yo("yo"), xi("xi"), yi("yi");
        output.bound(c, 0, 4).reorder(c, x, y).unroll(c);
        if (gpu) {
            output.gpu_tile(x, y, xo, yo, xi, yi, 16, 16);
            sum.bound(k, 0, 3).compute_at(output, xi).reorder(k, x, y).unroll(k);
            sum.update().reorder(k, r, x, y).unroll(k);
            line.bound(k, 0, 3).compute_at(output, xi).unroll(k);
        } else {
            Var xv("xv");
            output.split(x, x, xv, 8).reorder(xv, c, x, y).vectorize(xv).parallel(y, 4);
            sum.bound(k, 0, 3).compute_at(output, x).reorder(x, k, y).vectorize(x).unroll(k);
            sum.update().reorder(x, r, k, y).vectorize(x).unroll(k);
            line.bound(k, 0, 3).compute_at(output, x).reorder(x, k, y).vectorize(x).unroll(k);
        }
    }
};

HALIDE_REGISTER_GENERATOR(ShakeMoves, ms_shake_moves)
HALIDE_REGISTER_GENERATOR(ShakeWarp, ms_shake_warp)
