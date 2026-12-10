# A saved Flame Batch setup, with the other vendor's OFX nodes turned into ours.
#
#   python3 tools/flame/convert_setup.py <setup.batch|folder> [--write <folder>] [--force]
#
# Without --write it only reports (a dry run). With --write it copies the whole setup to
# <folder> and converts the copy; what is given is never touched.
#
# Given a FOLDER it does every setup under it, a whole restored project at a time, mirroring the
# tree under --write and ending with one report: per setup what was converted, then the effects
# it met that we have no equivalent of, most used first (which is the list of effects worth
# recreating next), and the settings artists used that our nodes have no control for. As a dry
# run on an archive that is restored but not converted, that report alone says what a migration
# would cost.
#
# A Batch setup is `x.batch` (XML: one <Node> per node) plus a folder `x/` holding, per node,
# `<Name>.openfx_node` (which plugin, and the node's own settings) and `<Name>.params.xml` (the
# parameters, Float ones as Flame animation channels, so keyframes come along). This tool:
#
#   - finds the OpenFX nodes whose plugin is one we have an equivalent of (tools/flame/
#     mapping.py's table, ~/millsaph_flame/mapping.json);
#   - rebuilds each one from a TEMPLATE: the node of our own plugin that the "describe every
#     effect" pass wrote (make_test_batch.py "all"), so the file is one Flame itself produced,
#     with every parameter of ours present at its default;
#   - writes their values into it, parameter by parameter, through the table: Float values and
#     their whole animation channel (the channel renamed to our node and parameter), menu
#     indices through the entry map, the rest copied as it is. No factor: Flame stores both
#     plugins' normalised parameters the same way (tools/flame/mapping.py's header).
#   - keeps the node's name, its place, its connections and the project's settings
#     (resolution, colourspace): only the plugin and its parameters change.
#
# It reports, per node: what was converted, what their node used that we have no control for
# (compared against their own defaults, so only the settings the artist actually changed), and
# every value it could not carry over (their preset menus for the Glare style and the Lens
# Flare lens are text on our side: left at our default and reported).
import argparse
import glob
import json
import os
import re
import shutil
import sys

HOME = os.path.expanduser("~/millsaph_flame")
HERE = os.path.dirname(os.path.abspath(__file__))
# what a conversion needs, versioned beside this file: the table (tools/flame/mapping.py) and
# our nodes as Flame itself wrote them, which every node is rebuilt from. Both are remade by
# `mapping.py --json tools/flame/mapping.json --save-templates tools/flame/templates` after a
# describe pass in Flame, which is also how a change to our parameters shows up: as their diff.
TABLE = os.path.join(HERE, "mapping.json")
TEMPLATES = os.path.join(HERE, "templates")
OUR_ID = "com.xiaoluo.millsaph."
OUR_LABEL, THEIR_LABEL = "MS_", "S_"


class Report:
    def __init__(self, verbose=True):
        self.lines = []
        self.verbose = verbose
        self.counts = {"converted": 0, "left": 0, "copied": 0, "defaulted": 0, "warnings": 0,
                       "setups": 0}
        self.missing = {}   # their effect with no equivalent -> how many nodes
        self.lost = {}      # a setting of theirs we cannot carry -> how many nodes
        self.setups = []

    def say(self, text, kind=None, quiet=False):
        self.lines.append(text)
        if self.verbose or not quiet:
            print(text)
        if kind:
            self.counts[kind] = self.counts.get(kind, 0) + 1

    def warn(self, text, what=None):
        self.say("    ! " + text, "warnings", quiet=True)
        if what:
            self.lost[what] = self.lost.get(what, 0) + 1

    def ranked(self, counter, title, limit=20):
        if not counter:
            return
        self.say("")
        self.say(title)
        for name, count in sorted(counter.items(), key=lambda x: (-x[1], x[0]))[:limit]:
            self.say("  %5d  %s" % (count, name))
        if len(counter) > limit:
            self.say("  ... and %d more" % (len(counter) - limit))


def load_mapping(path=None):
    for candidate in (path, TABLE, os.path.join(HOME, "mapping.json")):
        if candidate and os.path.exists(candidate):
            with open(candidate) as f:
                return json.load(f)
    sys.exit("no table: make one with tools/flame/mapping.py")


def template_folder(folder=None):
    """Where our nodes as Flame wrote them are: beside this file, or a describe pass."""
    for candidate in (folder, TEMPLATES):
        if candidate and os.path.isdir(candidate):
            return candidate
    folders = sorted(glob.glob(os.path.join(HOME, "test_batch", "millsaph_describe_all_*_batch")))
    if not folders:
        sys.exit("no templates in %s and no describe pass in %s/test_batch" % (TEMPLATES, HOME))
    return folders[-1]


def templates(folder):
    """{effect: {"node": text, "params": text}} of our plugins: the files this folder holds,
    named MS_<Effect>.<kind> beside this file, or T<nn>_MS_<Effect>.<kind> in a describe pass
    (where their own nodes sit too, and are not needed: their defaults are in the table)."""
    out = {}
    for name in sorted(os.listdir(folder)):
        m = re.match(r"(?:T\d+_)?%s(.+)\.(openfx_node|params\.xml)$" % OUR_LABEL, name)
        if not m:
            continue
        with open(os.path.join(folder, name)) as f:
            text = f.read()
        side = out.setdefault(m.group(1), {})
        side["node" if m.group(2) == "openfx_node" else "params"] = text
    return out


def parameters(text):
    """{script name: {label, type, body}} of a params.xml, in file order."""
    out = {}
    for m in re.finditer(r'<Parameter Name="([^"]+)" Type="([^"]+)">(.*?)</Parameter>', text,
                         re.S):
        label, kind, body = m.group(1), m.group(2), m.group(3)
        channel = re.search(r'<Channel Name="([^"]+)"', body)
        script = channel.group(1).split("/")[-1] if channel else label.replace(" ", "_")
        out[script.lower()] = {"label": label, "type": kind, "body": body, "whole": m.group(0)}
    return out


def value_of(body):
    m = re.search(r"<Value>([^<]+)</Value>", body) or re.search(r"<value>([^<]*)</value>", body)
    return m.group(1).strip() if m else None


def rename_channels(body, node, effect, our_param):
    """Their <Data> block as ours: the channel path is scene/<node>/<plugin>/[group/]<param>."""
    def fix(m):
        parts = m.group(1).split("/")
        if len(parts) == 1:
            return '<Channel Name="%s"' % our_param
        return '<Channel Name="%s"' % "/".join(
            ["scene", node, OUR_LABEL + effect, our_param])
    return re.sub(r'<Channel Name="([^"]+)"', fix, body)


def convert_params(effect, node, their_text, our_text, table, report):
    """Our template's params.xml with their values in it."""
    theirs, ours = parameters(their_text), parameters(our_text)
    matched = table["matched"]
    out = our_text
    for name, their in sorted(theirs.items()):
        entry = matched.get(name)
        if entry is None:
            drop = table["only_theirs"].get(name, {})
            if not drop.get("drop") and value_of(their["body"]) not in (None,
                                                                         drop.get("default")):
                report.warn("%s = %s: no control of ours" % (their["label"],
                                                             value_of(their["body"])),
                            "%s %s" % (effect, their["label"]))
            continue
        our_name = entry["ours"]
        mine = ours.get(our_name)
        if mine is None:
            report.warn("%s: our %s is not in the template" % (their["label"], our_name))
            continue
        if mine["type"] == "TextField" and their["type"] == "Popup":
            report.warn("%s: their preset menu (index %s) is text on our side, left at our "
                        "default" % (their["label"], value_of(their["body"])))
            continue
        body = their["body"]
        if their["type"] == "Popup" and our_name in table["menus"]:
            menu = table["menus"][our_name]
            index_map = menu.get("index_map")
            index = int(float(value_of(body) or 0))
            if index_map and index < len(index_map):
                target = index_map[index]
                if target is None:
                    target = len(menu["ours"]) - 1
                    report.warn("%s = %s (%s): nothing of ours, set to %s" % (
                        their["label"], index, menu["theirs"][index], menu["ours"][target]))
                body = re.sub(r"(<value>)[^<]*(</value>)", r"\g<1>%d\g<2>" % target, body)
        elif "<Channel" in body:
            body = rename_channels(body, node, effect, our_name)
        new = '<Parameter Name="%s" Type="%s">%s</Parameter>' % (mine["label"], mine["type"],
                                                                 body)
        out = out.replace(mine["whole"], new, 1)
        report.counts["copied"] += 1
    return out


def convert_node_file(their_text, our_text):
    """Their node file with our plugin in it: the State's plugin fields, nothing else."""
    out = their_text
    for tag in ("OpenFX_Plugin_ID", "OpenFX_Plugin_Label", "OpenFX_Plugin_Group",
                "OpenFX_Inputs", "OpenFX_Inputs_Comp", "OpenFX_Output_Comp", "OFXSideParameters"):
        mine = re.search(r"<%s>.*?</%s>|<%s/>" % (tag, tag, tag), our_text, re.S)
        if not mine:
            continue
        out, count = re.subn(r"<%s>.*?</%s>|<%s/>" % (tag, tag, tag), lambda m: mine.group(0),
                             out, count=1, flags=re.S)
        if not count:  # their file does not have it: put it after the plugin's label
            out = out.replace("</OpenFX_Plugin_Label>",
                              "</OpenFX_Plugin_Label>" + mine.group(0), 1)
    return out


def nodes_of(batch_text):
    """[(name, plugin-less node XML)] for every OpenFX node of a .batch."""
    out = []
    for m in re.finditer(r"<Node>.*?</Node>", batch_text, re.S):
        if "<Type>OpenFX</Type>" not in m.group(0):
            continue
        name = re.search(r"<Name>([^<]*)</Name>", m.group(0))
        if name:
            out.append(name.group(1))
    return out


def convert_setup(batch, out_folder, mapping, pass_folder, report, write):
    source_dir = batch[:-len(".batch")]
    if not os.path.isdir(source_dir):
        sys.exit("%s: the setup's folder is missing beside it" % source_dir)
    temps = templates(pass_folder)
    with open(batch) as f:
        batch_text = f.read()
    if write:
        shutil.copytree(source_dir, os.path.join(out_folder, os.path.basename(source_dir)))
        shutil.copy2(batch, os.path.join(out_folder, os.path.basename(batch)))
        work_dir = os.path.join(out_folder, os.path.basename(source_dir))
    else:
        work_dir = None
    before = dict(report.counts)
    report.say("setup %s: %d OpenFX nodes" % (os.path.basename(batch),
                                              len(nodes_of(batch_text))), "setups", quiet=True)
    for name in nodes_of(batch_text):
        node_file = os.path.join(source_dir, name + ".openfx_node")
        params_file = os.path.join(source_dir, name + ".params.xml")
        if not os.path.exists(node_file):
            report.say("  %-24s no node file beside the setup" % name, "left")
            continue
        with open(node_file) as f:
            their_node = f.read()
        label = re.search(r"<OpenFX_Plugin_Label>([^<]*)</OpenFX_Plugin_Label>", their_node)
        label = label.group(1).strip() if label else ""
        effect = label[len(THEIR_LABEL):] if label.startswith(THEIR_LABEL) else None
        table = mapping["effects"].get(effect or "")
        if not table or effect not in temps or "params" not in temps[effect]:
            report.say("  %-24s %-22s left as it is" % (name, label or "?"), "left",
                       quiet=True)
            if effect:
                report.missing[label] = report.missing.get(label, 0) + 1
            continue
        report.say("  %-24s %-22s -> %s%s" % (name, label, OUR_LABEL, effect), "converted",
                   quiet=True)
        new_node = convert_node_file(their_node, temps[effect]["node"])
        with open(params_file) as f:
            their_params = f.read()
        new_params = convert_params(effect, name, their_params, temps[effect]["params"],
                                    table, report)
        if write:
            with open(os.path.join(work_dir, name + ".openfx_node"), "w") as f:
                f.write(new_node)
            with open(os.path.join(work_dir, name + ".params.xml"), "w") as f:
                f.write(new_params)
    done = report.counts["converted"] - before["converted"]
    left = report.counts["left"] - before["left"]
    report.setups.append((batch, done, left))
    if not report.verbose:
        print("  %-58s %3d converted, %3d left" % (os.path.basename(batch)[:58], done, left))
    return report


def find_setups(folder):
    """Every .batch under a folder, without walking into the setups' own folders."""
    out = []
    for here, folders, files in os.walk(folder):
        setups = [f for f in files if f.endswith(".batch")]
        out += [os.path.join(here, f) for f in sorted(setups)]
        theirs = {f[:-len(".batch")] for f in setups}
        folders[:] = [d for d in sorted(folders) if d not in theirs]
    return out


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("batch", help="a saved Batch setup (.batch) or a folder of them")
    ap.add_argument("--write", help="a folder to write the converted copy in")
    ap.add_argument("--force", action="store_true", help="write even if the folder exists")
    ap.add_argument("--mapping")
    ap.add_argument("--templates", help="another folder of our nodes (default: %s)" % TEMPLATES)
    args = ap.parse_args(argv)

    mapping = load_mapping(args.mapping)
    pass_folder = template_folder(args.templates)
    target = os.path.abspath(args.batch)
    setups = find_setups(target) if os.path.isdir(target) else [target]
    report = Report(verbose=len(setups) == 1)
    report.say("table %s, templates %s" % (os.path.basename(args.mapping or TABLE),
                                           os.path.basename(pass_folder)))
    if args.write:
        if os.path.exists(args.write) and not args.force:
            sys.exit("%s exists: pass --force to write in it" % args.write)
        os.makedirs(args.write, exist_ok=True)
    else:
        report.say("dry run: nothing is written (--write <folder> to convert a copy)")
    if os.path.isdir(target):
        report.say("%d setups under %s" % (len(setups), target))
    for setup in setups:
        out = args.write
        if out and os.path.isdir(target):
            out = os.path.join(out, os.path.relpath(os.path.dirname(setup), target))
            os.makedirs(out, exist_ok=True)
        try:
            convert_setup(setup, out, mapping, pass_folder, report, bool(args.write))
        except SystemExit as ex:
            report.say("  %-58s skipped: %s" % (os.path.basename(setup)[:58], ex))
    c = report.counts
    report.say("")
    report.say("%d setups, %d nodes converted, %d left as they are, %d values carried over, "
               "%d warnings" % (c["setups"], c["converted"], c["left"], c["copied"],
                                c["warnings"]))
    report.ranked(report.missing, "their effects we have no equivalent of, most used first:")
    report.ranked(report.lost, "settings in use that our nodes have no control for:")
    if args.write:
        with open(os.path.join(args.write, "convert_report.txt"), "w") as f:
            f.write("\n".join(report.lines) + "\n")
        report.say("-> %s (with convert_report.txt)" % args.write)


if __name__ == "__main__":
    main(sys.argv[1:])
