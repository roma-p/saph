# A right-click menu in Batch for the tools beside this file, so they need no Python console.
# Copy this file into a folder Flame reads hooks from:
#
#   cp tools/flame/millsaph_batch_hook.py /opt/Autodesk/shared/python/
#
# then restart Flame (or Flame > Python > Reload Python Hooks). Right-click in the Batch
# schematic: MillSaph > ... . Remove the file to remove the menu.
#
# The scripts are found through MILLSAPH_FLAME_TOOLS (a folder), else TOOLS below. What each
# one does, and what it writes, is in its own header: convert_batch.py, convert_setup.py,
# inspect_ofx.py, make_test_batch.py, mapping.py.
#
# The menu holds what an artist needs; the rest is ours, to measure and to find things out, and
# it only shows with MILLSAPH_FLAME_DEV=1 in the environment Flame is started in. A delivered
# machine therefore gets the short menu without anything to remember.
import os
import traceback

TOOLS = "/Users/romainpelle/projects/ftest/MillSaph/tools/flame"


def _run(script, variable, mode):
    """A tool in its own globals, as the two lines of its header do in the console."""
    folder = os.path.expanduser(os.environ.get("MILLSAPH_FLAME_TOOLS", TOOLS))
    path = os.path.join(folder, script)
    try:
        source = open(path).read()
    except OSError as ex:
        print("[millsaph] %s not read: %s" % (path, ex))
        return
    try:
        exec(compile(source, path, "exec"),
             {variable: mode, "MILLSAPH_FLAME_TOOLS": folder, "__name__": "millsaph"})
    except Exception:
        print("[millsaph] %s %s failed:\n%s" % (script, mode, traceback.format_exc()))


def _inspect(selection):
    _run("inspect_ofx.py", "MILLSAPH_FLAME", "inspect")


def _inspect_all(selection):
    _run("inspect_ofx.py", "MILLSAPH_FLAME", "inspect --all")


def _convert(selection):
    _run("convert_batch.py", "MILLSAPH_CONVERT", "")


def _load_converted(selection):
    _run("convert_batch.py", "MILLSAPH_CONVERT",
         os.path.expanduser("~/millsaph_flame/test_batch/millsaph_migration_test_batch.batch"))


def _probe(selection):
    _run("inspect_ofx.py", "MILLSAPH_FLAME", "probe")


def _test_batch(selection):
    _run("make_test_batch.py", "MILLSAPH_TEST_BATCH", "6")


def _describe_all(selection):
    _run("make_test_batch.py", "MILLSAPH_TEST_BATCH", "all")


def _test_batch_720(selection):
    _run("make_test_batch.py", "MILLSAPH_TEST_BATCH", "6 1280x720")


# what an artist needs
ACTIONS = [{"name": "Convert this Batch Group", "execute": _convert}]
# ours: measuring, and finding out what a Flame does (MILLSAPH_FLAME_DEV=1)
DEV_ACTIONS = [{"name": "Convert the test setup and open it", "execute": _load_converted},
               {"name": "Inspect OFX nodes", "execute": _inspect},
               {"name": "Inspect every Batch Group", "execute": _inspect_all},
               {"name": "Build the migration test batch", "execute": _test_batch},
               {"name": "Build the migration test batch at 1280x720", "execute": _test_batch_720},
               {"name": "Describe every effect, theirs and ours (slow)", "execute": _describe_all},
               {"name": "Probe our plugins", "execute": _probe}]


def get_batch_custom_ui_actions():
    if os.environ.get("MILLSAPH_FLAME_DEV") in ("1", "true", "yes"):
        return [{"name": "MillSaph", "actions": ACTIONS + DEV_ACTIONS}]
    return [{"name": "MillSaph", "actions": ACTIONS}]
