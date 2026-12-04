#!/usr/bin/env python3
# MillSaph's presets from the reference's (reference_presets.py's ~/millsaph_measure/presets),
# in MillSaph's settings and units:
#
#   python3 tools/measure/convert_presets.py [Effect ...]     -> presets/<effect>/*.json
#
# One file per preset: {"name": ..., "tags": [...], "converted": true, "params": {name: value}}
# ("converted": written by this script, which replaces only those), values as the
# OFX parameters hold them (widths as fractions of the frame width, choices as indices, colours
# as lists, points as [x, y] fractions, styles and lenses as their JSON text). Applying one:
# every parameter back to its default, then these.
# The conversion (measured by loading presets in the reference, tools/measure/nuke_presets.py):
# widths are the files' value / 8 (a few others, WIDTH_SCALE); some settings were renamed
# (RENAME, SPLIT); some have no effect in a compositing host (DROP); choices are indices into
# the reference's entries, matched to MillSaph's by name. Settings MillSaph does not have yet
# are kept (applying skips them) and reported.
# Needs ~/millsaph_measure/describe/<Effect>.json with both nodes (nuke_measure.py describe).
import base64, json, os, re, sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import texture_stats  # noqa: E402

HOME = os.path.expanduser("~/millsaph_measure")
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
EFFECTS = ["BandPass", "EdgeAwareBlur", "Distort", "EdgeBlur", "RackDefocus", "Glow", "Glint",
           "Glare", "LensFlare", "Flicker", "FlickerMatch", "FlickerMatchColor", "TVDamage",
           "JpegDamage", "PixelSort", "Mosaic"]
# the settings' names in the files -> the parameters'
RENAME = {
    "BandPass": {"scale": "brightness"},
    "Glow": {"width": "glow_width"},
    "Glare": {"type": "style_"},
    "LensFlare": {"lens": "lens_"},
    "RackDefocus": {"highlight_threshold": "hilight_threshold",
                    "chromatic_aberration": "chroma_distort"},
    "TVDamage": {"ghost_amplitude": "ghost_amp", "interference_amplitude": "interference_amp",
                 "frequency": "interference_frequency", "band_frequency": "FF_band_frequency",
                 "band_height": "FF_band_height", "band_shift": "FF_band_shift"},
}
# the reference's default style and lens (its nodes' own): its Default presets
DEFAULT_TEXT = {"Glare": ("Starstrike", "type", "style_"),
                "LensFlare": ("Nikon AF Nikkor 85mm", "lens", "lens_")}
# [x, y] settings that are two parameters
SPLIT = {"blur_rel": ("blur_rel_x", "blur_rel_y"), "amount_rel": ("amount_rel_x", "amount_rel_y"),
         "dots_speed": ("dots_speed_x", "dots_speed_y"),
         "pixel_shift": ("pixel_shift_x", "pixel_shift_y")}
# no effect in a compositing host (layer opacity, After Effects' background layers, ...)
DROP = {"opacity", "scale_source", "scale_background", "light_bg", "eclipse_with_bg",
        "obsolete_style", "wrap", "iterations"}
# widths: the files' value / 8, except these
WIDTH_SCALE = {"threshold_blur": 1 / 32, "thickness": 1 / 2, "ray_length": 1 / 2,
               "_inner_radius": 1 / 2, "inner_radius": 1 / 2, "flare_width": 1 / 5.5}
WIDTH_MIN = {("EdgeBlur", "edge_width"): 0.001}
WIDTHS = {"blur_amount", "blur_amount1", "blur_amount2", "blur_flare", "blur_glare",
          "blur_glint", "blur_lens", "blur_mask", "blur_width", "defocus_width", "edge_smooth",
          "edge_width", "flare_width", "gauss_blur", "glow_width", "size", "smooth_colors",
          "threshold_blur", "thickness", "ray_length", "_inner_radius", "inner_radius", "blur_",
          "occlusion_softness", "scale_widths"}
# points: offsets from the frame's centre in the files
POINTS = {"center", "circle_center", "hotspot", "pivot"}


# A style's or lens's images (textures, photographs) are not taken: each element's image becomes
# one of MillSaph's generated textures (lensflare_style.c): "measured" from the image's
# statistics (texture_stats.py: colours over an elliptical radius, the detail's spectrum,
# streaks, contrast, colour, specks, a streak photo's shards one by one: place, turn, length,
# width, peak; no pixel kept; the "iris" photographs too: smooth soft polygons, no streaks, the
# polygon itself the element's), but the smooth colour fields ("grad" images, mostly shown over
# the whole frame: a plain field of their mean colour). Its seed from the image's name, so that
# one image is one texture.
TEXTURES = [("grad", "field")]


def texture(image, shown=1.0):
    # (shown: the radius of the disc of the image an element shows, 1 / image_scale_size, at
    # most 1: the texture as bright as the image there)
    name = os.path.basename(str((image or {}).get("filename", ""))).lower()
    kind = next((k for word, k in TEXTURES if word in name), "measured")
    seed = sum(ord(c) * (i + 1) for i, c in enumerate(name)) % 997
    out = {"generate": kind, "seed": seed}
    if kind == "field":
        rgb = image_mean(image, per_channel=True)
        if rgb:
            out["color"] = [round(v / max(max(rgb), 1e-6), 4) for v in rgb]
        shape = field_shape(image)
        if shape:
            out["aspect"], out["edges"] = shape
        profiles = field_profiles(image)
        if profiles:
            out["profile_x"], out["profile_y"] = profiles
    if kind == "measured":
        # (the detail as the element shows it, measured in the disc it shows: Reflective's
        # swirls show a caustic photograph's centre at image_scale_size 2, its whole detail
        # made holes in their arcs, its shown disc's passes every look criterion)
        stats = texture_stats.measure(image, round(min(max(shown, 0.05), 1.0), 4))
        if stats is None:
            out["generate"] = "dirt"
        else:
            out.update(stats)
    shown = round(min(max(shown, 0.05), 1.0), 4)
    # (shards: drawn at the image's own peak, where they fall: no scaling to a mean, which
    # would follow where our random draw put them)
    mean = image_mean(image, radius=shown) if "shards" not in out else None
    if mean:  # the texture as bright as the image it stands for
        out["mean"] = mean
        if shown < 1.0:
            out["mean_radius"] = shown
    return out


def field_shape(image):
    # a field's aspect (width / height) and its fades to the edges along x and y: where the
    # image's mean column (row) first reaches half its largest, from each end, as a share of the
    # half side, x 2 (the fade's smoothstep at half there); 0: no fade (bright to the edge)
    try:
        w, h, c = int(image["xdim"]), int(image["ydim"]), int(image.get("elnum", 3))
        data = base64.b64decode(image["pixels"])
        if int(image.get("channel_bytes", 1)) != 1 or len(data) < w * h * c or w * h * c <= 0:
            return None
    except (KeyError, TypeError, ValueError):
        return None
    cols, rows = [0] * w, [0] * h
    for y in range(h):
        line = data[y * w * c:(y + 1) * w * c]
        rows[y] = sum(line)
        for x in range(w):
            cols[x] += sum(line[x * c:(x + 1) * c])

    def fade(profile):
        top = max(profile)
        if top <= 0:
            return 0.0
        n = len(profile)
        reach = []
        for seq in (profile, profile[::-1]):
            k = next((i for i, v in enumerate(seq) if v >= 0.5 * top), 0)
            reach.append(k / (n / 2.0))
        return round(min(2.0 * sum(reach) / 2.0, 1.0), 4)

    return round(w / float(h), 4), [fade(cols), fade(rows)]


FIELD_BINS = 24  # glare_layout.h GLARE_FIELD_BINS


def field_profiles(image):
    # a field's brightness across x and across y: its image's mean column (row), over its
    # channels, in FIELD_BINS bands of its width (height), as a ratio to the whole image's mean
    # (the field then its colour x the x ratio x the y ratio; the reference's field one colour
    # all over, its brightness varying: Hide And Seek's gradient image, blue sides and a dark
    # purple middle, drawn as its brightness alone); None when the image cannot be read
    try:
        w, h, c = int(image["xdim"]), int(image["ydim"]), int(image.get("elnum", 3))
        data = base64.b64decode(image["pixels"])
        if int(image.get("channel_bytes", 1)) != 1 or len(data) < w * h * c or w * h * c <= 0:
            return None
    except (KeyError, TypeError, ValueError):
        return None
    ch = min(c, 3)
    cols, rows = [0] * w, [0] * h
    for y in range(h):
        line = data[y * w * c:(y + 1) * w * c]
        for x in range(w):
            v = sum(line[x * c:x * c + ch])
            cols[x] += v
            rows[y] += v
    mean = sum(cols) / float(w * h)
    if mean <= 0:
        return None

    def bands(sums, n, count):
        out = []
        for b in range(FIELD_BINS):
            lo, hi = b * n // FIELD_BINS, max((b + 1) * n // FIELD_BINS, b * n // FIELD_BINS + 1)
            out.append(round(sum(sums[lo:hi]) / float(hi - lo) / count / mean, 4))
        return out

    # (rows from the image's top: the profile from its bottom, y up as the texture's v)
    return bands(cols, w, h), bands(rows[::-1], h, w)


def image_mean(image, per_channel=False, radius=1.0):
    # an image's mean where a lens shows it (bytes / 255 over its channels, as the lens reads
    # them): in the disc inscribed in its centred square (an image fits by its shorter side;
    # radius: a part of that disc, about its centre), or None
    try:
        w, h, c = int(image["xdim"]), int(image["ydim"]), int(image.get("elnum", 3))
        data = base64.b64decode(image["pixels"])
        if int(image.get("channel_bytes", 1)) != 1 or len(data) < w * h * c or w * h * c <= 0:
            return None
    except (KeyError, TypeError, ValueError):
        return None
    side = min(w, h)
    x0, y0, total, count = (w - side) // 2, (h - side) // 2, 0, 0
    sums = [0] * c
    for y in range(side):
        dy = (y + 0.5) / side - 0.5
        if dy * dy >= 0.25 * radius * radius:
            continue
        half = (0.25 * radius * radius - dy * dy) ** 0.5 * side  # the disc's chord there
        lo, hi = max(int(side / 2 - half + 0.5), 0), min(int(side / 2 + half + 0.5), side)
        if hi <= lo:
            continue
        start = ((y0 + y) * w + x0 + lo) * c
        row = data[start:start + (hi - lo) * c]
        total += sum(row)
        count += (hi - lo) * c
        for k in range(c):
            sums[k] += sum(row[k::c])
    if per_channel:
        return [x * c / (255.0 * count) for x in sums] * (3 if c == 1 else 1) if count else None
    return round(total / (255.0 * count), 5) if count and total else None


# The settings MillSaph's styles and lenses read (the names in their sources), and "name": a
# style's or lens's other settings, which MillSaph has no use for, are left out.
STYLE_SOURCES = ["glare_style.c", "lensflare_style.c", "glare_build.h", "ms_lensflare.c",
                 "ms_glare.c"]


def style_keys():
    keys = {"name"}
    for f in STYLE_SOURCES:
        with open(os.path.join(ROOT, "src", "effects", f)) as src:
            keys |= set(re.findall(r'"([a-z_][a-z0-9_]*)"', src.read()))
    return keys


def prune(v, keys):
    if isinstance(v, dict):
        return {k: prune(x, keys) for k, x in v.items() if k in keys}
    if isinstance(v, list):
        return [prune(x, keys) for x in v]
    return v


def own_textures(style):
    images = style.get("images") or []

    def walk(elements):
        for e in elements:
            image = e.get("image")
            if isinstance(image, dict) and "generate" not in image:
                k = image.get("save_index")
                iss = e.get("image_scale_size", 1.0)
                whole = e.get("type") == "texture" or e.get("image_absolute_size_p", 0)
                shown = 1.0 / iss if isinstance(iss, (int, float)) and iss > 1 and not whole else 1.0
                e["image"] = texture(images[k] if isinstance(k, int) and 0 <= k < len(images)
                                     else image, shown)
            walk(e.get("children", []))

    walk(style.get("elements", []))
    style.pop("images", None)
    style.pop("thumbnail", None)
    return prune(style, KEYS)


def slug(name):
    s = re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")
    return s or "preset"


def convert(effect):
    with open(os.path.join(HOME, "presets", effect + ".json"), encoding="utf-8") as f:
        presets = json.load(f)["presets"]
    with open(os.path.join(HOME, "describe", effect + ".json")) as f:
        d = json.load(f)
    ref = {k["name"]: k for k in d["reference"]["knobs"]}
    ms = {k["name"]: k for k in d["millsaph"]["knobs"]}
    missing, notes = {}, set()
    out_dir = os.path.join(ROOT, "presets", effect.lower())
    os.makedirs(out_dir, exist_ok=True)
    for old in os.listdir(out_dir):  # this script's earlier files only (MillSaph's own stay)
        path = os.path.join(out_dir, old)
        if old.endswith(".json"):
            with open(path, encoding="utf-8") as f:
                if json.load(f).get("converted"):
                    os.remove(path)
    for name, p in sorted(presets.items()):
        params = {}
        for k, v in p["params"].items():
            if "mocha" in k or k in DROP:
                continue
            k = RENAME.get(effect, {}).get(k, k)
            if k in SPLIT and isinstance(v, list):
                for kk, vv in zip(SPLIT[k], v):
                    params[kk] = vv
                continue
            if isinstance(v, dict):  # a style or a lens
                v = json.dumps(own_textures(v), separators=(",", ":"), ensure_ascii=False)
            elif k in POINTS and isinstance(v, list):
                v = [0.5 + v[0], 0.5 + v[1]]  # (only [0, 0] in the files: the centre)
            elif k in WIDTHS and isinstance(v, (int, float)):
                v = v * WIDTH_SCALE.get(k, 1 / 8)
                if (effect, k) in WIDTH_MIN:
                    v = max(v, WIDTH_MIN[(effect, k)])
            elif k in ref and "choices" in ref[k] and isinstance(v, (int, float)):
                entries = ref[k]["choices"]
                label = entries[int(v)] if 0 <= int(v) < len(entries) else None
                ours = [c.lower() for c in ms.get(k, {}).get("choices", [])]
                if label and label.lower() in ours:
                    v = ours.index(label.lower())
                elif ours:
                    notes.add("%s: %s not in %s, last entry used" % (k, label, ours))
                    v = len(ours) - 1
            params[k] = v
            if k not in ms:
                missing.setdefault(k, []).append(name)
        # (the Default of Glare and Lens Flare: the reference's own default style or lens,
        # not MillSaph's)
        if name == "Default" and effect in DEFAULT_TEXT:
            source, key, knob = DEFAULT_TEXT[effect]
            if source in presets:
                params.setdefault(knob, json.dumps(
                    own_textures(dict(presets[source]["params"][key])),
                    separators=(",", ":"), ensure_ascii=False))
        out = {"name": name, "tags": p.get("tags_v8", []), "converted": True, "params": params}
        path = os.path.join(out_dir, slug(name) + ".json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(out, f, indent=1, ensure_ascii=False)
            f.write("\n")
    print("%-18s %3d presets -> presets/%s" % (effect, len(presets), effect.lower()))
    for k, users in sorted(missing.items()):
        print("    not in MillSaph yet: %-22s (%d presets)" % (k, len(users)))
    for n in sorted(notes):
        print("    " + n)


KEYS = style_keys()

if __name__ == "__main__":
    for e in sys.argv[1:] or EFFECTS:
        convert(e)
