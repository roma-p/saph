# What Flame knows about an OFX node, and what survives when its plugin is gone.
#
# Read-only on the Batch setup (it only writes files, under ~/millsaph_flame/). It answers the
# questions a converter needs: is a node whose plugin is missing still there, does Flame still
# say which plugin it was, are its parameter values still reachable from Python or from a saved
# node setup, and what does that setup file look like.
#
# In Flame's Python console (Batch open):
#
#   MILLSAPH_FLAME = "inspect"
#   exec(open("<MillSaph>/tools/flame/inspect_ofx.py").read())
#
#   inspect [--all] [--no-setup]  every OFX node of the current Batch Group (--all: of every
#                                 Batch Group of the desktop): its plugin, its Python
#                                 attributes and their values, its connections, and its node
#                                 setup saved to disk; plus the Batch setup itself
#                                 (--no-setup: neither), and what Flame has as OFX plugins.
#                                 -> ~/millsaph_flame/inspect/<date>/
#   probe [MS_Name ...]           one OpenFX node per MillSaph effect, its default setup saved,
#                                 the node deleted again: our side of the same files.
#                                 Creates and deletes nodes in the current Batch Group.
#   compare <A> <B>               two runs of `inspect` (their folders), or two files: what
#                                 changed. Needs no Flame: python3 inspect_ofx.py compare A B
#
# The test it is for: in a Flame that has the old plugins, set a few nodes up, save the Batch
# setup, run `inspect`. Then move the plugin bundle out of the OFX folder (/usr/OFX/Plugins on
# Linux, /Library/OFX/Plugins on macOS), delete ofxPluginCache.xml in the Flame version's
# status folder, restart Flame, load that same Batch setup, run `inspect` again. Then
# `compare` the two folders: it says, node by node, what Flame still knows without the plugin.
import datetime
import difflib
import glob
import json
import os
import re
import sys
import xml.etree.ElementTree as ET

HOME = os.path.expanduser("~/millsaph_flame")
OURS = "MS_"  # our plugins' labels, as Flame's Load Plugin lists them
# attributes worth reading on any node, beyond what node.attributes lists
EXTRA = ["name", "type", "plugin_name", "pos_x", "pos_y", "sockets", "input_sockets",
         "output_sockets", "attributes", "node_type", "context", "duration"]
PREVIEW = 4000  # characters of a setup file put in the report
TEXT_PRINTABLE = 0.9  # a file is text when this much of its first bytes is printable


def say(text, log=None):
    print("[millsaph] %s" % text)
    if log:
        log.write(text + "\n")
        log.flush()


def out_dir(kind):
    base = os.path.join(HOME, kind, datetime.datetime.now().strftime("%Y%m%d-%H%M%S"))
    path, nth = base, 2
    while os.path.exists(os.path.join(path, "report.json")):  # a second run in that second
        path, nth = "%s-%d" % (base, nth), nth + 1
    os.makedirs(os.path.join(path, "setups"), exist_ok=True)
    return path


def short(value):
    """A value as the report keeps it: JSON when it can, its repr otherwise, never huge."""
    try:
        json.dumps(value)
        if not isinstance(value, str) or len(value) <= 2000:
            return value
    except (TypeError, ValueError):
        pass
    try:
        text = repr(value)
        if not isinstance(text, str):
            raise TypeError("repr gave a %s" % type(text).__name__)
    except Exception as ex:
        return "unprintable %s (%s)" % (type(value).__name__, ex)
    return text[:2000] + (" ...(%d)" % len(text) if len(text) > 2000 else "")


def read_attr(node, name):
    """(value, type name) of one attribute, or the exception it raised."""
    try:
        value = getattr(node, name)
    except Exception as ex:
        return {"error": "%s: %s" % (type(ex).__name__, ex)}
    kind = type(value).__name__
    out = {"type": kind}
    # Flame's attributes are objects; the value is in .value, the menu's entries in .values
    for field in ("value", "values"):
        if hasattr(value, field):
            try:
                out[field] = short(getattr(value, field))
            except Exception as ex:
                out[field] = "error %s: %s" % (type(ex).__name__, ex)
    if "value" not in out:
        out["value"] = short(value)
    return out


def is_text(data):
    if b"\0" in data:
        return False
    printable = sum(1 for b in data if 32 <= b < 127 or b in (9, 10, 13))
    return not data or printable / len(data) >= TEXT_PRINTABLE


def describe_file(path):
    """What a saved setup is: its size, text or not, its lines, the start of it.
    A Batch setup is a .batch file with a folder of its own beside it, one file per node."""
    if os.path.isdir(path):
        names = sorted(os.listdir(path))
        return {"path": path, "directory": True, "count": len(names),
                "contents": [{"name": n, "size": os.path.getsize(os.path.join(path, n))}
                             for n in names[:128] if os.path.isfile(os.path.join(path, n))]}
    info = {"path": path, "size": os.path.getsize(path)}
    with open(path, "rb") as f:
        head = f.read(65536)
    info["text"] = is_text(head)
    if info["text"]:
        text = head.decode("utf-8", "replace")
        info["lines_in_head"] = text.count("\n")
        info["preview"] = text[:PREVIEW]
    else:
        info["preview_hex"] = head[:256].hex()
    return info


def save_and_find(save, folder, stem):
    """`save(path)` with no extension of ours: Flame picks it. Returns what appeared."""
    before = set(os.listdir(folder))
    target = os.path.join(folder, stem)
    result = {"asked": target}
    try:
        result["returned"] = short(save(target))
    except Exception as ex:
        result["error"] = "%s: %s" % (type(ex).__name__, ex)
    made = [os.path.join(folder, n) for n in sorted(set(os.listdir(folder)) - before)]
    if os.path.exists(target) and target not in made:
        made.append(target)
    result["files"] = [describe_file(p) for p in made]
    return result


def ofx_environment():
    """What Flame has as OFX plugins: the folders, and its plugin cache."""
    env = {"OFX_PLUGIN_PATH": os.environ.get("OFX_PLUGIN_PATH", ""), "folders": {}, "caches": []}
    folders = ["/usr/OFX/Plugins", "/Library/OFX/Plugins"]
    folders += [p for p in env["OFX_PLUGIN_PATH"].split(":") if p]
    for folder in folders:
        try:
            env["folders"][folder] = sorted(os.listdir(folder))
        except OSError as ex:
            env["folders"][folder] = "not read: %s" % ex
    for cache in sorted(glob.glob("/opt/Autodesk/*/status/ofxPluginCache.xml")):
        env["caches"].append(plugin_cache(cache))
    return env


def plugin_cache(path):
    """Flame's scan of the OFX plugins: per bundle, every plugin's identifier and label.
    That label is what Load Plugin shows and what node.plugin_name returns."""
    item = {"path": path, "size": os.path.getsize(path), "bundles": []}
    try:
        root = ET.parse(path).getroot()
    except Exception as ex:
        item["error"] = "%s: %s" % (type(ex).__name__, ex)
        return item
    for bundle in root.findall("bundle"):
        binary = bundle.find("binary")
        plugins = []
        for plugin in bundle.findall("plugin"):
            label = ""
            for prop in plugin.findall("./apiproperties/property"):
                if prop.get("name") in ("OfxPropLabel", "OfxPropShortLabel", "OfxPropLongLabel"):
                    value = prop.find("value")
                    label = label or (value.get("value") if value is not None else "")
            plugins.append({"id": plugin.get("name"), "label": label})
        entry = {"path": binary.get("bundle_path") if binary is not None else "?",
                 "binary_size": binary.get("size") if binary is not None else "",
                 "plugins": plugins, "count": len(plugins),
                 "ours": sum(1 for x in plugins if x["label"].startswith(OURS))}
        item["bundles"].append(entry)
    return item


def looks_ofx(node, report):
    """An OFX node: what its type says, or the plugin calls Flame puts on it."""
    kind = str(report["values"].get("type", {}).get("value", ""))
    if "ofx" in kind.lower():
        return True
    if hasattr(node, "plugin_name") or hasattr(node, "change_plugin"):
        return True
    return "plugin_name" in report["attributes_listed"]


def node_report(node, folder, index, log, with_setup):
    """One node: everything Python says about it, and its setup saved to disk."""
    try:
        attributes = sorted(str(a) for a in node.attributes)
    except Exception:
        attributes = []
    report = {"index": index, "dir": sorted(d for d in dir(node) if not d.startswith("__")),
              "attributes_listed": attributes, "values": {}}
    for name in sorted(set(attributes) | set(EXTRA)):
        if name in report["dir"] or name in attributes:
            report["values"][name] = read_attr(node, name)
    plugin = report["values"].get("plugin_name", {}).get("value", "")
    name = report["values"].get("name", {}).get("value", "node%d" % index)
    report["is_ofx"] = looks_ofx(node, report)
    report["plugin"] = plugin if isinstance(plugin, str) else ""
    report["ours"] = report["plugin"].startswith(OURS)
    if with_setup and report["is_ofx"] and hasattr(node, "save_node_setup"):
        stem = re.sub(r"[^A-Za-z0-9_.-]", "_", "%02d_%s" % (index, name))
        report["setup"] = save_and_find(node.save_node_setup, folder, stem)
    say("  %-24s %-20s plugin=%-24s attrs=%d" % (
        name, report["values"].get("type", {}).get("value", "?"),
        report["plugin"] or "-", len(attributes)), log)
    return report


def batch_groups(every):
    """(name, PyBatch) to go through: the current Batch Group, or all of the desktop's."""
    import flame
    if not every:
        return [("current", flame.batch)]
    try:
        desktop = flame.project.current_project.current_workspace.desktop
        groups = [(str(short(g.name))[:64], g) for g in desktop.batch_groups]
        return groups or [("current", flame.batch)]
    except Exception as ex:
        say("every Batch Group: not reachable (%s); the current one only" % ex)
        return [("current", flame.batch)]


def inspect(args):
    import flame
    every = "--all" in args
    with_setup = "--no-setup" not in args
    path = out_dir("inspect")
    log = open(os.path.join(path, "report.txt"), "w")
    say("inspect -> %s" % path, log)
    report = {"when": datetime.datetime.now().isoformat(timespec="seconds"),
              "flame": {}, "ofx": ofx_environment(), "groups": []}
    for name in ("get_version", "get_version_major", "get_version_minor", "get_version_patch"):
        try:
            report["flame"][name] = short(getattr(flame, name)())
        except Exception as ex:
            report["flame"][name] = "error: %s" % ex
    report["flame"]["python"] = sys.version
    say("Flame %s, python %s" % (report["flame"].get("get_version", "?"),
                                 sys.version.split()[0]), log)
    for folder, names in report["ofx"]["folders"].items():
        listed = names if isinstance(names, str) else ", ".join(names) or "empty"
        say("OFX %s: %s" % (folder, listed), log)
    for cache in report["ofx"]["caches"]:
        say("OFX cache %s" % cache["path"], log)
        for bundle in cache.get("bundles", []):
            say("  %-52s %4d plugins, %d ours" % (
                os.path.basename(bundle["path"]), bundle["count"], bundle["ours"]), log)
    setups = os.path.join(path, "setups")
    for group_name, group in batch_groups(every):
        say("Batch Group %s" % group_name, log)
        item = {"name": group_name, "nodes": []}
        try:
            nodes = list(group.nodes)
        except Exception as ex:
            item["error"] = "nodes: %s" % ex
            say("  nodes not reachable: %s" % ex, log)
            report["groups"].append(item)
            continue
        item["node_count"] = len(nodes)
        for i, node in enumerate(nodes):
            try:
                node_item = node_report(node, setups, i, log, with_setup)
            except Exception as ex:
                node_item = {"index": i, "error": "%s: %s" % (type(ex).__name__, ex)}
                say("  node %d failed: %s" % (i, ex), log)
            item["nodes"].append(node_item)
        if with_setup and hasattr(group, "save_setup"):
            stem = re.sub(r"[^A-Za-z0-9_.-]", "_", group_name) + ".batch"
            item["batch_setup"] = save_and_find(group.save_setup, setups, stem)
        ofx = [n for n in item["nodes"] if n.get("is_ofx")]
        say("  %d nodes, %d OFX, %d of them ours" % (
            item["node_count"], len(ofx), sum(1 for n in ofx if n.get("ours"))), log)
        report["groups"].append(item)
    json.dump(report, open(os.path.join(path, "report.json"), "w"), indent=1, sort_keys=True)
    say("done: report.json, report.txt, setups/ in %s" % path, log)
    log.close()
    return path


def probe(args):
    """Our own nodes' default setups: created, saved, deleted again."""
    import flame
    wanted = [a for a in args if not a.startswith("-")]
    path = out_dir("probe")
    log = open(os.path.join(path, "report.txt"), "w")
    say("probe -> %s (creates and deletes nodes in the current Batch Group)" % path, log)
    report = {"when": datetime.datetime.now().isoformat(timespec="seconds"), "nodes": []}
    setups = os.path.join(path, "setups")
    node = None
    try:
        node = flame.batch.create_node("OpenFX")
        plugins = read_attr(node, "plugin_name")
        report["plugin_name_attribute"] = plugins
        listed = plugins.get("values") if isinstance(plugins.get("values"), list) else []
        report["plugins_listed"] = listed
        say("Load Plugin lists %d plugins%s" % (
            len(listed), ": " + ", ".join(map(str, listed[:40])) if listed else ""), log)
        names = wanted or [p for p in map(str, listed) if p.startswith(OURS)]
        for i, plugin in enumerate(names):
            item = {"plugin": plugin}
            try:
                node.change_plugin(plugin)
                item["after_change"] = node_report(node, setups, i, log, True)
            except Exception as ex:
                item["error"] = "%s: %s" % (type(ex).__name__, ex)
                say("  %s failed: %s" % (plugin, ex), log)
            report["nodes"].append(item)
    except Exception as ex:
        report["error"] = "%s: %s" % (type(ex).__name__, ex)
        say("failed: %s" % ex, log)
    finally:
        if node is not None:
            try:
                flame.delete(node)
                say("the node was deleted", log)
            except Exception as ex:
                say("THE NODE IS STILL THERE, delete it by hand: %s" % ex, log)
    json.dump(report, open(os.path.join(path, "report.json"), "w"), indent=1, sort_keys=True)
    say("done: %s" % path, log)
    log.close()
    return path


def diff_files(a, b, log):
    da, db = describe_file(a), describe_file(b)
    say("  %s: %d B %s -> %d B %s" % (os.path.basename(a), da["size"],
                                      "text" if da["text"] else "binary",
                                      db["size"], "text" if db["text"] else "binary"), log)
    if da["size"] == db["size"] and open(a, "rb").read() == open(b, "rb").read():
        say("    identical", log)
        return
    if da["text"] and db["text"]:
        lines = list(difflib.unified_diff(open(a, errors="replace").read().splitlines(),
                                          open(b, errors="replace").read().splitlines(),
                                          "A", "B", lineterm="", n=1))
        say("    %d diff lines" % len(lines), log)
        for line in lines[:200]:
            say("    %s" % line, log)
        if len(lines) > 200:
            say("    ... %d more" % (len(lines) - 200), log)
        return
    ba, bb = open(a, "rb").read(), open(b, "rb").read()
    runs, start = [], None
    for i in range(max(len(ba), len(bb))):
        same = i < len(ba) and i < len(bb) and ba[i] == bb[i]
        if not same and start is None:
            start = i
        elif same and start is not None:
            runs.append((start, i))
            start = None
    if start is not None:
        runs.append((start, max(len(ba), len(bb))))
    say("    %d differing ranges" % len(runs), log)
    for first, last in runs[:20]:
        say("    %d..%d  A %s  B %s" % (first, last, ba[first:min(last, first + 24)].hex(),
                                        bb[first:min(last, first + 24)].hex()), log)


def setup_state(setup):
    """A saved node setup in one line: what came out of save_node_setup."""
    if not setup:
        return "not saved"
    if setup.get("error"):
        return "error %s" % setup["error"]
    files = setup.get("files", [])
    if not files:
        return "no file written"
    return ", ".join("%s/ %d files" % (os.path.basename(f["path"]), f["count"])
                     if f.get("directory") else
                     "%s %d B %s" % (os.path.basename(f["path"]), f["size"],
                                     "text" if f.get("text") else "binary") for f in files)


def nodes_by_name(report):
    out = {}
    for group in report.get("groups", []):
        for node in group["nodes"]:
            name = node.get("values", {}).get("name", {}).get("value")
            out["%s/%s" % (group["name"], name or "node%s" % node.get("index"))] = node
    return out


def compare(args):
    """Two `inspect` folders (or two files): what Flame still knows in the second one."""
    if len(args) < 2:
        print("usage: compare <A> <B>")
        return
    a, b = (os.path.expanduser(x.rstrip("/")) for x in args[:2])
    os.makedirs(HOME, exist_ok=True)
    log = open(os.path.join(HOME, "compare.txt"), "w")
    if os.path.isfile(a) and os.path.isfile(b):
        diff_files(a, b, log)
        return
    ra = json.load(open(os.path.join(a, "report.json")))
    rb = json.load(open(os.path.join(b, "report.json")))
    say("A %s" % a, log)
    say("B %s" % b, log)
    na, nb = nodes_by_name(ra), nodes_by_name(rb)
    say("nodes: A %d, B %d; only in A: %s; only in B: %s" % (
        len(na), len(nb), ", ".join(sorted(set(na) - set(nb))) or "-",
        ", ".join(sorted(set(nb) - set(na))) or "-"), log)
    for name in sorted(set(na) & set(nb)):
        x, y = na[name], nb[name]
        say("%s" % name, log)
        say("  plugin   A %-24s B %s" % (x.get("plugin") or "-", y.get("plugin") or "-"), log)
        say("  attrs    A %-4d                     B %d" % (
            len(x.get("attributes_listed", [])), len(y.get("attributes_listed", []))), log)
        say("  setup    A %-24s B %s" % (setup_state(x.get("setup")),
                                          setup_state(y.get("setup"))), log)
        gone = [k for k in x.get("values", {})
                if x["values"][k].get("value") != y.get("values", {}).get(k, {}).get("value")]
        say("  values that changed: %s" % (", ".join(sorted(gone)) or "none"), log)
        fa = [f["path"] for f in x.get("setup", {}).get("files", [])]
        fb = [f["path"] for f in y.get("setup", {}).get("files", [])]
        for pa, pb in zip(fa, fb):
            if os.path.exists(pa) and os.path.exists(pb):
                diff_files(pa, pb, log)
    if log:
        say("written to %s" % log.name)
        log.close()


def main(args):
    if args and args[0] == "inspect":
        inspect(args[1:])
    elif args and args[0] == "probe":
        probe(args[1:])
    elif args and args[0] == "compare":
        compare(args[1:])
    else:
        print("usage: inspect [--all] [--no-setup] | probe [MS_Name ...] | compare <A> <B>")


if "MILLSAPH_FLAME" in globals():  # Flame's Python console
    main(MILLSAPH_FLAME.split())
elif __name__ == "__main__":
    main(sys.argv[1:])
