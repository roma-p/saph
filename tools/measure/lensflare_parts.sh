#!/bin/sh
# Whether Lens Flare's draw parts draw their rows as the pass that draws any row does
# (GLARE_DRAW_ANY): every preset, and the default lens with a few settings, rendered by
# millsaph_bench as in use and with every row drawn by that pass (the profile's
# lensflare_any), on the CPU and the GPU, compared. A part that leaves out an option its rows
# have (ms_lensflare.c row_part against glare_elements.h's ElementFrame::pick, ...) differs.
#
#   tools/measure/lensflare_parts.sh [width height]   (default 480 270)
#
# Run ./build.sh first. Prints the cases that differ by more than LIMIT of their brightest
# value (the sums' order differs: about 1e-6); exit status 1 if any does.
set -e
cd "$(dirname "$0")/../.."
. tools/plugin_path.sh
width=${1:-480}
height=${2:-270}
limit=1e-4
bench=$build_dir/bin/millsaph_bench

out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
presets=$(ls presets/lensflare/*.json | wc -l)
# each case twice: as in use, then all by GLARE_DRAW_ANY
{
    for settings in "" "scale_widths=0.6" "hotspot=0.45 hotspot_y=0.55" "same" \
        "atmosphere_amp=1 atmosphere_detail=1" "same diffraction_glow=1 glow_width=0.2"; do
        echo "lf ${settings:-defaults} | MS_LensFlare | $settings"
        echo "lf ${settings:-defaults} any | MS_LensFlare | $settings profile=lensflare_any"
    done
    i=1
    while [ $i -le "$presets" ]; do
        echo "lf preset $i | MS_LensFlare | preset=$i"
        echo "lf preset $i any | MS_LensFlare | preset=$i profile=lensflare_any"
        i=$((i + 1))
    done
} > "$out/cases.txt"
"$bench" --cases "$out/cases.txt" --dump "$out" "$width" "$height" 2 > "$out/bench.log"

python3 - "$out" "$limit" << 'EOF'
import glob, os, sys
import numpy as np
out, limit = sys.argv[1], float(sys.argv[2])
n = differ = 0
for any_path in sorted(glob.glob(os.path.join(out, "*_any_*.raw"))):
    used_path = any_path.replace("_any_", "_")
    if not os.path.exists(used_path):
        print("MISSING", os.path.basename(used_path))
        differ += 1
        continue
    a, b = np.fromfile(used_path, np.float32), np.fromfile(any_path, np.float32)
    peak = max(float(np.abs(a).max()), 1e-6)
    d = float(np.abs(a - b).max()) / peak
    n += 1
    if d > limit:
        differ += 1
        print("DIFFERS %-40s %.3g of its brightest" % (os.path.basename(used_path)[:-4], d))
print("%d renders: %d differ" % (n, differ))
sys.exit(1 if differ else 0)
EOF
