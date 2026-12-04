# Lens Flare: the reference's random draws

Lens Flare's presets only look like the reference's when their random parts (rays' turns and
lengths, angular noises) draw the same values. Those values were measured from the reference's
renders (never from its code). This file gives the laws found, where each constant comes from,
what stays measured tables, and how to measure them again.

Everything here is about **Lens Flare**. Glare keeps MillSaph's own draws.

## What is a law, what is a table

| Part | Law | Data | Code |
|---|---|---|---|
| Rays: turn and length of each line | exact, linear in the seed | 64 lines x 4 constants | `src/halide/lensflare_draws.h`, `glare_elements.h` `rays_value` |
| Angular noises: shape | exact (B-spline, cells, octaves) | none | `glare_elements.h` `polar_noises` |
| Angular noises: draws | one sequence, index law exact | 1 table (D) | `src/effects/lensflare_noise_draws.c` |
| Boil layers | blend law exact | ~1,000 tables | same |
| Irregular polygons, rays' streaks | not recovered | none | MillSaph's own (statistics matched) |
| Streak photos' shards | not draws: the lens's images | each shard's place, turn, size | `texture_stats.py` `shard_list` |

The draws' generator itself was not identified (see "Generator hunt"), which is why the draws
are tables.

## Rays

- `ray_number` N draws floor(N / 2) lines through the centre (both spokes of a line share one
  angle and one length); N = 1 draws nothing. Spacing 180 / lines degrees; line k at
  `rotate` + k x spacing, counterclockwise.
- Seed: s' = floor(`rand_seed`) mod 2^20 (negative seeds wrap: -1 gives 1048575; 2^24 gives 0).
- Line k's draw: u_k = frac(c_k + a_k s'), exactly linear in s' (residuals ~0.003, the
  measurement's own, over s' = 0 .. 10^6 and through the modulo up to 10^9).
- Turn: `jitter` x spacing x (u_k - 0.5). Length: min + (max - min) u'_k over `radius_range`,
  u'_k from a second set of constants (same law). Turns and lengths are independent.
- The same draws whatever `ray_number`: line k always reads line k's constants.
- Constants: `lensflare_draws.h` as 32-bit fixed point, u computed in exact uint32
  arithmetic. Lines 0-2 measured on 2-6 rays (widest spacing), 3-15 on 32 rays, 16-63 on 130
  rays. Accuracy: ~0.5 deg on lines 1-3, 0.03 of the spacing beyond, lengths ~0.01.

## Angular noises (`noise_brightness`, the radius noise `r_noise_*`)

- The noise depends only on the angle theta around the element (atan2 from +x,
  counterclockwise, y up): not on the element's index, position or radius.
- Seed: floor(`rand_seed`); it does not wrap (2^16, 2^20, 2^24 give other draws).
- Cells: K = 2 floor(1.75 f) per turn for frequency f; cell p (0 .. K-1) starts at -180 deg.
- No cell (f < 4/7, K = 0): a constant. Octave 0: the spline read at its start,
  0.5 (draw(s - 1) + draw(s)), boiling between layers like the controls (906 layer / seed
  pairs, max err 0.0021; along animated paths corr >= 0.99999). Seed 0 reads draw -1, measured
  per layer and kept before each table. Octaves >= 1: constants measured on stills (seeds
  0 .. 20, `lensflare_style.c` FLAT_DRAWS; the same law fits octave 1 only within 0.015).
- Shape: a periodic uniform quadratic B-spline of the cells' controls:

      x = (theta + 180) / 360 K;  y = x - 1;  i = floor(y);  u = y - i
      n = 0.5 (1-u)^2 c(i) + (0.5 + u - u^2) c(i+1) + 0.5 u^2 c(i+2),  c(k) = draw((k mod K) + seed)

- Draw index (both noises, every octave): **seed + cell + 9999 [radius noise] + 2^20 x octave**,
  all read from one sequence D. Checked on octaves 1-3 (maxdiff <= 0.02).
- Octaves: octave k has 2^k K cells, weighted 0.5^k (weights normalised: 2/3, 1/3 for two).
  `octaves_scale` has no effect.
- Radius noise: radius x (min + (max - min) n), no boil, no hotspot dependence.
- `blur_theta_map` b: a triangle of half-width 0.21 b of the sector (two boxes of that width).
- `repeats` r: the noise runs across each repeat (u' = frac(u r)), restarting in each one.
  An element whose noises equal the previous noisy element's reuses that one's repeats.

### Boil (`noise_boil_speed`, noise_brightness only)

- On a still, boil does not change with the frame. It moves the noise with the hotspot:
  z = boil x (hotspot - (W/2 + 0.5, H/2 - 0.5)) / 320 px at 1920 x 1080 (= W / 6), per axis.
- The controls blend bilinearly between whole-z "layers" (lx, ly) = floor(z) and its neighbours.
  Octave k reads its own layers at 2^k z. Only boil x offset matters (not the pivot, not the
  element's place).
- Layer (0, 0) is D. The other layers are independent sequences with no structure found: not D
  at any offset tested (to 2^20, multiples of 2^20), not linear in the layer, not a common hash.
  They are measured one by one.

## The tables

`src/halide/lensflare_noise_layout.h` (layout) and `src/effects/lensflare_noise_draws.c`
(32-bit words), both written by `tools/measure/noise_draws.py` from the measured `.npy` files.
The kernel `ms_lensflare_draw` gets the words as an input (`noise_draws`), one copy for all
APIs.

- An index per (noise, octave, layer): first draw and count; then the draws, 16 bits each
  (fraction of 65535), two per word.
- Past a table's count, or in a layer not measured, MillSaph's own uniform draws take over
  (`glare_elements.h` `noise_draw`). This is where the remaining mismatches come from.
- Coverage: octave 0 for |lx| <= ~10, |ly| <= ~6 (96 % of the presets' weight over the
  whole frame), octave 1 ~90 %, octave 2 partly, octave 3 near the centre and along the
  presets' boils at the browser pictures' hotspot (lx -13..-2, ly 1..7). Octave-0 tables near the centre are long
  (8,284 draws for lx -3..3, |ly| <= 2; 2,524 for |lx| 3..8), for high-frequency boiling
  elements (they_came_at_night, canon_sumire).

## Measuring

The reference only renders in Nuke's interface (headless without a licence: no image). Without
a licence it draws an opaque red cross (its mask: a render at brightness 1e-6 on black, the
only lit pixels) and renders only a 1920 x 1080 window centred on the format. Measure elements
small and inside that window, and leave the cross's pixels out.

- Noises: single polar flares with a flat profile, `noise_width` 0.5, softness 2 (the
  threshold is then linear: v = 0.5 + 2 (b - 0.5) gives the raw noise). The curve around a
  ring gives 34 controls per render by inverting the B-spline; seeds step by 30 so successive
  renders overlap and agree (spread is the measurement noise, sd ~0.004).
- A boil layer (lx, ly): hotspot at the centre + 320 (lx, ly) / 4, boil 4 (z exactly whole).
- Rays: lines' angles from the peaks of energy around a ring (`look.py` `line_angles`),
  20 to 60 seeds per line, fitted u = frac(c + a s').
- A no-cell constant per layer: the element's flat brightness with z on the layer, seeds 0,
  15 and 1 .. 4 (`C0_layers.json`: "layers": {"lx,ly": {"draw_minus1", "const"}}).
- After measuring: `python3 tools/measure/noise_draws.py <measured folder>`, rebuild, and
  compare renders (`lf_hd.py`, `lf_compare_nk.py`).

## Generator hunt (not found)

- D (rank-normalised, so measurement bends don't matter) compared with each candidate at every
  index offset in [-2^20, 2^20] by FFT cross-correlation. The detector finds a planted hash
  (with bumps and noise like the measurement's) at corr 0.997; chance is ~0.02.
- Excluded (all <= 0.03): integer hashes (Wang, murmur3 fmix32, lowbias32, triple32,
  pcg_hash, Jenkins 32-bit, xorshift32, the shader-classic (n << 13) ^ n, Knuth, one LCG step:
  MSVC, glibc, Numerical Recipes), each read 6 ways; float hashes fract(sin(x) 43758.5453)
  (x, 12.9898 x, 78.233 x; float and double), Hoskins hash11; reseeding per index (glibc
  srand(n) rand(), std::mt19937(n), Python random.seed(n)); streams (MT19937, glibc, MSVC,
  ANSI, minstd).
- D shows no structure: lags 1 .. 32768 and XOR neighbours (bits 0 .. 15) are uniform, |corr|
  < 0.013. A well-mixed custom hash cannot be identified from ~8-bit outputs.
- Rays' constants: no LCG chain between lines (14 known multipliers, powers 1 .. 8, low-bit
  errors tolerated), no lattice, no progression over k.
