#!/usr/bin/env python3
# Lens Flare's angular noises: the measured draws (tools/measure/RANDOM.md) as the plugin reads
# them. Writes
#   src/halide/lensflare_noise_layout.h   the tables' layout (for the kernel and the C code)
#   src/effects/lensflare_noise_draws.c   the words: the index, then the draws two per word
#
#   python3 tools/measure/noise_draws.py [measured folder]   (default ~/millsaph_measure/nz)
#
# The measured folder holds the tables, one value per draw (fractions, NaN where not measured;
# a table stops at its first NaN):
#   Hbig.npy                        noise_brightness, octave 0, layer (0, 0): the sequence D
#   O2raw.npy                       noise_brightness, octave 1, layer (0, 0) (x 3 as measured)
#   R2.npy                          the radius noise, octave 1, layer (0, 0)
#   layers/L<lx><ly>.npy            noise_brightness, octave 0, layer (lx, ly), e.g. L-2+1.npy
#   layers/<nb|rn>_o<k>_L<lx><ly>.npy  noise_brightness (nb) or the radius noise (rn), octave k
#   C0_layers.json                  noise_brightness octave 0: each layer's draw -1
#                                   ("layers": {"<lx>,<ly>": {"draw_minus1": ...}})
# (the first table of a key wins). The radius noise's octave 0, layer (0, 0) is D read 9999
# draws on. Draw -1 (read by a noise without a cell at seed 0, RANDOM.md) is kept before a
# table when known.
import glob
import json
import os
import re
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LAYOUT = os.path.join(ROOT, "src", "halide", "lensflare_noise_layout.h")
DATA = os.path.join(ROOT, "src", "effects", "lensflare_noise_draws.c")
OCTAVES = 4
RADIUS_OFFSET = 9999


def tables(home):
    layers = os.path.join(home, "layers")
    out = [(1, 0, 0, 0, np.load(os.path.join(home, "Hbig.npy"))),
           (1, 1, 0, 0, np.load(os.path.join(home, "O2raw.npy")) * 3),
           (0, 1, 0, 0, np.load(os.path.join(home, "R2.npy")))]
    for f in sorted(glob.glob(os.path.join(layers, "L*.npy"))):
        lx, ly = map(int, re.findall(r"[+-]\d+", os.path.basename(f)))
        if (lx, ly) != (0, 0):
            out.append((1, 0, lx, ly, np.load(f)))
    for f in sorted(glob.glob(os.path.join(layers, "*_o*_L*.npy"))):
        b = os.path.basename(f)
        key = (1 if b[:2] == "nb" else 0, int(b[4])) + tuple(
            map(int, re.findall(r"[+-]\d+", b[6:])))
        if key[1] < OCTAVES and key not in [t[:4] for t in out]:
            out.append(key + (np.load(f),))
    out.sort(key=lambda t: (-t[0], t[1], t[2], t[3]))
    return out


def minus_ones(home):
    path = os.path.join(home, "C0_layers.json")
    if not os.path.exists(path):
        return {}
    layers = json.load(open(path))["layers"]
    return {tuple(map(int, k.split(","))): v["draw_minus1"] for k, v in layers.items()
            if v.get("draw_minus1") is not None}


def main(home):
    starts, off, data = {}, 0, []  # starts: key -> (draw 0's place, count, first draw)
    minus = minus_ones(home)
    for w, k, lx, ly, t in tables(home):
        good = np.isfinite(t)
        t = t if good.all() else t[:np.argmin(good)]
        first = 0
        if w == 1 and k == 0 and (lx, ly) in minus:
            t, first = np.concatenate([[minus[(lx, ly)]], t]), -1
        starts[(w, k, lx, ly)] = (off - first, len(t) + first, first)
        data.append(t)
        off += len(t)
    s0, c0, _ = starts[(1, 0, 0, 0)]
    starts[(0, 0, 0, 0)] = (s0 + RADIUS_OFFSET, c0 - RADIUS_OFFSET, -1)
    lxs, lys = [k[2] for k in starts], [k[3] for k in starts]
    lx0, ly0 = min(lxs), min(lys)
    nx, ny = max(lxs) - lx0 + 1, max(lys) - ly0 + 1
    index = []  # [noise][octave][ly - LY0][lx - LX0]: draw 0's place, count, first draw
    for w in range(2):
        for k in range(OCTAVES):
            for y in range(ny):
                for x in range(nx):
                    index += starts.get((w, k, x + lx0, y + ly0), (0, 0, 0))
    draws = np.round(np.clip(np.concatenate(data), 0, 1) * 65535).astype(np.uint32)
    if len(draws) % 2:
        draws = np.append(draws, 0)
    words = np.concatenate([np.array(index, np.int64).astype(np.uint32),
                            draws[0::2] | (draws[1::2] << 16)])

    open(LAYOUT, "w").write(f"""\
// Lens Flare's angular noises: the layout of the reference's measured draws
// (src/effects/lensflare_noise_draws.c; written by tools/measure/noise_draws.py, the draws'
// laws in tools/measure/RANDOM.md). The draws of their cells, in order (cell p of a seed s
// reads draw p + s), per noise (0: the radius noise, 1: noise_brightness), octave and boil
// layer (lx, ly), as fractions of 65535; past them (and in the layers not listed), MillSaph's
// own uniform draws. The radius noise's octave 0 is noise_brightness's read
// {RADIUS_OFFSET} draws on.
//
// The words (32-bit): first the index, at ((noise x OCTAVES + octave) x NY + ly - LY0) x NX +
// lx - LX0, three words each: where the table's draw 0 is, its count of draws from 0 (0:
// none) and its first draw (0, or -1 when it also holds draw -1; a signed integer); then the
// draws, two per word, the one at place m in word INDEX_WORDS + m / 2, its low half when m is
// even.
#ifndef MILLSAPH_LENSFLARE_NOISE_LAYOUT_H
#define MILLSAPH_LENSFLARE_NOISE_LAYOUT_H

#define MS_NOISE_OCTAVES {OCTAVES}
#define MS_NOISE_LX0 ({lx0})
#define MS_NOISE_NX {nx}
#define MS_NOISE_LY0 ({ly0})
#define MS_NOISE_NY {ny}
#define MS_NOISE_COUNT {off}
#define MS_NOISE_INDEX_WORDS {len(index)}
#define MS_NOISE_WORDS {len(words)}

#endif
""")
    lines = [
        "// Lens Flare's angular noises: the reference's measured draws (layout:",
        "// src/halide/lensflare_noise_layout.h). Written by tools/measure/noise_draws.py.",
        "",
        "#include <stdint.h>",
        "",
        '#include "effects/glare_style.h"',
        '#include "halide/lensflare_noise_layout.h"',
        "",
        "const uint32_t ms_lens_noise_draws[MS_NOISE_WORDS] = {"]
    for i in range(0, len(words), 7):
        lines.append("    " + " ".join("0x%08xu," % v for v in words[i:i + 7]))
    lines.append("};")
    open(DATA, "w").write("\n".join(lines) + "\n")
    print("%s, %s: %d tables, %d draws, layers %d x %d, %d KB of words" % (
        LAYOUT, DATA, len(data), off, nx, ny, len(words) * 4 // 1024))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else os.path.expanduser("~/millsaph_measure/nz"))
