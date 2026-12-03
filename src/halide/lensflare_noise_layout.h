// Lens Flare's angular noises: the layout of the reference's measured draws
// (src/effects/lensflare_noise_draws.c; written by tools/measure/noise_draws.py, the draws'
// laws in tools/measure/RANDOM.md). The draws of their cells, in order (cell p of a seed s
// reads draw p + s), per noise (0: the radius noise, 1: noise_brightness), octave and boil
// layer (lx, ly), as fractions of 65535; past them (and in the layers not listed), MillSaph's
// own uniform draws. The radius noise's octave 0 is noise_brightness's read
// 9999 draws on.
//
// The words (32-bit): first the index, at ((noise x OCTAVES + octave) x NY + ly - LY0) x NX +
// lx - LX0, three words each: where the table's draw 0 is, its count of draws from 0 (0:
// none) and its first draw (0, or -1 when it also holds draw -1; a signed integer); then the
// draws, two per word, the one at place m in word INDEX_WORDS + m / 2, its low half when m is
// even.
#ifndef MILLSAPH_LENSFLARE_NOISE_LAYOUT_H
#define MILLSAPH_LENSFLARE_NOISE_LAYOUT_H

#define MS_NOISE_OCTAVES 4
#define MS_NOISE_LX0 (-13)
#define MS_NOISE_NX 27
#define MS_NOISE_LY0 (-7)
#define MS_NOISE_NY 15
#define MS_NOISE_COUNT 1500783
#define MS_NOISE_INDEX_WORDS 9720
#define MS_NOISE_WORDS 760112

#endif
