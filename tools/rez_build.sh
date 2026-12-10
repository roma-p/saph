#!/bin/sh
# rez's build of MillSaph (package.py's build_command; rez is optional, build.sh is the build):
# build.sh, then with "install" the package's files into rez's install folder:
#   ofx/MillSaph.ofx.bundle                        (OFX_PLUGIN_PATH)
#   flame/millsaph_batch_hook.py, flame/millsaph/  (DL_PYTHON_HOOK_PATH, laid out as install.sh does)
set -e
src="$(cd "$(dirname "$0")/.." && pwd)"
"$src/build.sh"
[ "$1" = install ] || exit 0

cd "$src"
. tools/plugin_path.sh
dest="$REZ_BUILD_INSTALL_PATH"
rm -rf "$dest/ofx" "$dest/flame"
mkdir -p "$dest/ofx" "$dest/flame/millsaph"
cp -R "$build_dir/$bundle_path" "$dest/ofx/"
cp tools/flame/millsaph_batch_hook.py "$dest/flame/"
for f in convert_batch.py convert_setup.py mapping.py make_test_batch.py inspect_ofx.py mapping.json; do
    cp "tools/flame/$f" "$dest/flame/millsaph/"
done
cp -R tools/flame/templates "$dest/flame/millsaph/"
chmod -R a+rX "$dest/ofx" "$dest/flame"
