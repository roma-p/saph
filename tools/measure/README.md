# Measuring an effect to recreate it

MillSaph's effects reproduce, as closely as possible, existing OFX effects (the "reference
plugin"), from their renders only: what an effect does is found by rendering chosen images
through it in Nuke and fitting a model to the results. Nothing comes from the reference
plugin's binary (no disassembly, no strings, no hooking), only from its renders, its
parameters as Nuke shows them, and its public documentation.

This folder has the tools; `HANDOFF.md` has the working rules of the project.

## Tools

| File | What |
|---|---|
| `nuke_measure.py` | In Nuke. `describe`: every knob of an effect's nodes (default, range, choices, tooltip). `jobs`: renders a list of cases with the reference node and MillSaph's. Node classes of each effect: its `EFFECTS` table. |
| `reference_presets.py` | The reference's presets, read from its preset files (names, tags, settings), one JSON per effect in `~/millsaph_measure/presets/`, for MillSaph's equivalent presets. |
| `nuke_presets.py` | In Nuke. A few of the reference's presets as Nuke shows them once loaded by hand (its Load Preset): `create` one node per preset of a list, `dump` their knobs, to check how the preset files' settings become knobs (units, renamed settings). |
| `convert_presets.py` | MillSaph's presets (`presets/<effect>/`) from `reference_presets.py`'s: settings renamed, widths / 8 (and the other factors measured with `nuke_presets.py`), choices by name, styles' and lenses' images replaced by MillSaph's generated textures (most "measured" from the image's statistics, `texture_stats.py`). Reports the settings MillSaph does not have yet. |
| `texture_stats.py` | The statistics of a lens's image that MillSaph's "measured" texture is generated from (numbers only, no pixel kept): each channel's centre and mean over an elliptical radius, the detail's contrast, spectrum (half-power frequency, slope), streaks, quartile skew, colour noise, specks; a streak photo's shards (count, place, angle, length, width, sharpness, colour fringes across and along, colour). |
| `preset_jobs.py` | Jobs rendering every preset with the reference (its own styles and lenses) and with MillSaph (its presets) on MillSaph's test picture, to compare them (`nuke_measure.py jobs`, `ms_render.py`, `scores.py`). |
| `probes.py` | Writes the probe images (impulse, step, ramps, levels, colours, noise, alpha, checker) as EXR. |
| `compare.py` | Compares two EXR files or folders: largest and mean difference, where. |
| `exr.py` | Reads and writes uncompressed EXR with numpy (no OpenEXR module). |
| `jobfile.py` | What the tools share: a jobs file read (`load`), a job's frames and their two renders (`frame_names`, `frame_pairs`), the tools' help (their header). |
| `ms_render.py` | MillSaph's renders of a jobs file without Nuke (`build/<mac|lin>/bin/test_host`, `build/<mac|lin>/release/`'s plugin: nothing to install), the same pixels as `nuke_measure.py`'s; as a module, `render()` and `sweep()` to fit a setting by rendering over a range of it. |
| `scores.py` | How close a batch is, job by job: p99.9 of the difference / the reference's peak, L1, energy; the worst first, a summary; `--save`, `--diff` to see what a change did. |
| `sheet.py` | Contact sheets (PNG): reference beside MillSaph, sequences frame by frame. |
| `look.py` | How a render looks to an artist: the viewer's sRGB, the unlicensed reference's cross (mask, filled for display), whole-preset display scores, an element's look statistics and their criteria (`texture_verdict`), the angles of a rays element's lines (`line_angles`). |
| `lf_hd.py` | Lens Flare in HD as the preset browser frames it: `jobs` (any batch re-framed at 1920 x 1080, plus the cross alone), `rank` (display-space scores, worst first), `sheet` (reference with its cross filled, MillSaph, their difference x4: red where the reference is brighter, cyan where MillSaph is), `flip` (A/B GIFs: stills alternate, sequences side by side). |
| `lf_compare_nk.py` | A Nuke script comparing Lens Flare presets by eye: per preset the reference's node, MillSaph's and their Merge difference, on black or a plate, same hotspot and pivot (wipe / flip in the viewer). |
| `noise_draws.py` | Lens Flare's measured noise draws (the `.npy` tables of a measuring folder) into `src/halide/lensflare_noise_layout.h` and `src/effects/lensflare_noise_draws.c`. The laws, the constants' origin and how to measure them: `RANDOM.md`. |
| `bitexact.sh` | Whether a change renders exactly as before: `build/` against a commit built in a worktree, every case of `tools/test_cases.txt` on the CPU and the GPU, byte for byte. |
| `lensflare_parts.sh` | Whether Lens Flare's draw parts draw their rows as its pass for any row does: every preset and a few settings rendered by `millsaph_bench` as in use and all through that pass (profile `lensflare_any`), CPU and GPU, compared. For a change of a part's options (`ms_lensflare.c` `row_part`, `glare_elements.h`). |

Everything goes through `~/millsaph_measure/` (in the home folder: Nuke's interface may not
see a terminal's `/tmp`):

```
~/millsaph_measure/
  probes/            probes.py's images (and any other input image, EXR, uncompressed)
  describe/          nuke_measure.py describe
  jobs/              the jobs files (JSON)
  renders/<batch>/   reference/, millsaph/, jobs.log
  <effect>/          the model (model.py) and notes of each effect
```

The Python tools need numpy (`python3 -m pip install --user numpy` if missing).

## Licence check

The reference plugin draws a watermark when it has no licence (black and a red cross), and
Nuke started without its interface (`nuke -t`) may not find the licence. Every `jobs` run
first compares its BandPass with MillSaph's (the same to 1e-5) and prints the result: a
"NOT LICENSED" line means its renders of that run are useless. If `nuke -t` is not
licensed, run the same jobs from the Script Editor of Nuke's interface:

```python
MILLSAPH_MEASURE = "jobs ~/millsaph_measure/jobs/glow_1.json"
exec(open("/path/to/MillSaph/tools/measure/nuke_measure.py").read())
```

Once a model is in MillSaph, `ms_render.py` renders MillSaph's side of any batch headless
(the reference's still needs Nuke), so that settings can be tried and fitted without
installing (e.g. `sweep()` over an offset, against the reference's render):

```
python3 tools/measure/ms_render.py ~/millsaph_measure/jobs/lensflare_28_ms.json
python3 tools/measure/scores.py ~/millsaph_measure/jobs/lensflare_28_ms.json --save before.json
python3 tools/measure/sheet.py ~/millsaph_measure/jobs/lensflare_28_ms.json sheet.png --crop
```

(Not the Motion Blur: test_host gives no values between frames.)

MillSaph has to be installed in that Nuke (`OFX_PLUGIN_PATH=<MillSaph>/build`, or a copy of
`MillSaph.ofx.bundle` in the OFX folder; an old copy elsewhere, e.g. `/usr/OFX/Plugins`, can
hide the new one).

## Method

1. **Parameters first.** `nuke_measure.py describe <Effect>` gives the knobs, their defaults
   and ranges, the inputs. Read the effect's documentation page too (its purpose, the names
   of its options). Note which widths are normalised: a fraction of the project's width, shown
   in pixels by Nuke; typed values are converted with the current project width, so set the
   project format before typing or setting them.
2. **Probes, one thing at a time.** Render the probes at the defaults, then change one knob at
   a time over a few values (ends, middle, default). An impulse gives a linear filter's kernel
   directly; `impulse_off` shows whether it depends on the level; `step` gives edges and
   borders; `levels` and `colors` give per-level curves and channel mixing; `alpha_ramp`
   shows how alpha is used (straight, premultiplied, ignored). Keep images small (256 x 128):
   batches are fast and the numbers easy to read.
3. **A model in numpy** (`~/millsaph_measure/<effect>/model.py`), fitted to the renders, from
   plain building blocks first. What the effects measured so far turned out to be built from:
   - box blurs: three boxes horizontally then vertically, the rounded radius split into three
     near-equal integers (the remainder to the last boxes), borders mirrored;
   - luma = 5/16 R + 8/16 G + 3/16 B;
   - normalised widths in pixels = value x project width (x the per-axis "Rel" factors), then
     rounded;
   - masks mixing the source and the result by the mask's luma or alpha, often blurred like
     the effect, with an invert option;
   - alpha passed through unless the effect is about alpha;
   - recursive filters running over rows bottom-up (OFX order), which shows in exact
     comparisons.
   Then compare model and renders with `compare.py` and refine with focused batches on what
   still differs. The aim is float precision (about 1e-5 relative); when it stops there, say
   what is left and why (e.g. ties in integer windows) rather than forcing it.
4. **Effects with randomness** (noise, damage, grain): the random generator cannot be
   reproduced from renders. Match what can be measured (what each parameter changes, sizes,
   amounts, statistics, how it moves with the seed and over time) and check by eye with the
   user. **Time effects** (flicker, matching over frames): render sequences (inputs with
   `####`, `"frames"`), and check whether a frame depends on other frames.
5. **Implement in MillSaph** (Halide kernels, `HANDOFF.md`), then run the same jobs on
   MillSaph's node and compare: `compare.py renders/<batch>/reference renders/<batch>/millsaph`.
   Keep each effect's validation batch: it is the regression test of later speed work.
6. **Speed**: `tools/perf/` (bench cases, sweep, Nuke timings against the reference node).

## Judging a look (Lens Flare first)

Scores in linear light, normalised by the peak, at 480 x 270, passed presets that artists
rejected: the bright core weighs everything, a tilted streak or a wrong texture nothing. Now:

- **HD, framed as used**: 1920 x 1080, hotspot where the preset browser's pictures put it
  (`lf_hd.py jobs`), on black (and on a real plate for the final pass).
- **The viewer's sRGB, clipped**: every score on what the artist sees (`look.srgb`).
- **The look criteria of an element** (rendered alone, reference against MillSaph;
  `look.texture_verdict`): statistics only, never the reference's pixels kept.

  | Criterion | Catches | Threshold |
  |---|---|---|
  | mean colour (linear) | tint, punch | within 5 % per channel |
  | display luma percentiles 10 / 50 / 90 | contrast, crushed or burnt | within 0.04 |
  | power spectrum (slope; frequency of half the power) | blur too soft or too sharp | slope within 20 %, frequency x 0.8 .. 1.25 |
  | isolated bright points | "bokeh specks" where there are none | count x 0.5 .. 2 |
  | orientation (structure tensor) | streaks, stretched caustics | anisotropy within 0.1, angle within 10 deg |
  | radial profile from the element's centre | overall shape (ring, disc, ramp) | correlation >= 0.9 |

- **Rays**: each line's angle within 1 deg, its length within 5 % (`look.line_angles`).
- **Looked at, always**: a preset is "good" only once its HD sheet has been looked at by
  someone judging as a compositor would (`lf_hd.py sheet`); the numbers rank, they do not decide.

The reference without its licence: headless Nuke gives no image at all (black, a cross, text);
Nuke's interface renders the real image with an opaque cross over fixed pixels of the format.
`lf_hd.py jobs` adds a `_cross` job (brightness 1e-6: the cross alone); `rank` leaves its
pixels out, `sheet` fills them from their neighbours. It also renders only a 1920 x 1080
window at the centre of the format (black outside, whatever box is requested): above HD,
compare inside that window only.
