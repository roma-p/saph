# Opening old Flame setups with our plugins

A Batch setup saved by Flame is `x.batch` (XML: one `<Node>` per node) and a folder `x/` beside
it holding, per node, `<Name>.openfx_node` (which plugin, and the node's own settings) and
`<Name>.params.xml` (the parameters; a Float is an animation channel, so keyframes live there
too). These tools read that, and write nodes of ours in place of another vendor's.

## The two ways in

| | |
|---|---|
| **In Flame** | right-click in the Batch schematic: MillSaph > **Convert this Batch Group**. It saves the setup, converts a copy, and loads the result in a Batch Group of its own, leaving the one you were in alone. The menu comes from `millsaph_batch_hook.py`, which `./install.sh` puts in `/opt/Autodesk/shared/python/` where Flame is installed, with the scripts it runs in `millsaph/` beside it. |
| **In a terminal** | `python3 tools/flame/convert_setup.py <setup.batch\|folder> [--write <folder>]`. Without `--write` it only reports. Given a folder it does every setup under it, a restored project at a time, and ends with one report. Flame is not needed, nor a licence. |

The Flame side only calls the terminal side: all of the conversion is in `convert_setup.py`.

## What it converts, and what it cannot

A node's parameters are copied **as they are**: Flame writes a normalised OFX parameter of
either plugin the same way, so no factor is involved (checked on 593 shared parameters, 587 of
them identical at their defaults). Animation channels are carried over whole, renamed to our
node and parameter. Menu indices go through the table's entry map; an entry we have no
equivalent of falls back to our nearest one, with a warning.

The node keeps its name, its place, its connections, and the project's settings (resolution,
colourspace): only the plugin and its parameters change. Nothing is ever converted in place.

Not converted, and reported instead: a node whose effect we have no equivalent of (left as it
is), their preset menus that are text on our side (the Glare style, the Lens Flare lens: left at
our default), and any setting of theirs we have no control for **that the artist had changed**.

While working on these, install nothing: start Flame with
`DL_PYTHON_HOOK_PATH=<MillSaph>/tools/flame MILLSAPH_FLAME_DEV=1`, and it reads the hook where it
is written, every entry showing. Flame runs on macOS and Linux only, so none of this applies to
Windows, where our plugin serves hosts that have no Flame hooks.

## The files

| File | What | Where it runs |
|---|---|---|
| `convert_setup.py` | one setup or a whole project, converted outside Flame | terminal |
| `convert_batch.py` | the open Batch Group: saved, converted, loaded again | in Flame |
| `millsaph_batch_hook.py` | the right-click menu. An artist sees `Convert this Batch Group` alone; our own entries need `MILLSAPH_FLAME_DEV=1` in Flame's environment | in Flame |
| `mapping.py` | makes `mapping.json`: their parameters to ours, effect by effect | terminal |
| `make_test_batch.py` | the Batch Group a test needs; with `all`, one node per pair of plugins, so a saved setup describes both in the same format | in Flame |
| `inspect_ofx.py` | what Flame knows about an OFX node, and what is left of it when its plugin is gone (`inspect` / `probe` / `compare`) | in Flame, `compare` anywhere |
| `mapping.json` | the table, versioned: a conversion needs nothing else | — |
| `templates/` | our nodes as Flame itself wrote them, one pair of files per effect: every node is rebuilt from these, so the XML is always one Flame produced | — |

## Remaking the table and the templates

Needed when our parameters change (a new effect, a renamed parameter). In Flame, with the other
plugins installed: right-click > MillSaph > *Describe every effect, theirs and ours* (needs
`MILLSAPH_FLAME_DEV=1`). Then, in a terminal:

```sh
python3 tools/flame/mapping.py --json tools/flame/mapping.json --save-templates tools/flame/templates
```

It reads that pass and `~/millsaph_flame/describe_all.json` (the other plugins described in a
host, which stays out of this repository, like the measuring data of `tools/measure`). Each
template is one line of XML, so their diff says which effects changed, not what in them; the
report `mapping.py` prints is where to read that.
