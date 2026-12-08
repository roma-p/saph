// MS_Flicker in Halide, called by effects/ms_flicker.c: the Source's colour times a gain per
// channel that changes from frame to frame, the same over the whole image:
//   gain_c = Brightness + Amplitude x amp_c x (Rand Luma Amp x N_luma + Rand Color Amp x N_c
//            + Wave Amp x cos(2 pi (wave_t - phase_c)))
// N: MillSaph's own noise over time (noise.h time_noise; one for the luma, one per channel,
// by the Seed), read at the lattice cell and the fraction ms_flicker.c works out from the
// time. Alpha unchanged.
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first.

#include "Halide.h"
#include "noise.h"
#include "shared.h"

using namespace Halide;

namespace {

Var x("x"), y("y"), c("c");

} // namespace

class Flicker : public Generator<Flicker> {
  public:
    Input<Buffer<float, 3>> source{"source"};
    Input<int> cell{"cell"};  // the noise's lattice cell at this frame
    Input<float> u{"u"};      // and the fraction past it
    Input<int> seed{"seed"};
    Input<float> amplitude{"amplitude"}, luma_amp{"luma_amp"}, color_amp{"color_amp"};
    Input<float> wave_amp{"wave_amp"};
    Input<float> wave_t{"wave_t"}; // the wave's cycles at this frame (its fraction)
    Input<float> phase_r{"phase_r"}, phase_g{"phase_g"}, phase_b{"phase_b"};
    Input<float> amp_r{"amp_r"}, amp_g{"amp_g"}, amp_b{"amp_b"};
    Input<float> brightness{"brightness"};
    Output<Buffer<float, 3>> output{"output"};

    void generate() {
        const bool gpu = get_target().has_gpu_feature();

        // Noise k: 0 the luma, 1 to 3 the channels.
        auto noise = [&](Expr k) { return ms_noise::time_noise(cell, u, k, seed); };
        Expr phase = select(c == 0, phase_r, c == 1, phase_g, phase_b);
        Expr amp = select(c == 0, amp_r, c == 1, amp_g, amp_b);
        Expr wave = cos(6.28318530718f * (wave_t - phase));
        Expr g = brightness + amplitude * amp *
                                  (luma_amp * noise(0) + color_amp * noise(c + 1) + wave_amp * wave);
        Func gain("gain");
        gain(c) = select(c < 3, g, 1.0f);

        output(x, y, c) = source(x, y, c) * gain(c);

        ms::interleaved(source);
        ms::interleaved(output);

        gain.bound(c, 0, 4).compute_root();
        if (gpu)
            gain.gpu_single_thread();
        ms::schedule_rgba(output, gpu);
    }
};

HALIDE_REGISTER_GENERATOR(Flicker, ms_flicker)
