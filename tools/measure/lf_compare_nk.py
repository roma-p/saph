#!/usr/bin/env python3
# A Nuke script to compare Lens Flare presets by eye: for each preset, the reference's node
# (its preset's lens and settings) and MillSaph's (MillSaph's preset), on the same input,
# with the same hotspot and pivot, and their difference (Merge difference).
#
#   python3 tools/measure/lf_compare_nk.py <out.nk> <preset ...> [--plate image.exr]
#                                          [--size 1920x1080] [--hotspot x y] [--pivot x y]
#
# Presets by their file name (presets/lensflare/<name>.json, e.g. california_sun_ver2). The
# input: the plate (a Read) or black (a Constant). Hotspot and pivot in Nuke pixels (default:
# where the preset browser's pictures put the hotspot, the pivot at the centre).
# In Nuke: File > Open (or Import), view REF_<name> and MS_<name> on the viewer's A and B
# inputs and wipe / flip between them, or view DIFF_<name> (x Gain in the viewer).
# The reference without its licence draws an opaque red cross and renders only a 1920 x 1080
# window at the format's centre: compare in HD.
import ast
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
HOME = os.path.expanduser("~/millsaph_measure")


def node_classes():
    # The two node classes, as nuke_measure.py names them (read from its text: it needs Nuke)
    tree = ast.parse(open(os.path.join(HERE, "nuke_measure.py")).read())
    values = {}
    for node in tree.body:
        if isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name):
            if node.targets[0].id in ("REFERENCE", "MILLSAPH", "EFFECTS"):
                values[node.targets[0].id] = ast.literal_eval(node.value)
    ref, ms = values["EFFECTS"]["LensFlare"]
    return values["REFERENCE"] + ref, values["MILLSAPH"] + ms


def quote(text):
    # a knob value as Nuke writes it in a script
    out = []
    for ch in str(text):
        if ch in '\\"{}[]$':
            out.append("\\" + ch)
        elif ch == "\n":
            out.append("\\n")
        else:
            out.append(ch)
    return '"' + "".join(out) + '"'


def knob(name, value):
    if isinstance(value, bool):
        return " %s %s\n" % (name, "true" if value else "false")
    if isinstance(value, (int, float)):
        return " %s %r\n" % (name, value)
    if isinstance(value, list):
        return " %s {%s}\n" % (name, " ".join(repr(v) for v in value))
    return " %s %s\n" % (name, quote(value))


def main(args):
    if len(args) < 2 or args[0] in ("-h", "--help"):
        print(open(__file__).read().split("\nimport")[0])
        return 2
    opts = {"--plate": None, "--size": "1920x1080", "--hotspot": None, "--pivot": None}
    rest = []
    i = 0
    while i < len(args):
        if args[i] in ("--hotspot", "--pivot"):
            opts[args[i]] = [float(args[i + 1]), float(args[i + 2])]
            i += 3
        elif args[i] in opts:
            opts[args[i]] = args[i + 1]
            i += 2
        else:
            rest.append(args[i])
            i += 1
    out, names = rest[0], rest[1:]
    w, h = (int(v) for v in opts["--size"].split("x"))
    hotspot = opts["--hotspot"] or [0.27375 * w, (1 - 0.2911) * h]
    pivot = opts["--pivot"] or [w / 2, h / 2]
    ref_class, ms_class = node_classes()
    # the reference's presets as knobs (preset_jobs.py's jobs: its lens and other settings)
    ref_jobs = {j["name"]: j for j in json.load(open(os.path.join(
        HOME, "jobs", "presets_lensflare_reference.json")))["jobs"]}
    s = ["Root {\n inputs 0\n format \"%d %d 0 0 %d %d 1 compare\"\n}\n" % (w, h, w, h)]
    if opts["--plate"]:
        s.append("Read {\n inputs 0\n file %s\n raw true\n name INPUT\n xpos 0\n ypos -200\n}\n"
                 % quote(os.path.abspath(opts["--plate"])))
    else:
        s.append("Constant {\n inputs 0\n color {0 0 0 1}\n format \"%d %d 0 0 %d %d 1 compare\"\n"
                 " name INPUT\n xpos 0\n ypos -200\n}\n" % (w, h, w, h))
    s.append("set N_input [stack 0]\n")
    missing = []
    for k, name in enumerate(names):
        path = os.path.join(ROOT, "presets", "lensflare", name + ".json")
        if name not in ref_jobs or not os.path.exists(path):
            missing.append(name)
            continue
        x = 400 * k
        s.append("BackdropNode {\n inputs 0\n name BD_%s\n label %s\n xpos %d\n ypos -40\n"
                 " bdwidth 360\n bdheight 260\n}\n" % (name, quote(name), x - 20))
        s.append("push $N_input\n%s {\n" % ref_class)
        for kk, v in ref_jobs[name].get("knobs", {}).items():
            if kk not in ("hotspot", "pivot"):
                s.append(knob(kk, v))
        s.append(knob("hotspot", hotspot) + knob("pivot", pivot))
        s.append(" name REF_%s\n xpos %d\n ypos 0\n}\nset N_ref_%d [stack 0]\n" % (name, x, k))
        params = json.load(open(path))["params"]
        s.append("push $N_input\n%s {\n" % ms_class)
        s.append(knob("lens_", params["lens_"]))
        s.append(knob("hotspot", hotspot) + knob("pivot", pivot))
        s.append(" name MS_%s\n xpos %d\n ypos 0\n}\n" % (name, x + 180))
        s.append("push $N_ref_%d\nMerge2 {\n inputs 2\n operation difference\n name DIFF_%s\n"
                 " xpos %d\n ypos 120\n}\n" % (k, name, x + 90))
    open(out, "w").write("".join(s))
    print("%s: %d presets%s" % (out, len(names) - len(missing),
                                ("; not found: " + ", ".join(missing)) if missing else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
