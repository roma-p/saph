#!/bin/sh
# Installs build/<mac|lin>/release/ofx/MillSaph.ofx.bundle into the OFX plugin folder:
# /Library/OFX/Plugins on macOS, /usr/OFX/Plugins on Linux.
#
# Where Flame is installed it also puts our Batch menu there (tools/flame/README.md): the hook
# in /opt/Autodesk/shared/python/, the scripts it runs in millsaph/ beside it. Flame runs on
# macOS and Linux only, so there is nothing of this on Windows.
set -e
cd "$(dirname "$0")"

. tools/plugin_path.sh
bundle=$build_dir/$bundle_path
case "$(uname)" in
Darwin) dest=/Library/OFX/Plugins ;;
*)      dest=/usr/OFX/Plugins ;;
esac

[ -d "$bundle" ] || { echo "$bundle not found: run ./build.sh first"; exit 1; }

sudo mkdir -p "$dest"
sudo rm -rf "$dest/MillSaph.ofx.bundle"
sudo cp -R "$bundle" "$dest/"
sudo chmod -R a+rX "$dest/MillSaph.ofx.bundle"
echo "installed $dest/MillSaph.ofx.bundle - restart your DCC."

# the Flame menu, where Flame is installed
hooks=/opt/Autodesk/shared/python
if [ -d "$hooks" ]; then
    as_root=
    [ -w "$hooks" ] || as_root=sudo
    $as_root mkdir -p "$hooks/millsaph"
    $as_root cp tools/flame/millsaph_batch_hook.py "$hooks/"
    scripts="convert_batch.py convert_setup.py mapping.py make_test_batch.py"
    scripts="$scripts inspect_ofx.py mapping.json"
    for f in $scripts; do
        $as_root cp "tools/flame/$f" "$hooks/millsaph/"
    done
    $as_root rm -rf "$hooks/millsaph/templates"
    $as_root cp -R tools/flame/templates "$hooks/millsaph/"
    $as_root chmod -R a+rX "$hooks/millsaph" "$hooks/millsaph_batch_hook.py"
    echo "installed the Flame menu in $hooks - restart Flame, or Python > Reload Python Hooks."
else
    echo "no $hooks: the Flame menu is not installed (Flame runs on macOS and Linux)."
fi
