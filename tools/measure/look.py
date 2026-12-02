# How a render looks to an artist: what lf_hd.py and the look criteria share.
#
#   srgb(x)                       linear -> the viewer's sRGB, clipped at 1 (what is judged)
#   cross_mask(tiny) / fill(img, mask)
#                                 the unlicensed reference's opaque cross (in Nuke's interface:
#                                 the real render with a cross over fixed pixels of the format):
#                                 its pixels from a render at brightness 1e-6 on black (the only
#                                 lit ones); left out of every measure, filled for display only
#   texture_stats(img, center)    the statistics of an element's look (no pixel of it kept):
#                                 mean colour, display percentiles, spectrum, specks,
#                                 orientation, radial profile
#   texture_verdict(ref, ms, center)
#                                 the criteria, each with its threshold: passed or not, and why
#   line_angles(img, center, r0, r1)
#                                 the angles (degrees, CCW from +x, y up) of the lines of a rays
#                                 element: the peaks of the energy around a ring
#
# Images: numpy [h, w, 3] linear floats, top row first (exr.read's), y up for angles.
import numpy as np

LUMA = np.array([0.2126, 0.7152, 0.0722])
CROSS_RGB = np.array([0.604, 0.251, 0.259])  # (the cross's colour, for checks)


def srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, 12.92 * x, 1.055 * np.power(x, 1 / 2.4) - 0.055)


def cross_mask(tiny):
    return np.abs(tiny[..., :3]).max(-1) > 1e-4


def fill(img, mask, iters=32):
    """The masked pixels from the mean of their unmasked neighbours, inwards (display only)."""
    img = np.array(img[..., :3], np.float64)
    m = mask.copy()
    for _ in range(iters):
        if not m.any():
            break
        acc = np.zeros(img.shape)
        cnt = np.zeros(img.shape[:2])
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                if dy or dx:
                    v = ~np.roll(m, (dy, dx), (0, 1))
                    acc += np.roll(img, (dy, dx), (0, 1)) * v[..., None]
                    cnt += v
        put = m & (cnt > 0)
        img[put] = acc[put] / cnt[put][:, None]
        m &= ~put
    return img


def downsample(a, k):
    h, w = a.shape[:2]
    a = a[:h // k * k, :w // k * k]
    return a.reshape(h // k, k, w // k, k, *a.shape[2:]).mean((1, 3))


# ---------------------------------------------------------------- whole presets

def preset_scores(ref, ms, keep):
    """Display-space differences of two renders (keep: the pixels measured)."""
    a, b = srgb(ref[..., :3]), srgb(ms[..., :3])
    la, lb = a @ LUMA, b @ LUMA
    sat = lambda x: x.max(-1) - x.min(-1)  # noqa: E731
    k8 = downsample(keep.astype(float), 8) > 0.999
    return {
        "disp": float(np.abs(a - b)[keep].mean()),
        "disp_coarse": float(np.abs(downsample(a, 8) - downsample(b, 8))[k8].mean()),
        "lum": float(lb[keep].mean() / max(la[keep].mean(), 1e-9)),
        "sat": float(sat(b)[keep].mean() / max(sat(a)[keep].mean(), 1e-9)),
        "energy": float(ms[..., :3][keep].sum() / max(ref[..., :3][keep].sum(), 1e-12)),
    }


# ---------------------------------------------------------------- textures

def _spectrum(l):
    """Radially averaged power spectrum of a luma image: (slope of log power vs log frequency,
    the frequency below which half the (non-DC) power lies, in cycles per pixel)."""
    l = l - l.mean()
    h, w = l.shape
    win = np.outer(np.hanning(h), np.hanning(w))
    p = np.abs(np.fft.fftshift(np.fft.fft2(l * win))) ** 2
    fy, fx = np.meshgrid(np.fft.fftshift(np.fft.fftfreq(h)), np.fft.fftshift(np.fft.fftfreq(w)),
                         indexing="ij")
    f = np.hypot(fx, fy)
    fmin = 1.0 / max(h, w)
    bins = np.geomspace(fmin, 0.5, 49)  # log-spaced: low frequencies resolved
    idx = np.digitize(f.ravel(), bins) - 1
    ok = (idx >= 0) & (idx < 48)
    power = np.bincount(idx[ok], p.ravel()[ok], 48)
    count = np.bincount(idx[ok], minlength=48)
    radial = power / np.maximum(count, 1)
    fc = np.sqrt(bins[:-1] * bins[1:])
    good = radial > 0
    slope = float(np.polyfit(np.log(fc[good]), np.log(radial[good]), 1)[0]) if good.sum() > 4 else 0.0
    cum = np.cumsum(power)
    half = float(np.interp(cum[-1] / 2, cum, fc)) if cum[-1] > 0 else 0.0
    return slope, half


def _specks(l):
    """Isolated bright points: strict maxima over 5x5, 0.06 (display) above their 15x15 mean."""
    from numpy.lib.stride_tricks import sliding_window_view as win
    big = win(np.pad(l, 7, mode="edge"), (15, 15)).mean((-1, -2))
    w5 = win(np.pad(l, 2, mode="edge"), (5, 5)).reshape(l.shape + (25,))
    others = np.delete(w5, 12, -1).max(-1)  # (the 24 neighbours: a strict maximum)
    return int(((l > others) & (l - big > 0.06)).sum())  # 0.06: display units


def _orientation(l):
    """Structure tensor over the image: (anisotropy 0..1, dominant angle of the streaks in
    degrees 0..180, CCW from +x, y up)."""
    gy, gx = np.gradient(l)
    gy = -gy  # y up
    jxx, jyy, jxy = (gx * gx).sum(), (gy * gy).sum(), (gx * gy).sum()
    tr = jxx + jyy
    if tr <= 0:
        return 0.0, 0.0
    d = np.sqrt((jxx - jyy) ** 2 + 4 * jxy * jxy)
    grad_angle = 0.5 * np.degrees(np.arctan2(2 * jxy, jxx - jyy))
    return float(d / tr), float((grad_angle + 90) % 180)  # streaks across the gradients


def _radial(l, center, n=48):
    h, w = l.shape
    y, x = np.mgrid[0:h, 0:w]
    r = np.hypot(x + 0.5 - center[0], (h - y - 0.5) - center[1])
    rmax = r.max()
    idx = np.minimum((r / rmax * n).astype(int), n - 1)
    return np.bincount(idx.ravel(), l.ravel(), n) / np.maximum(np.bincount(idx.ravel(), None, n), 1)


def texture_stats(img, center, keep=None):
    """An element's look (img: the element alone, linear; center: its centre in pixels, x
    right, y up). keep: pixels measured (default all)."""
    rgb = np.asarray(img[..., :3], np.float64)
    keep = np.ones(rgb.shape[:2], bool) if keep is None else keep
    if not keep.all():
        rgb = np.where(keep[..., None], rgb, fill(rgb, ~keep))
    d = srgb(rgb) @ LUMA
    l = d
    slope, half = _spectrum(l)
    aniso, angle = _orientation(l)
    return {
        "mean_rgb": rgb[keep].mean(0).tolist(),
        "pct": np.percentile(d[keep], [10, 50, 90]).tolist(),
        "slope": slope, "half_freq": half,
        "specks": _specks(l),
        "aniso": aniso, "angle": angle,
        "radial": _radial(l, center).tolist(),
    }


def texture_verdict(ref, ms, center, keep=None):
    """The look criteria (thresholds: tools/measure/README.md), each (passed, measured)."""
    a, b = texture_stats(ref, center, keep), texture_stats(ms, center, keep)
    ma, mb = np.array(a["mean_rgb"]), np.array(b["mean_rgb"])
    out = {}
    out["mean_colour"] = (bool(np.all(np.abs(mb - ma) <= 0.05 * np.maximum(ma, ma.max() * 0.1))),
                          (ma.round(4).tolist(), mb.round(4).tolist()))
    dp = np.abs(np.array(b["pct"]) - np.array(a["pct"]))
    out["percentiles"] = (bool(dp.max() <= 0.04), (np.round(a["pct"], 3).tolist(),
                                                    np.round(b["pct"], 3).tolist()))
    hf = b["half_freq"] / max(a["half_freq"], 1e-9)
    out["spectrum"] = (bool(0.8 <= hf <= 1.25 and abs(b["slope"] - a["slope"]) <= 0.2 * abs(a["slope"]) + 0.1),
                       (round(a["slope"], 2), round(b["slope"], 2), round(hf, 2)))
    sr = (b["specks"] + 1) / (a["specks"] + 1)
    out["specks"] = (bool(0.5 <= sr <= 2), (a["specks"], b["specks"]))
    dang = abs((b["angle"] - a["angle"] + 90) % 180 - 90)
    out["orientation"] = (bool(abs(b["aniso"] - a["aniso"]) <= 0.1 and (a["aniso"] < 0.2 or dang <= 10)),
                          (round(a["aniso"], 2), round(b["aniso"], 2), round(dang, 1)))
    ra, rb = np.array(a["radial"]), np.array(b["radial"])
    corr = float(np.corrcoef(ra, rb)[0, 1]) if ra.std() > 0 and rb.std() > 0 else 1.0
    out["radial"] = (corr >= 0.9, round(corr, 3))
    return out


# ---------------------------------------------------------------- rays

def line_angles(img, center, r0, r1, step=0.25, rel=0.15):
    """The lines of a rays element (alone, linear): the peaks of its energy over a ring r0..r1
    around center (pixels, x right, y up), degrees CCW from +x; peaks above rel x the largest."""
    l = np.asarray(img[..., :3], np.float64) @ LUMA
    h, w = l.shape
    n = int(round(360 / step))
    acc = np.zeros(n)
    for r in np.linspace(r0, r1, 24):
        t = np.radians(np.arange(n) * step)
        x = center[0] + r * np.cos(t) - 0.5
        y = h - (center[1] + r * np.sin(t)) - 0.5
        ok = (x >= 0) & (x < w - 1) & (y >= 0) & (y < h - 1)
        xi, yi = np.floor(x[ok]).astype(int), np.floor(y[ok]).astype(int)
        fx, fy = x[ok] - xi, y[ok] - yi
        v = (l[yi, xi] * (1 - fx) * (1 - fy) + l[yi, xi + 1] * fx * (1 - fy) +
             l[yi + 1, xi] * (1 - fx) * fy + l[yi + 1, xi + 1] * fx * fy)
        acc[ok] += v * r  # (a line's energy over a ring grows with r: keep far lines)
    peak = acc.max()
    if peak <= 0:
        return []
    out = []
    for i in range(n):
        if acc[i] >= rel * peak and acc[i] >= acc[i - 1] and acc[i] > acc[(i + 1) % n]:
            # sub-step: the parabola through the peak and its neighbours
            a, b, c = acc[i - 1], acc[i], acc[(i + 1) % n]
            den = a - 2 * b + c
            off = 0.5 * (a - c) / den if den else 0.0
            out.append(((i + off) * step) % 360)
    return out
