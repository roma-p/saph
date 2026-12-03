#!/usr/bin/env python3
# Lens Flare as an artist sees it: HD renders, framed as the preset browser's pictures, judged
# in the viewer's sRGB, the unlicensed reference's cross left out.
#
#   python3 tools/measure/lf_hd.py jobs <reference.json> <millsaph.json> <batch> [W H]
#       the same jobs at W x H (default 1920 x 1080) on black, hotspot at the browser
#       pictures' place (0.274 W, 0.709 H from the bottom), pivot at the centre; the reference's
#       file gets a "_cross" job first (brightness 1e-6: the cross alone)
#       -> ~/millsaph_measure/jobs/<batch>_reference.json, <batch>_millsaph.json,
#          renders in ~/millsaph_measure/renders/<batch>/
#   python3 tools/measure/lf_hd.py rank <batch> [job ...]
#       display-space scores (look.preset_scores), worst first -> renders/<batch>/rank.json
#   python3 tools/measure/lf_hd.py sheet <batch> <out.png> [job ...] [--width 480]
#       reference (cross filled) | MillSaph | their difference x4 (red: the reference brighter,
#       cyan: MillSaph), sRGB, clipped, downscaled; jobs in rank order when none named (several
#       sheets of 6: out_00.png, ...)
#   python3 tools/measure/lf_hd.py flip <batch> <out folder> [job ...] [--width 960]
#       A/B GIFs: a still alternates reference / MillSaph, a sequence plays them side by side
#
# The reference renders in Nuke's interface only (headless without a licence: no image at all):
# on a private display, through ~/millsaph_measure/drive*/run.sh with
#   MILLSAPH_MEASURE = "jobs ~/millsaph_measure/jobs/<batch>_reference.json"
#   exec(open("<MillSaph>/tools/measure/nuke_measure.py").read())
# MillSaph's: python3 tools/measure/ms_render.py ~/millsaph_measure/jobs/<batch>_millsaph.json
#
# A look is "good" only once its sheet has been looked at: the scores rank, they do not decide.
import json
import os
import sys

import numpy as np

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import exr  # noqa: E402
import look  # noqa: E402

HOME = os.path.expanduser("~/millsaph_measure")
HOTSPOT = (0.27375, 1 - 0.2911)  # the browser pictures' hotspot, of W and H (y up)


def jobs(ref_file, ms_file, batch, w=1920, h=1080):
    probes = os.path.join(HOME, "probes_%dx%d" % (w, h))
    os.makedirs(probes, exist_ok=True)
    black = os.path.join(probes, "black.exr")
    if not os.path.exists(black):
        exr.write(black, np.concatenate([np.zeros((h, w, 3)), np.ones((h, w, 1))], -1)
                  .astype(np.float32))
    for src, vendor in ((ref_file, "reference"), (ms_file, "millsaph")):
        d = json.load(open(os.path.expanduser(src)))
        d["size"] = [w, h]
        d["probes"] = probes
        d["out"] = os.path.join(HOME, "renders", batch)
        d["vendors"] = [vendor]
        for j in d["jobs"]:
            j["inputs"] = ["black"]
            k = j.setdefault("knobs", {})
            k.setdefault("hotspot", [HOTSPOT[0] * w, HOTSPOT[1] * h])
            k.setdefault("pivot", [w / 2, h / 2])
        if vendor == "reference":
            d["jobs"].insert(0, {"name": "_cross", "effect": d["jobs"][0]["effect"],
                                 "inputs": ["black"], "knobs": {"brightness": 1e-6}})
        out = os.path.join(HOME, "jobs", "%s_%s.json" % (batch, vendor))
        json.dump(d, open(out, "w"))
        print(out, len(d["jobs"]), "jobs")


def _batch(batch):
    root = os.path.join(HOME, "renders", batch)
    cross = os.path.join(root, "reference", "_cross.exr")
    mask = look.cross_mask(exr.read(cross)) if os.path.exists(cross) else None
    return root, mask


def _names(root, names):
    if names:
        return names
    rank = os.path.join(root, "rank.json")
    if os.path.exists(rank):
        return [r["name"] for r in json.load(open(rank))]
    return sorted(f[:-4] for f in os.listdir(os.path.join(root, "reference"))
                  if f.endswith(".exr") and not f.startswith("_"))


def rank(batch, names=None):
    root, mask = _batch(batch)
    rows = []
    for n in names or sorted(f[:-4] for f in os.listdir(os.path.join(root, "reference"))
                             if f.endswith(".exr") and not f.startswith("_")):
        ms = os.path.join(root, "millsaph", n + ".exr")
        if not os.path.exists(ms):
            continue
        a = exr.read(os.path.join(root, "reference", n + ".exr"))[..., :3].astype(np.float64)
        b = exr.read(ms)[..., :3].astype(np.float64)
        if a.max() <= 0:
            continue  # (the reference crashed or drew nothing)
        keep = ~mask if mask is not None else np.ones(a.shape[:2], bool)
        rows.append(dict(name=n, **look.preset_scores(a, b, keep)))
    rows.sort(key=lambda r: -r["disp"])
    if not names:
        json.dump(rows, open(os.path.join(root, "rank.json"), "w"), indent=0)
    print("%d jobs, median disp %.4f" % (len(rows), np.median([r["disp"] for r in rows] or [0])))
    for r in rows:
        print("%-44s disp %.4f coarse %.4f lum %.2f sat %.2f energy %.2f" % (
            r["name"], r["disp"], r["disp_coarse"], r["lum"], r["sat"], r["energy"]))
    return rows


def _small(a, w):
    from PIL import Image
    h = int(round(a.shape[0] * w / a.shape[1]))
    return np.stack([np.asarray(Image.fromarray(a[..., c].astype(np.float32)).resize(
        (w, h), Image.BOX)) for c in range(3)], -1)


def diff_map(a, b, gain=4.0):
    """Display-space difference of two sRGB images as colours: red where the reference (a) is
    brighter, cyan where MillSaph (b) is, x gain; black where they agree."""
    d = (a - b) @ look.LUMA * gain
    c = np.abs(a - b).max(-1) * gain  # (colour differences at equal brightness: grey)
    return np.clip(np.stack([np.maximum(d, 0) + 0.35 * c, np.maximum(-d, 0) + 0.35 * c,
                             np.maximum(-d, 0) + 0.35 * c], -1), 0, 1)


def _pair(root, mask, name, width):
    a = exr.read(os.path.join(root, "reference", name + ".exr"))[..., :3]
    if mask is not None:
        a = look.fill(a, mask)
    b = exr.read(os.path.join(root, "millsaph", name + ".exr"))[..., :3]
    return look.srgb(_small(a, width)), look.srgb(_small(b, width))


def sheet(batch, out, names=None, width=480, per=6, gain=4.0):
    from PIL import Image, ImageDraw
    root, mask = _batch(batch)
    names = _names(root, names)
    pages = [names[i:i + per] for i in range(0, len(names), per)]
    for p, page in enumerate(pages):
        rows = []
        for n in page:
            a, b = _pair(root, mask, n, width)
            gap = np.ones((a.shape[0], 4, 3))
            row = np.concatenate([a, gap, b, gap, diff_map(a, b, gain)], 1)
            im = Image.fromarray((row * 255 + 0.5).astype(np.uint8))
            ImageDraw.Draw(im).text((4, 4), n, fill=(255, 255, 0))
            ImageDraw.Draw(im).text((2 * width + 12, 4), "difference x%g (red: reference brighter, "
                                    "cyan: MillSaph)" % gain, fill=(255, 255, 0))
            rows += [np.asarray(im), np.full((4, row.shape[1], 3), 255, np.uint8)]
        path = out if len(pages) == 1 else "%s_%02d%s" % (os.path.splitext(out)[0], p,
                                                          os.path.splitext(out)[1])
        Image.fromarray(np.concatenate(rows, 0)).save(path)
        print(path)


def flip(batch, out_dir, names=None, width=960):
    """A/B GIFs, one per job: a still alternates reference / MillSaph (0.7 s each); a sequence
    (<job>.####.exr) plays them side by side, frame by frame."""
    import glob
    import re
    from PIL import Image, ImageDraw
    root, mask = _batch(batch)
    os.makedirs(out_dir, exist_ok=True)
    seqs = sorted({re.sub(r"\.\d{4}$", "", os.path.basename(f)[:-4])
                   for f in glob.glob(os.path.join(root, "millsaph", "*.exr"))})
    for n in names or seqs:
        frames = sorted(glob.glob(os.path.join(root, "millsaph", n + ".[0-9][0-9][0-9][0-9].exr")))
        images = []
        if frames:  # a sequence: side by side
            for f in frames:
                k = f[-8:-4]
                a, b = _pair(root, mask, "%s.%s" % (n, k), width // 2)
                im = Image.fromarray((np.concatenate([a, np.ones((a.shape[0], 4, 3)), b], 1)
                                      * 255 + 0.5).astype(np.uint8))
                ImageDraw.Draw(im).text((4, 4), "reference   " + k, fill=(255, 255, 0))
                ImageDraw.Draw(im).text((width // 2 + 8, 4), "MillSaph", fill=(255, 255, 0))
                images.append(im)
            duration = 80
        else:  # a still: A / B
            a, b = _pair(root, mask, n, width)
            for img, label in ((a, "reference"), (b, "MillSaph")):
                im = Image.fromarray((img * 255 + 0.5).astype(np.uint8))
                ImageDraw.Draw(im).text((4, 4), "%s  %s" % (n, label), fill=(255, 255, 0))
                images.append(im)
            duration = 700
        path = os.path.join(out_dir, n + ".gif")
        images[0].save(path, save_all=True, append_images=images[1:], duration=duration, loop=0)
        print(path)


if __name__ == "__main__":
    a = sys.argv[1:]
    if not a or a[0] in ("-h", "--help"):
        print(open(__file__).read().split("\nimport")[0])
    elif a[0] == "jobs":
        jobs(a[1], a[2], a[3], *(int(v) for v in a[4:6]))
    elif a[0] == "rank":
        rank(a[1], a[2:] or None)
    elif a[0] == "sheet":
        width = 480
        if "--width" in a:
            i = a.index("--width")
            width = int(a[i + 1])
            del a[i:i + 2]
        sheet(a[1], a[2], a[3:] or None, width)
    elif a[0] == "flip":
        width = 960
        if "--width" in a:
            i = a.index("--width")
            width = int(a[i + 1])
            del a[i:i + 2]
        flip(a[1], a[2], a[3:] or None, width)
