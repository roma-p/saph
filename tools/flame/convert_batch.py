# The Batch Group open in Flame, converted and opened again beside it.
#
# In Flame's Python console (or through the right-click menu of millsaph_batch_hook.py):
#
#   MILLSAPH_CONVERT = ""          # or a .batch to convert instead of the Batch Group open
#   exec(open("<MillSaph>/tools/flame/convert_batch.py").read())
#
# It saves the current Batch Group's setup, converts the copy with convert_setup.py (which does
# not need Flame: see its header), then creates a Batch Group of its own and loads the converted
# setup in it. Nothing of the Batch Group you were in changes, and the setup it saved stays on
# disk beside the converted one.
#
# -> ~/millsaph_flame/convert/<date>/: original.batch, converted/, convert_report.txt
import importlib.util
import os
import sys

TOOLS = "/Users/romainpelle/projects/ftest/MillSaph/tools/flame"


def tools_dir():
    for folder in (globals().get("MILLSAPH_FLAME_TOOLS"), os.environ.get("MILLSAPH_FLAME_TOOLS"),
                   os.path.dirname(os.path.abspath(globals().get("__file__", "."))), TOOLS):
        if folder and os.path.exists(os.path.join(os.path.expanduser(folder), "convert_setup.py")):
            return os.path.expanduser(folder)
    raise RuntimeError("convert_setup.py not found: set MILLSAPH_FLAME_TOOLS")


def module(name):
    path = os.path.join(tools_dir(), name)
    spec = importlib.util.spec_from_file_location("millsaph_" + name[:-3], path)
    loaded = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(loaded)
    return loaded


def main(args):
    import flame
    ins = module("inspect_ofx.py")
    convert = module("convert_setup.py")
    path = ins.out_dir("convert")
    given = next((a for a in args if a.endswith(".batch")), None)
    if given:
        setup = os.path.expanduser(given)
    else:
        saved = ins.save_and_find(flame.batch.save_setup, path, "original.batch")
        files = [f["path"] for f in saved.get("files", []) if f["path"].endswith(".batch")]
        if not files:
            ins.say("the Batch Group could not be saved: %s" % saved.get("error", saved))
            return
        setup = files[0]
        ins.say("saved %s" % setup)
    out = os.path.join(path, "converted")
    convert.main([setup, "--write", out])
    converted = [f for f in sorted(os.listdir(out)) if f.endswith(".batch")]
    if not converted:
        ins.say("nothing was converted")
        return
    result = os.path.join(out, converted[0])
    try:
        flame.batch.create_batch_group("MillSaph_converted")
        flame.batch.load_setup(result)
        ins.say("loaded %s in the Batch Group MillSaph_converted" % os.path.basename(result))
    except Exception as ex:
        ins.say("could not load it (%s). Load it by hand: %s" % (ex, result))


if "MILLSAPH_CONVERT" in globals():  # Flame's Python console
    main(str(MILLSAPH_CONVERT).split())
elif __name__ == "__main__":
    main(sys.argv[1:])
