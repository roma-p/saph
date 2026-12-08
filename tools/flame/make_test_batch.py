# The Batch Group the migration test needs, built in Flame, and what it learns on the way.
#
# It pairs the OFX plugins Flame has scanned: ours (label "MS_<Name>") with the other vendor's
# whose label ends in the same <Name>; no plugin name is written here, they come from Flame's
# own plugin cache. It then creates one node per pair with the other vendor's plugin, gives a
# few of its numeric parameters distinctive values, reads them back, and saves the Batch setup.
# One node has a plugin we have no equivalent of, to see what the converter does with it.
#
# Setting a parameter is not documented for OFX nodes in Flame, so each value is tried several
# ways (setattr, then .value) and the report says which one took, if any. That is the answer
# the converter waits for.
#
# In Flame's Python console, on an EMPTY Batch Group (it creates nodes in the current one):
#
#   MILLSAPH_FLAME_TOOLS = "<MillSaph>/tools/flame"   # only if this file is pasted, not read
#   MILLSAPH_TEST_BATCH = ""     # "6": how many effects (default); "all": see below;
#                                # add a size ("6 1280x720") to build it in a new Batch Group
#                                # of that resolution, which is what tells whether the values
#                                # Flame stores follow the project size
#   exec(open("<MillSaph>/tools/flame/make_test_batch.py").read())
#
# "all" builds a node for EVERY pair, theirs and ours side by side (two nodes per effect, named
# so their files pair up). Their saved parameters are then a description of both plugins in the
# same format: each parameter's name, type and, where Flame writes it, its value and default.
# That is what the mapping table is built from. It creates about 60 nodes and takes a while.
#
# -> the setup in ~/millsaph_flame/test_batch/, a report in ~/millsaph_flame/testbatch/<date>/
#
# Keep that setup: it is what you load again after moving the other vendor's bundle out of the
# OFX folder, for the second `inspect_ofx.py inspect` run.
import importlib.util
import json
import os
import re
import sys

TOOLS = "/Users/romainpelle/projects/ftest/MillSaph/tools/flame"
# our effects, most interesting for the test first: input order (the first two), widths,
# a choice, points and an input, a text parameter, a plain one, a random one
PREFERRED = ["Glow", "Glint", "BandPass", "EdgeAwareBlur", "Distort", "LensFlare", "Mosaic",
             "TVDamage"]
# attributes every node has: not parameters to play with
NOT_PARAMS = {"name", "type", "pos_x", "pos_y", "duration", "node_type", "context", "attributes",
              "plugin_name", "sockets", "input_sockets", "output_sockets"}
# what a Batch Group's resolution may be called: tried in turn, whatever the Flame version
SIZE_ATTRIBUTES = [("width", "height"), ("frame_width", "frame_height"),
                   ("resolution_width", "resolution_height")]
VALUES = [0.37, 1.7, 0.62, 2.4]  # distinctive, and in range for most parameters
PER_NODE = 4  # parameters tried per node


def tools_dir():
    for folder in (globals().get("MILLSAPH_FLAME_TOOLS"), os.environ.get("MILLSAPH_FLAME_TOOLS"),
                   os.path.dirname(os.path.abspath(globals().get("__file__", "."))), TOOLS):
        if folder and os.path.exists(os.path.join(os.path.expanduser(folder), "inspect_ofx.py")):
            return os.path.expanduser(folder)
    raise RuntimeError("inspect_ofx.py not found: set MILLSAPH_FLAME_TOOLS")


def load_inspect():
    """inspect_ofx.py as a module: its cache reader, its reports and its logging."""
    path = os.path.join(tools_dir(), "inspect_ofx.py")
    spec = importlib.util.spec_from_file_location("millsaph_inspect_ofx", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def pairs(ins, log):
    """(their plugin, ours) by the name after the first underscore, from Flame's plugin cache,
    plus the plugins of theirs we have no equivalent of."""
    import glob
    ours, theirs = {}, {}
    for path in sorted(glob.glob("/opt/Autodesk/*/status/ofxPluginCache.xml")):
        cache = ins.plugin_cache(path)
        for bundle in cache.get("bundles", []):
            for plugin in bundle["plugins"]:
                label = plugin["label"]
                if "_" not in label:
                    continue
                prefix, name = label.split("_", 1)
                if prefix == ins.OURS.rstrip("_"):
                    ours[name] = label
                elif "millsaph" not in plugin["id"] and "matchbox" not in plugin["id"]:
                    theirs.setdefault(name, label)
    matched = [(theirs[n], ours[n]) for n in PREFERRED if n in theirs and n in ours]
    matched += [(theirs[n], ours[n]) for n in sorted(set(theirs) & set(ours))
                if n not in PREFERRED]
    alone = sorted(n for n in theirs if n not in ours)
    ins.say("plugins: %d ours, %d theirs, %d pairs, %d of theirs without an equivalent" % (
        len(ours), len(theirs), len(matched), len(alone)), log)
    return matched, [theirs[n] for n in alone]


def numeric_params(node, names):
    """The parameters worth setting: those whose value is a plain number."""
    out = []
    for name in names:
        if name in NOT_PARAMS or name.startswith("_"):
            continue
        try:
            value = getattr(node, name)
            value = getattr(value, "value", value)
        except Exception:
            continue
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            continue
        out.append((name, value))
    return out


def read_back(node, name):
    try:
        value = getattr(node, name)
        return getattr(value, "value", value)
    except Exception as ex:
        return "error %s" % ex


def set_param(node, name, value):
    """Every way of writing a parameter, until one reads back. Returns what happened."""
    for how in ("setattr", "value"):
        try:
            if how == "setattr":
                setattr(node, name, value)
            else:
                getattr(node, name).value = value
        except Exception as ex:
            continue
        after = read_back(node, name)
        if isinstance(after, (int, float)) and abs(after - value) < 1e-4:
            return {"how": how, "wrote": value, "read_back": after, "ok": True}
    return {"how": None, "wrote": value, "read_back": read_back(node, name), "ok": False}


def keyframe_methods(node, name):
    """What an attribute offers that looks like animation: names only, nothing is called."""
    try:
        attr = getattr(node, name)
    except Exception:
        return []
    return sorted(m for m in dir(attr)
                  if not m.startswith("_") and any(w in m.lower()
                                                   for w in ("key", "anim", "curve", "channel")))


def new_group(ins, size, log):
    """A Batch Group of its own for this pass, at `size` when Flame lets us set it.
    Returns what happened, and leaves that group current."""
    import flame
    out = {"asked": size}
    name = "MillSaph_%s" % ("%dx%d" % size if size else "test")
    try:
        flame.batch.create_batch_group(name)
        out["created"] = name
    except Exception as ex:
        out["error"] = "create_batch_group: %s" % ex
        ins.say("no Batch Group of our own (%s): the current one is used" % ex, log)
        return out
    if not size:
        return out
    for wide, high in SIZE_ATTRIBUTES:
        if not (hasattr(flame.batch, wide) and hasattr(flame.batch, high)):
            continue  # never invent an attribute: setattr would just make a python one
        try:
            setattr(flame.batch, wide, size[0])
            setattr(flame.batch, high, size[1])
            read = (getattr(flame.batch, wide), getattr(flame.batch, high))
            read = tuple(int(getattr(v, "value", v)) for v in read)
        except Exception:
            continue
        if read == size:
            out["set_with"] = (wide, high)
            ins.say("Batch Group %s at %dx%d" % (name, size[0], size[1]), log)
            return out
    out["size_error"] = "none of %s could be set" % (SIZE_ATTRIBUTES,)
    ins.say("could not set the resolution from python: set the Batch Group to %dx%d by hand "
            "(Batch tab > Preferences), then run this again" % size, log)
    return out


def build(ins, how_many, log, both=False):
    import flame
    report = {"nodes": []}
    matched, alone = pairs(ins, log)
    chosen = matched if both else matched[:how_many]
    chosen = chosen + ([(alone[0], None)] if alone else [])
    if both:  # ours beside theirs, so that the two files of an effect pair up by name
        chosen = [(plugin, ours) for pair in chosen for plugin, ours in
                  ([pair] + ([(pair[1], None)] if pair[1] else []))]
    x, y = 0, 0
    for i, (plugin, ours) in enumerate(chosen):
        item = {"plugin": plugin, "our_equivalent": ours, "params": {}}
        try:
            node = flame.batch.create_node("OpenFX")
            node.change_plugin(plugin)
            try:
                node.name = "T%02d_%s" % (i, plugin.replace(" ", ""))
            except Exception as ex:
                item["name_error"] = str(ex)
            try:
                node.pos_x, node.pos_y = x, y
                x, y = x + 300, y - (0 if i % 2 else 200)
            except Exception:
                pass
            try:
                names = sorted(str(a) for a in node.attributes)
            except Exception as ex:
                names = []
                item["attributes_error"] = str(ex)
            item["attribute_count"] = len(names)
            item["attributes"] = names  # Flame 2027.1: the node's own, not the plugin's
            for (name, before), value in zip(numeric_params(node, names), VALUES[:PER_NODE]):
                item["params"][name] = set_param(node, name, value)
                item["params"][name]["before"] = before
                item["params"][name]["animation_methods"] = keyframe_methods(node, name)
            item["set"] = sorted(k for k, v in item["params"].items() if v["ok"])
            side = ("(ours: %s)" % ours if ours else
                    "(ours)" if plugin.startswith(ins.OURS) else "(no equivalent)")
            ins.say("  %-22s %-22s %2d attrs, set %d/%d %s" % (
                plugin, side, len(names), len(item["set"]), len(item["params"]),
                ", ".join(item["set"])), log)
        except Exception as ex:
            item["error"] = "%s: %s" % (type(ex).__name__, ex)
            ins.say("  %-22s FAILED: %s" % (plugin, ex), log)
        report["nodes"].append(item)
    for call in ("organize",):
        try:
            getattr(flame.batch, call)()
        except Exception as ex:
            ins.say("%s: %s" % (call, ex), log)
    return report


def main(args):
    ins = load_inspect()
    both = any(a.lower() == "all" for a in args)
    how_many = next((int(a) for a in args if a.isdigit()), 6)
    size = next((tuple(int(x) for x in re.findall(r"\d+", a)) for a in args
                 if re.fullmatch(r"\d+x\d+", a.lower())), None)
    path = ins.out_dir("testbatch")
    log = open(os.path.join(path, "report.txt"), "w")
    ins.say("the nodes go in a Batch Group of our own, or in the current one if Flame "
            "refuses -> %s" % path, log)
    report = {"when": os.environ.get("USER", ""), "folder": path, "both_sides": both,
              "size": size}
    try:
        report["group"] = new_group(ins, size, log)
        report.update(build(ins, how_many, log, both))
        import flame
        setups = os.path.expanduser("~/millsaph_flame/test_batch")
        os.makedirs(setups, exist_ok=True)
        # the run's date in the name: a second pass (another resolution) keeps the first
        report["setup"] = ins.save_and_find(
            flame.batch.save_setup, setups,
            "millsaph_%s%s_%s.batch" % ("describe_all" if both else "migration_test",
                                        "_%dx%d" % size if size else "",
                                        os.path.basename(path)))
        ins.say("setup: %s" % ins.setup_state(report["setup"]), log)
    except Exception as ex:
        report["error"] = "%s: %s" % (type(ex).__name__, ex)
        ins.say("failed: %s" % ex, log)
    json.dump(report, open(os.path.join(path, "report.json"), "w"), indent=1, sort_keys=True)
    ins.say("done; now run inspect_ofx.py inspect on this Batch Group", log)
    log.close()


if "MILLSAPH_TEST_BATCH" in globals():  # Flame's Python console
    main(str(MILLSAPH_TEST_BATCH).split())
elif __name__ == "__main__":
    main(sys.argv[1:])
