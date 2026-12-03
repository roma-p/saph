#!/usr/bin/env python3
# The statistics of a lens's image (a photograph of a caustic, a reflection, a smear, a ring,
# dust...) that MillSaph's "measured" texture is generated from (lensflare_generator.cpp
# ms_lensflare_texture): numbers only, no pixel of the image kept.
#
#   python3 tools/measure/texture_stats.py <Effect.json> [image name ...]
#       prints the statistics of the images of ~/millsaph_measure/presets/<Effect>.json
#
# As a module: measure(image[, shown]) -> {"aspect", "centres", "ellipse", "profile", "detail",
# "chroma", "specks"} (or None), image a lens's {"xdim", "ydim", "elnum", "pixels"} (8 bits,
# base64, row 0 at the top), read as the lens reads it (bytes / 255); shown < 1: for an element
# showing the disc of that radius alone (image_scale_size 1 / shown), the detail, chroma and
# specks measured there (the shape still from all of it).
#
# Coordinates q: the image's centre at 0, y up, 1 = half its shorter side (the disc inscribed
# in its centred square: what an element shows at image_scale_size 1).
#   centres  each channel's centroid (weights: the channel above its 5th percentile)
#   ellipse  [elongation, angle]: the luma's second moments around its centroid, an ellipse of
#            axes ratio `elongation` (>= 1, at most 8), its long axis at `angle` degrees (CCW
#            from +x); rho = sqrt((d.a)^2 / e + (d.b)^2 e) (area kept), d = q - a centre
#   profile  each channel's mean over rho in PROFILE_BINS bins from 0 to PROFILE_REACH (3
#            lists, 0..1)
#   detail   [contrast, frequency, slope, anisotropy, angle, skew]: what the profile leaves,
#            luma / the profile's luma where it is lit: its standard deviation, the frequency
#            under which half its power lies (cycles per unit q), the slope of its power
#            spectrum (log power / log frequency), its streaks (structure tensor: anisotropy
#            0..1, their angle in degrees) and the lognormal shape s giving its quartile
#            skewness (spread and skew from the quartiles: the specks left out)
#   chroma   the standard deviation of each channel's own departure from the luma's (colour
#            noise)
#   specks   [density, size]: isolated bright points per unit q^2, their mean half width (q)
#   shards   (streak photos: sharp elongated bright pieces holding most of the light) [count,
#            their distance to the centre (mean, sd), axis angle (mean, sd, degrees), length
#            (mean, sd), width (half maximum), sharpness (the exponent of their profile across:
#            2 a gaussian, larger sharper), how much they point at the centre (0..1), their share
#            of the light, their peak, each channel's offset across (in widths) and along (in
#            lengths): the colour fringes, their colour (largest channel 1)]
#   shard_list  each of those shards and of the stubbier pieces (2 to 3 widths long), the most
#            light first, at most 8: [x, y, angle (degrees, its axis pointing away from the centre), length, width,
#            peak], so that they lie where the image has them
import base64
import json
import math
import os
import sys

import numpy as np

PROFILE_BINS = 32
PROFILE_REACH = 1.6
SHARD_WIDTH = 0.2  # the widest a shard is (q): wider pieces are smears, left to the profile
SHARD_LISTED = 2.0  # the least length / width of a piece listed (3 in the statistics)
LUMA = np.array([0.2126, 0.7152, 0.0722])
SIDE = 256  # the shorter side the statistics are measured at


def decode(image):
    try:
        w, h, c = int(image["xdim"]), int(image["ydim"]), int(image.get("elnum", 3))
        data = base64.b64decode(image["pixels"])
        if int(image.get("channel_bytes", 1)) != 1 or len(data) < w * h * c or c not in (1, 3):
            return None
    except (KeyError, TypeError, ValueError):
        return None
    a = np.frombuffer(data, np.uint8)[:w * h * c].reshape(h, w, c).astype(np.float64) / 255.0
    return np.repeat(a, 3, 2) if c == 1 else a


def _shrink(a):
    h, w = a.shape[:2]
    k = max(1, min(h, w) // SIDE)
    if k > 1:
        a = a[:h // k * k, :w // k * k].reshape(h // k, k, w // k, k, 3).mean((1, 3))
    return a


def _grid(h, w):
    half = min(h, w) / 2.0
    y, x = np.mgrid[0:h, 0:w]
    return (x + 0.5 - w / 2.0) / half, (h / 2.0 - y - 0.5) / half, half


def _rho(qx, qy, centre, e, angle):
    dx, dy = qx - centre[0], qy - centre[1]
    ca, sa = math.cos(angle), math.sin(angle)
    along, across = dx * ca + dy * sa, -dx * sa + dy * ca
    return np.sqrt(along * along / e + across * across * e)


def _profile(v, rho):
    idx = np.minimum((rho / PROFILE_REACH * PROFILE_BINS).astype(int), PROFILE_BINS - 1)
    s = np.bincount(idx.ravel(), v.ravel(), PROFILE_BINS)
    n = np.bincount(idx.ravel(), None, PROFILE_BINS)
    out = np.where(n > 0, s / np.maximum(n, 1), np.nan)
    good = np.flatnonzero(n > 0)
    if good.size == 0:
        return np.zeros(PROFILE_BINS)
    return np.interp(np.arange(PROFILE_BINS), good, out[good])


def model(profile, centres, shape, qx, qy):
    """The profile part of the texture at (qx, qy) (as the generator reads it): [.., 3]."""
    e, angle = shape[0], math.radians(shape[1])
    out = []
    for ch in range(3):
        rho = _rho(qx, qy, centres[ch], e, angle)
        t = np.clip(rho / PROFILE_REACH * PROFILE_BINS - 0.5, 0, PROFILE_BINS - 1)
        out.append(np.interp(t, np.arange(PROFILE_BINS), profile[ch]))
    return np.stack(out, -1)


def _blur(a, sigma):
    h, w = a.shape
    fy, fx = np.meshgrid(np.fft.fftfreq(h), np.fft.fftfreq(w), indexing="ij")
    g = np.exp(-2 * (math.pi * sigma) ** 2 * (fx * fx + fy * fy))
    return np.real(np.fft.ifft2(np.fft.fft2(a) * g))


def _spectrum(d, half):
    """(frequency of half the power in cycles per unit q, slope of log power over log
    frequency between 2 and 64 cycles a side)."""
    h, w = d.shape
    win = np.outer(np.hanning(h), np.hanning(w))
    p = np.abs(np.fft.fft2((d - d.mean()) * win)) ** 2
    fy, fx = np.meshgrid(np.fft.fftfreq(h), np.fft.fftfreq(w), indexing="ij")
    f = np.hypot(fx, fy) * half  # cycles per unit q
    ok = f > 0
    order = np.argsort(f[ok])
    fs, ps = f[ok][order], p[ok][order]
    cum = np.cumsum(ps)
    fhalf = float(np.interp(cum[-1] / 2, cum, fs)) if cum[-1] > 0 else 1.0
    bins = np.geomspace(1.0 / half * 2, 0.5 * half, 25)
    idx = np.digitize(f.ravel(), bins) - 1
    sel = (idx >= 0) & (idx < 24)
    pw = np.bincount(idx[sel], p.ravel()[sel], 24) / np.maximum(np.bincount(idx[sel], None, 24), 1)
    fc = np.sqrt(bins[:-1] * bins[1:])
    lo, hi = 2.0, min(64.0, 0.4 * half)
    use = (pw > 0) & (fc >= lo) & (fc <= hi)
    slope = float(np.polyfit(np.log(fc[use]), np.log(pw[use]), 1)[0]) if use.sum() > 3 else -3.0
    return fhalf, slope


def _orientation(d):
    gy, gx = np.gradient(d)
    gy = -gy
    jxx, jyy, jxy = (gx * gx).sum(), (gy * gy).sum(), (gx * gy).sum()
    tr = jxx + jyy
    if tr <= 0:
        return 0.0, 0.0
    aniso = math.sqrt((jxx - jyy) ** 2 + 4 * jxy * jxy) / tr
    grad = 0.5 * math.degrees(math.atan2(2 * jxy, jxx - jyy))
    return aniso, (grad + 90) % 180


def _lognormal_shape(bowley):
    # s of the lognormal with that quartile skewness: tanh(0.6745 s / 2), |s| <= 2
    return float(np.clip(2.0 * math.atanh(bowley) / 0.6745, -2.0, 2.0))


def _specks(l, half):
    from numpy.lib.stride_tricks import sliding_window_view as win
    big = win(np.pad(l, 7, mode="edge"), (15, 15)).mean((-1, -2))
    w5 = win(np.pad(l, 2, mode="edge"), (5, 5)).reshape(l.shape + (25,))
    others = np.delete(w5, 12, -1).max(-1)
    peak = np.percentile(l, 99.5)
    found = (l > others) & (l - big > 0.12 * max(peak, 1e-6))
    n = int(found.sum())
    if n == 0:
        return 0.0, 0.0
    # their size: where the bump falls to half, from its mean over the 5 x 5 window
    lift = (w5.mean(-1) - big)[found] / np.maximum((l - big)[found], 1e-9)
    size = float(np.clip(np.mean(np.sqrt(np.clip(lift, 0.01, 1))) * 2.5, 0.5, 4.0)) / half
    area = l.size / (half * half)
    return n / area, size


def _label(mask):
    """Connected components (4-neighbours) of a boolean image: labels (0: none), count."""
    h, w = mask.shape
    lab = np.where(mask, np.arange(1, h * w + 1).reshape(h, w), 0)
    big = h * w + 1
    while True:
        m = np.where(mask, lab, big)
        n = m.copy()
        n[1:] = np.minimum(n[1:], m[:-1])
        n[:-1] = np.minimum(n[:-1], m[1:])
        n[:, 1:] = np.minimum(n[:, 1:], m[:, :-1])
        n[:, :-1] = np.minimum(n[:, :-1], m[:, 1:])
        n = np.where(mask, n, 0)
        if np.array_equal(n, lab):
            break
        lab = n
    ids = np.unique(lab[lab > 0])
    out = np.zeros_like(lab)
    for i, v in enumerate(ids):
        out[lab == v] = i + 1
    return out, len(ids)


def _circular(angles, weights):
    """Mean and spread (degrees) of axes (mod 180)."""
    t = np.radians(np.asarray(angles)) * 2
    wsum = max(np.sum(weights), 1e-12)
    c, s = np.sum(weights * np.cos(t)) / wsum, np.sum(weights * np.sin(t)) / wsum
    r = min(math.hypot(c, s), 1.0)
    mean = math.degrees(math.atan2(s, c)) / 2 % 180
    spread = math.degrees(math.sqrt(max(-2 * math.log(max(r, 1e-6)), 0))) / 2
    return mean, spread


def _shards(a, l, qx, qy, half):
    """The sharp thin elongated bright pieces of an image (a coloured streak photo): each one
    [x, y, angle (degrees, pointing away from the centre), length, width, peak] one after the
    other, and their statistics [count, distance mean, sd, angle mean, sd (degrees), length
    mean, sd, width, sharpness, aligned, share, peak, separation across (3, in widths), along
    (3, in lengths), colour (3)]; None when such pieces do not hold most of the image's
    light."""
    top = np.percentile(l, 99.9)
    if top <= 0:
        return None
    lab, n = _label(l > 0.2 * top)
    found = []
    for i in range(1, n + 1):
        m = lab == i
        if m.sum() < 6:
            continue
        w = l[m]
        sw = w.sum()
        cx, cy = (qx[m] * w).sum() / sw, (qy[m] * w).sum() / sw
        dx, dy = qx[m] - cx, qy[m] - cy
        cov = np.array([[(w * dx * dx).sum(), (w * dx * dy).sum()],
                        [(w * dx * dy).sum(), (w * dy * dy).sum()]]) / sw
        vals, vecs = np.linalg.eigh(cov)
        ax, ay = vecs[0, 1], vecs[1, 1]
        if ax * cx + ay * cy < 0:  # (pointing away from the centre)
            ax, ay = -ax, -ay
        bx, by = -ay, ax
        length = math.sqrt(12 * max(vals[1], 1e-12))
        width = 2.355 * math.sqrt(max(vals[0], 1e-12))
        if length < SHARD_LISTED * width or length < 4.0 / half or width > SHARD_WIDTH:
            continue
        stubby = length < 3 * width  # (listed only, not in the statistics)
        # the profile across, near the middle: widths at half and a tenth of its peak
        tx, ty = qx - cx, qy - cy
        along, across = tx * ax + ty * ay, tx * bx + ty * by
        near = (np.abs(along) < length / 4) & (np.abs(across) < 3 * width)
        if near.sum() > 4:
            pk = l[near].max()
            half_up, tenth_up = near & (l > 0.5 * pk), near & (l > 0.1 * pk)
            w50 = np.abs(across[half_up]).max() if half_up.any() else width / 2
            w10 = np.abs(across[tenth_up]).max() if tenth_up.any() else width
            ratio = max(w10 / max(w50, 0.5 / half), 1.05)
        else:
            ratio = 1.82
        sep, alg, col = [], [], []
        for ch in range(3):
            v = a[..., ch][m]
            sv = max(v.sum(), 1e-12)
            ox, oy = (qx[m] * v).sum() / sv - cx, (qy[m] * v).sum() / sv - cy
            sep.append((ox * bx + oy * by) / width)
            alg.append((ox * ax + oy * ay) / length)
            col.append(v.mean())
        dist = math.hypot(cx, cy)
        aligned = abs((cx * ax + cy * ay) / dist) if dist > 0.1 else 1.0
        found.append(dict(e=sw, x=cx, y=cy, turn=math.degrees(math.atan2(ay, ax)) % 360,
                          dist=dist, angle=math.degrees(math.atan2(ay, ax)) % 180,
                          length=length, width=width, ratio=ratio, aligned=aligned,
                          peak=w.max(), sep=sep, alg=alg, col=col, stubby=stubby))
    every = sorted(found, key=lambda f: -f["e"])[:8]
    found = [f for f in found if not f["stubby"]]
    if not found:
        return None
    energy = np.array([f["e"] for f in found])
    share = energy.sum() / max(l.sum(), 1e-12)
    if share < 0.5:
        return None
    found = sorted(found, key=lambda f: -f["e"])[:8]
    wts = np.array([f["e"] for f in found])
    wts = wts / wts.sum()
    avg = lambda k: float(np.sum(wts * np.array([f[k] for f in found])))  # noqa: E731
    sd = lambda k: float(np.sqrt(np.sum(  # noqa: E731
        wts * (np.array([f[k] for f in found]) - avg(k)) ** 2)))
    am, asd = _circular([f["angle"] for f in found], wts)
    ratio = avg("ratio")
    sharp = math.log(math.log(10) / math.log(2)) / math.log(max(ratio, 1.05))
    col = np.sum(wts[:, None] * np.array([f["col"] for f in found]), 0)
    col = col / max(col.max(), 1e-9)
    listed = [v for f in every for v in (f["x"], f["y"], f["turn"], f["length"], f["width"],
                                         f["peak"])]
    return listed, [len(found), avg("dist"), sd("dist"), am, asd, avg("length"), sd("length"),
            avg("width"), float(np.clip(sharp, 1.0, 8.0)), avg("aligned"), float(share),
            avg("peak")] + [float(np.sum(wts * np.array([f["sep"][c] for f in found])))
                            for c in range(3)] + \
        [float(np.sum(wts * np.array([f["alg"][c] for f in found]))) for c in range(3)] + \
        [float(v) for v in col]


_CACHE = {}


def measure(image, shown=1.0):
    key = (image.get("xdim"), image.get("ydim"), image.get("elnum"), hash(str(image.get("pixels"))),
           shown)
    if key not in _CACHE:
        _CACHE[key] = _measure(image) if shown >= 1.0 else _measure_shown(image, shown)
    return _CACHE[key]


def _measure_shown(image, shown):
    # An element showing the disc of radius `shown` (q) alone: the image's shape (centres,
    # ellipse, profile, shards) from all of it, the rest (the detail, colour noise, specks) from
    # the centred square around that disc, in the whole image's units (q).
    out = measure(image)
    a = decode(image)
    if out is None or a is None:
        return out
    h, w = a.shape[:2]
    half = min(h, w) / 2.0 * shown
    y0, x0 = max(int(round(h / 2.0 - half)), 0), max(int(round(w / 2.0 - half)), 0)
    side = max(int(round(2 * half)), 8)
    crop = a[y0:y0 + side, x0:x0 + side]
    pixels = (np.clip(crop, 0, 1) * 255 + 0.5).astype(np.uint8)
    inner = _measure({"xdim": crop.shape[1], "ydim": crop.shape[0], "elnum": 3,
                      "pixels": base64.b64encode(pixels.tobytes()).decode()})
    if inner is None:
        return out
    out = dict(out)
    detail = list(inner["detail"])
    detail[1] = round(detail[1] / shown, 3)  # (cycles per unit q of the whole image)
    out["detail"] = detail
    out["chroma"] = inner["chroma"]
    density, size = inner["specks"]
    out["specks"] = [round(density / (shown * shown), 2), round(size * shown, 4)]
    return out


def _measure(image):
    a = decode(image)
    if a is None or a.max() <= 0:
        return None
    full_aspect = a.shape[1] / float(a.shape[0])
    a = _shrink(a)
    h, w = a.shape[:2]
    qx, qy, half = _grid(h, w)
    centres = []
    for ch in range(3):
        v = a[..., ch]
        wgt = np.maximum(v - np.percentile(v, 5), 0)
        s = wgt.sum()
        centres.append([float((wgt * qx).sum() / s), float((wgt * qy).sum() / s)] if s > 0
                       else [0.0, 0.0])
    l = a @ LUMA
    wgt = np.maximum(l - np.percentile(l, 5), 0)
    s = max(wgt.sum(), 1e-12)
    cx, cy = (wgt * qx).sum() / s, (wgt * qy).sum() / s
    dx, dy = qx - cx, qy - cy
    cov = np.array([[(wgt * dx * dx).sum(), (wgt * dx * dy).sum()],
                    [(wgt * dx * dy).sum(), (wgt * dy * dy).sum()]]) / s
    vals, vecs = np.linalg.eigh(cov)
    e = float(min(math.sqrt(max(vals[1], 1e-12) / max(vals[0], 1e-12)), 8.0))
    angle = float(math.degrees(math.atan2(vecs[1, 1], vecs[0, 1])) % 180)
    shape = [round(e, 4), round(angle, 2)]
    profile = np.array([_profile(a[..., ch], _rho(qx, qy, centres[ch], e, math.radians(angle)))
                        for ch in range(3)])
    base = model(profile, centres, shape, qx, qy)
    bl = base @ LUMA
    lit = bl > 0.2 * bl.max()
    ratio = np.where(lit, l / np.maximum(bl, 1e-9), 1.0)
    rl = ratio[lit]
    # robust: the specks (sparse, counted apart) leave the spread and the skew alone
    q1, q2, q3 = np.percentile(rl, [25, 50, 75]) if rl.size else (1.0, 1.0, 1.0)
    contrast = float(np.clip((q3 - q1) / 1.349, 0.0, 3.0))  # (a gaussian's sd)
    bowley = float(np.clip((q3 + q1 - 2 * q2) / max(q3 - q1, 1e-9), -0.95, 0.95))
    # the detail as it shows (the departure from the profile, lit pixels), its spectrum and
    # its streaks
    d = (l - bl) * _blur(lit.astype(float), 2.0)
    fhalf, slope = _spectrum(d, half)
    aniso, streaks = _orientation(d)
    chroma = 0.0
    if rl.size:
        dev = [(a[..., ch] / np.maximum(base[..., ch], 1e-9) - ratio)[lit] for ch in range(3)
               if base[..., ch][lit].mean() > 0.05 * bl[lit].mean()]
        chroma = float(np.clip(np.mean([x.std() for x in dev]), 0, 2)) if dev else 0.0
    density, size = _specks(l, half)
    shards = _shards(a, l, qx, qy, half)
    r = lambda v, n=4: round(float(v), n)  # noqa: E731
    out = {
        "aspect": r(full_aspect),
        "centres": [r(v) for c in centres for v in c],
        "ellipse": shape,
        "profile": [[r(v, 3) for v in row] for row in profile],
        "detail": [r(contrast), r(fhalf, 3), r(slope, 3), r(aniso), r(streaks, 2),
                   r(_lognormal_shape(bowley))],
        "chroma": r(chroma),
        "specks": [r(density, 2), r(size)],
    }
    if shards:
        out["shards"] = [r(v) for v in shards[1]]
        out["shard_list"] = [r(v) for v in shards[0]]
    return out


if __name__ == "__main__":
    effect = (sys.argv[1:] or ["LensFlare"])[0]
    path = os.path.expanduser("~/millsaph_measure/presets/%s.json" % effect)
    want = sys.argv[2:]
    seen = set()
    for p in json.load(open(path))["presets"].values():
        lens = p["params"].get("lens") or {}
        for im in lens.get("images", []) if isinstance(lens, dict) else []:
            name = os.path.basename(str(im.get("filename", "")))
            if name in seen or (want and not any(x in name for x in want)):
                continue
            seen.add(name)
            st = measure(im)
            if st:
                print("%-44s %s" % (name[:44], json.dumps({k: v for k, v in st.items()
                                                            if k != "profile"})))
