# The mapping table a Flame setup conversion needs: their parameters to ours, effect by effect.
#
#   python3 tools/flame/mapping.py [--json <file>] [--effect Name ...]
#
# It crosses three sources, and invents nothing:
#   1. ~/millsaph_flame/describe_all.json      the other plugins described in Nuke (every knob:
#                                              name, label, class, default IN PIXELS of the
#                                              dump's "format", min/max, choices, and "scales"
#                                              = width / height / position)
#   2. ~/millsaph_flame/test_batch/millsaph_describe_all_*_batch/
#                                              what Flame writes for a node of each plugin,
#                                              theirs and ours, in the same Batch setup
#                                              (<Name>.params.xml: the label, the type, the
#                                              value, and the script name in the channel)
#   3. src/effects/*.c                         our choice menus, which only our source holds in
#                                              order (a setup stores the index)
#
# What it reports per effect: parameters matched by script name or by label, with whether Flame
# wrote the same value for both at their defaults; their parameters with nothing of ours; ours
# with nothing of theirs; and, per menu, whether our entries are theirs in the same order.
# -> ~/millsaph_flame/mapping.json and a report on the terminal.
#
# Measured facts this rests on (2026-12-08, 30 effects, 593 shared parameters):
#   - Flame writes a normalised OFX parameter as value x 16; it does it for both plugins, so a
#     shared parameter converts by COPYING the number, with no factor at all.
#   - 587 of the 593 already hold the same value at their defaults. The six that do not are our
#     own defaults being slightly off (TVDamage blur_mask and flare_width, both 16/15 of theirs;
#     FlickerMatch and FlickerMatchColor rect_corner1 / rect_corner2, to 2e-4). They are
#     reported, not corrected.
import argparse
import glob
import json
import os
import re
import sys

HOME = os.path.expanduser("~/millsaph_flame")
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
OURS, THEIRS = "MS_", "S_"
# their parameters that a compositing host has no use for, or that are not settings at all
DROP = [(r"mocha", "their planar-tracker mask group"), (r"^version", "the plugin's own version stamp"),
        (r"^show_", "a viewer overlay toggle"), (r"^enable_gpu$", "their GPU switch"),
        (r"^(load|save)preset$", "a preset button"), (r"^editmocha$", "a button of that group"),
        (r"^(dilation_quality|combine_masks|resize_rel_[xy])$",
         "their planar-tracker mask group")]
# their parameter -> ours, where the names differ and the meaning was measured. A value needs
# more than a copy here: their preset menus are an index into their own presets, ours is the
# text of the style or the lens itself.
RENAME = {"style": ("style_", "their style preset menu, our style as text"),
          "lens": ("lens_", "their lens preset menu, our lens as text")}


def say(text):
    print(text)


def describe():
    """Source 1: their plugins as Nuke describes them, by plugin label (S_BandPass)."""
    path = os.path.join(HOME, "describe_all.json")
    with open(path) as f:
        data = json.load(f)
    out = {}
    for key, entry in data["nodes"].items():
        label = key.split(".")[-1]
        label = label[:-3] if label.endswith("_v1") else label
        out[label] = {"format": entry.get("format", data["format"]), "inputs": entry["inputs"],
                      "knobs": {k["name"].lower(): k for k in entry["knobs"]}}
    return out, data["format"]


def params_xml(path):
    """One <Name>.params.xml: {script name or label: {label, type, value, channel}}."""
    out = {}
    with open(path) as f:
        text = f.read()
    for m in re.finditer(r'<Parameter Name="([^"]+)" Type="([^"]+)">(.*?)</Parameter>', text,
                         re.S):
        label, kind, body = m.group(1), m.group(2), m.group(3)
        channel = re.search(r'<Channel Name="([^"]+)"', body)
        value = (re.search(r"<Value>([^<]+)</Value>", body)
                 or re.search(r"<value>([^<]*)</value>", body))
        script = channel.group(1).split("/")[-1] if channel else label.replace(" ", "_")
        out[script.lower()] = {"label": label, "type": kind, "channel": script,
                               "value": value.group(1).strip() if value else None}
    return out


def flame_pass(folder=None):
    """Source 2: the newest "describe every effect" setup, as {effect: {"S": .., "MS": ..}}."""
    if not folder:
        folders = sorted(glob.glob(os.path.join(HOME, "test_batch",
                                                "millsaph_describe_all_*_batch")))
        if not folders:
            sys.exit("no describe pass in %s/test_batch: run it in Flame first" % HOME)
        folder = folders[-1]
    out = {}
    for name in sorted(os.listdir(folder)):
        m = re.match(r"T\d+_(MS|S)_(.+)\.params\.xml$", name)
        if m:
            out.setdefault(m.group(2), {})[m.group(1)] = params_xml(os.path.join(folder, name))
    return folder, out


def our_menus():
    """Source 3: our choice menus in order, from our source: {parameter: [[entries], ...]}.
    A file declares several effects (ms_emboss.c has five), and the menus are not scoped to one
    in a way a regexp can see, so a parameter keeps every list the source gives it; which effect
    has that parameter is then read from what Flame wrote for it. A parameter left with two
    different lists is reported as such, never guessed."""
    out = {}
    for path in sorted(glob.glob(os.path.join(ROOT, "src", "effects", "ms_*.c"))):
        with open(path) as f:
            text = f.read()
        arrays = {m.group(1): re.findall(r'"([^"]*)"', m.group(2)) for m in
                  re.finditer(r"static const char \*const (\w+)\[\]\s*=\s*\{([^}]*)\}", text)}
        for block in re.finditer(r"\{([^{}]*\.entries\s*=\s*(\w+)[^{}]*)\}", text):
            name = re.search(r'\.name\s*=\s*"([^"]+)"', block.group(1))
            if name and block.group(2) in arrays:
                lists = out.setdefault(name.group(1).lower(), [])
                if arrays[block.group(2)] not in lists:
                    lists.append(arrays[block.group(2)])
    return out


def save_templates(folder, out):
    """Our side of a describe pass, named by effect: what a conversion rebuilds nodes from.
    The pass's node names lose their order prefix (T<nn>_), which shifts whenever an effect
    is added and would otherwise change every template after it."""
    os.makedirs(out, exist_ok=True)
    kept = 0
    for name in sorted(os.listdir(folder)):
        m = re.match(r"T\d+_(%s.+)\.(openfx_node|params\.xml)$" % OURS, name)
        if not m:
            continue
        text = open(os.path.join(folder, name)).read()
        text = re.sub(r"\bT\d+_(%s)" % OURS, r"\1", text)
        with open(os.path.join(out, "%s.%s" % (m.group(1), m.group(2))), "w") as f:
            f.write(text)
        kept += 1
    return kept


def dropped(name):
    for pattern, why in DROP:
        if re.search(pattern, name):
            return why
    return None


def by_label(theirs, ours, left_theirs, left_ours):
    """What is left over, matched by the label Flame shows: that finds the renamings."""
    labels = {}
    for name in left_ours:
        labels.setdefault(ours[name]["label"].strip().lower(), []).append(name)
    found = {}
    for name in left_theirs:
        same = labels.get(theirs[name]["label"].strip().lower(), [])
        if len(same) == 1:
            found[name] = same[0]
    return found


def effect_menus(ours, theirs, all_menus, knobs):
    """Our menus for this effect: the parameters Flame wrote for it that our source gives a
    list of entries, their list from the describe, and whether the two agree."""
    out = {}
    for name in sorted(ours):
        lists = all_menus.get(name.lower())
        if not lists or ours[name]["type"] != "Popup":
            continue  # our source has a list of that name, but this parameter is not a menu
        their_entries = (knobs.get(name.lower()) or {}).get("choices")
        if their_entries is None:
            out[name] = {"ours": lists if len(lists) > 1 else lists[0], "theirs": None,
                         "verdict": "ours alone" if name not in theirs
                         else "their knob is not in the describe"}
            continue
        # our source gives a parameter of that name several lists (one file, several effects):
        # their own list picks it, which is a match, not a guess
        entries = next((x for x in lists if x == their_entries),
                       next((x for x in lists if sorted(x) == sorted(their_entries)), None))
        scoped = len(lists) > 1 and entries is not None
        if entries is None:
            if len(lists) > 1:
                out[name] = {"ours": lists, "theirs": their_entries,
                             "verdict": "none of our lists is theirs, scope it by hand"}
                continue
            entries = lists[0]
        verdict = ("identical" if their_entries == entries else
                   "same entries, other order" if sorted(their_entries) == sorted(entries) else
                   "different entries")
        item = {"ours": entries, "theirs": their_entries,
                "verdict": verdict + (" (their list scoped ours)" if scoped else ""),
                "index_map": [entries.index(e) if e in entries else None
                              for e in their_entries]}
        item["unmapped"] = [i for i, x in enumerate(item["index_map"]) if x is None]
        out[name] = item
    return out


def effect_mapping(effect, theirs, ours, knobs, menus):
    """Their parameters to ours for one effect, and what is left over on both sides."""
    item = {"matched": {}, "only_theirs": {}, "only_ours": sorted(set(ours) - set(theirs)),
            "menus": {}, "value_differs": [], "renamed": {}, "type_differs": []}
    pairs = by_label(theirs, ours, [n for n in theirs if n not in ours],
                     [n for n in ours if n not in theirs])
    for name, (ours_name, why) in RENAME.items():
        if name in theirs and ours_name in ours:
            pairs[name] = ours_name
            item["renamed"][name] = {"ours": ours_name, "how": "measured", "note": why}
    for name, ours_name in pairs.items():
        item["renamed"].setdefault(name, {"ours": ours_name, "how": "same label",
                                          "note": theirs[name]["label"]})
        item["only_ours"] = [n for n in item["only_ours"] if n != ours_name]
    for name in sorted(theirs):
        their = theirs[name]
        if name in pairs:
            ours_name = pairs[name]
            item["matched"][name] = {"ours": ours_name, "type": their["type"],
                                     "scales": knobs.get(name, {}).get("scales"),
                                     "same_default": their["value"] == ours[ours_name]["value"],
                                     "theirs": their["value"],
                                     "our_value": ours[ours_name]["value"],
                                     "renamed": True}
        elif name in ours:
            same = their["value"] == ours[name]["value"]
            knob = knobs.get(name, {})
            item["matched"][name] = {"ours": name, "type": their["type"],
                                     "scales": knob.get("scales"), "same_default": same,
                                     "theirs": their["value"], "our_value": ours[name]["value"]}
            if not same:
                item["value_differs"].append(name)
            if their["type"] != ours[name]["type"]:
                item["matched"][name]["our_type"] = ours[name]["type"]
                item["type_differs"].append(name)
        else:
            why = dropped(name)
            item["only_theirs"][name] = {"type": their["type"], "label": their["label"],
                                         "drop": why, "default": their["value"],
                                         "scales": knobs.get(name, {}).get("scales")}
    item["menus"] = effect_menus(ours, theirs, menus or {}, knobs)
    return item


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--json", default=os.path.join(HOME, "mapping.json"))
    ap.add_argument("--folder", help="a describe pass folder (default: the newest)")
    ap.add_argument("--effect", nargs="*", help="only these effects")
    ap.add_argument("--save-templates", metavar="DIR",
                    help="also copy our side of the pass there, as the templates "
                         "convert_setup.py rebuilds nodes from (MS_<Effect>.openfx_node and "
                         ".params.xml, the pass's node numbers dropped)")
    args = ap.parse_args(argv)

    desc, fmt = describe()
    folder, flame = flame_pass(args.folder)
    menus = our_menus()
    say("describe: %d plugins, in pixels of %dx%d" % (len(desc), fmt[0], fmt[1]))
    say("Flame pass: %s" % folder)
    say("our menus: %d parameters with entries in our source" % len(menus))

    table = {"format": fmt, "pass": folder, "effects": {}}
    for effect in sorted(flame):
        sides = flame[effect]
        if "S" not in sides or "MS" not in sides:
            continue
        if args.effect and effect not in args.effect:
            continue
        knobs = desc.get(THEIRS + effect, {}).get("knobs", {})
        table["effects"][effect] = effect_mapping(effect, sides["S"], sides["MS"], knobs, menus)
    with open(args.json, "w") as f:
        json.dump(table, f, indent=1, sort_keys=True)
    if args.save_templates:
        kept = save_templates(folder, args.save_templates)
        say("templates: %d files -> %s" % (kept, args.save_templates))

    say("")
    say("%-20s %7s %7s %7s %7s %6s" % ("effect", "matched", "drop", "theirs?", "ours?", "menus"))
    totals = dict(matched=0, drop=0, keep=0, ours=0, differs=0, renamed=0, types=0)
    for effect, item in sorted(table["effects"].items()):
        drop = sum(1 for v in item["only_theirs"].values() if v["drop"])
        keep = len(item["only_theirs"]) - drop
        bad = [n for n, m in item["menus"].items() if m["verdict"] != "identical"]
        say("%-20s %7d %7d %7d %7d %6s" % (
            effect, len(item["matched"]), drop, keep, len(item["only_ours"]),
            "%d/%d ok" % (len(item["menus"]) - len(bad), len(item["menus"]))
            if item["menus"] else "-"))
        totals["matched"] += len(item["matched"])
        totals["renamed"] += len(item["renamed"])
        totals["drop"] += drop
        totals["keep"] += keep
        totals["ours"] += len(item["only_ours"])
        totals["differs"] += len(item["value_differs"])
        totals["types"] += len(item["type_differs"])
    say("")
    say("matched %d (of which renamed %d), their parameters to drop %d, theirs still "
        "unexplained %d, ours without a source %d, default differs on %d, type differs on %d"
        % (totals["matched"], totals["renamed"], totals["drop"], totals["keep"], totals["ours"],
           totals["differs"], totals["types"]))
    say("-> %s" % args.json)


if __name__ == "__main__":
    main(sys.argv[1:])
