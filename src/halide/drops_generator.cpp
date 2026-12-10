// MS_WarpDrops' centres in Halide (effects/ms_warp.c runs the kernels; the regions are Glare's,
// glare_generator.cpp ms_glare_label_init and ms_glare_label_round with 4 neighbours):
//   ms_drops_weights  each pixel's weight from the luma l of the Centers image: l from 1 up,
//                     (l - Threshold Cntrs) / (1 - Threshold Cntrs) below (none under it), in
//                     the red channel (Glare's labels start where a pixel has some)
//   ms_drops_centres  the first `slots` regions (in their first pixels' order: from the
//                     bottom row up, left to right) listed: each its weights' centroid (the
//                     pixels' corners, (x, y)) and their sum; the slots past the last region
//                     weigh nothing
//
// Images are packed RGBA floats (x, y, c), interleaved, bottom row first; the labels one
// unsigned 32-bit integer per pixel; the list (field, slot).

#include "Halide.h"
#include "mask.h"
#include "shared.h"

using namespace Halide;

namespace {

Var x("x"), y("y"), c("c"), k("k"), s("s");

Expr none() { return Internal::UIntImm::make(UInt(32), 0xffffffffu); }

} // namespace

class DropsWeights : public Generator<DropsWeights> {
  public:
    Input<Buffer<float, 3>> centres{"centres"};
    Input<float> threshold{"threshold"};
    Output<Buffer<float, 3>> weights{"weights"};

    void generate() {
        Expr l = ms_mask::luma(centres, x, y);
        Expr below = select(threshold < 1.0f, max(l - threshold, 0.0f) / (1.0f - threshold), 0.0f);
        Expr w = select(l >= 1.0f, l, below);
        weights(x, y, c) = select(c == 0, w, 0.0f);
        ms::interleaved(centres);
        ms::interleaved(weights);
        weights.bound(c, 0, 4).reorder(c, x, y).unroll(c);
        ms::schedule_2d(weights, get_target().has_gpu_feature());
    }
};

class DropsCentres : public Generator<DropsCentres> {
  public:
    Input<Buffer<float, 3>> weights{"weights"};  // ms_drops_weights
    Input<Buffer<uint32_t, 2>> labels{"labels"}; // the regions settled
    Output<Buffer<float, 2>> list{"list"};       // x, y, weight; per slot

    void generate() {
        const bool gpu = get_target().has_gpu_feature();
        Expr w = labels.width(), h = labels.height(), slots = list.dim(1).extent();
        // (on the GPU, the edges repeated: Halide reads past them in its blocks of rows)
        Func lab = gpu ? BoundaryConditions::repeat_edge(labels) : Func(labels);
        Func weight = gpu ? BoundaryConditions::repeat_edge(weights) : Func(weights);
        // A region's first pixel (its label is its own index).
        Func first("first");
        first(x, y) = select(lab(x, y) == cast<uint32_t>(y * w + x), 1, 0);
        // How many regions start in each row and before each pixel of its row, and before each
        // row.
        Func before("before"), row_count("row_count"), rows_before("rows_before");
        before(x, y) = 0;
        RDom rx(1, max(w - 1, 1), "rx");
        before(rx, y) = before(rx - 1, y) + first(rx - 1, y);
        row_count(y) = before(w - 1, y) + first(w - 1, y);
        rows_before(y) = 0;
        RDom ry(1, max(h - 1, 1), "ry");
        rows_before(ry) = rows_before(ry - 1) + row_count(ry - 1);

        // Each row's sums per slot (weight, weighted offsets from the region's first pixel),
        // one row at a time.
        Func sums_row("sums_row"), sums("sums");
        Expr label = lab(x, y);
        Expr li = cast<int>(min(label, cast<uint32_t>(w * h - 1)));
        Expr lx = clamp(li % w, 0, w - 1), ly = clamp(li / w, 0, h - 1);
        Func slot_of("slot_of");
        slot_of(x, y) = select(label == none(), slots, rows_before(ly) + before(lx, ly));
        Expr wv = weight(x, y, 0);
        Func values("values");
        values(x, y, k) =
            select(k == 0, wv, k == 1, wv * cast<float>(x - lx), wv * cast<float>(y - ly));
        sums_row(s, y, k) = 0.0f;
        RDom px(0, w, "px");
        px.where(slot_of(px, y) < slots);
        sums_row(clamp(slot_of(px, y), 0, slots - 1), y, k) += values(px, y, k);
        sums(s, k) = 0.0f;
        RDom py(0, h, "py");
        sums(s, k) += sums_row(s, py, k);

        // Each slot's first pixel: its row (the rows whose regions all come before it), then
        // its column (the pixels of the row with at most that many regions started by them).
        Func row_of("row_of"), col_of("col_of");
        row_of(s) = 0;
        RDom qy(0, h, "qy");
        row_of(s) += select(rows_before(qy) + row_count(qy) <= s, 1, 0);
        Expr r = clamp(row_of(s), 0, h - 1);
        col_of(s) = 0;
        RDom qx(0, w, "qx");
        col_of(s) += select(before(qx, r) + first(qx, r) <= s - rows_before(r), 1, 0);

        Expr total = sums(s, 0), found = row_of(s) < h && total > 0.0f;
        Expr cxs =
            cast<float>(clamp(col_of(s), 0, w - 1)) + sums(s, 1) / select(found, total, 1.0f);
        Expr cys = cast<float>(r) + sums(s, 2) / select(found, total, 1.0f);
        list(k, s) = select(!found, 0.0f, k == 0, cxs, k == 1, cys, total);

        ms::interleaved(weights);
        list.dim(0).set_bounds(0, 3);

        // Schedule: rows and slots one thread each (no atomics).
        Var yo("yo"), yi("yi"), so("so"), si("si");
        const TailStrategy guard = TailStrategy::GuardWithIf; // (no reads past the image)
        before.compute_root();
        row_count.compute_root();
        rows_before.compute_root();
        sums_row.compute_root();
        sums.compute_root();
        row_of.compute_root();
        col_of.compute_root();
        list.bound(k, 0, 3);
        if (gpu) {
            before.gpu_tile(y, yo, yi, 64, guard);
            before.update().gpu_tile(y, yo, yi, 64, guard);
            row_count.gpu_tile(y, yo, yi, 64, guard);
            rows_before.gpu_single_thread();
            rows_before.update().gpu_single_thread();
            sums_row.gpu_tile(s, y, so, yo, si, yi, 8, 8, guard);
            sums_row.update().reorder(k, px, y).unroll(k).gpu_tile(y, yo, yi, 64, guard);
            sums.gpu_tile(s, so, si, 64, guard);
            sums.update().gpu_tile(s, so, si, 64, guard);
            row_of.gpu_tile(s, so, si, 64, guard);
            row_of.update().gpu_tile(s, so, si, 64, guard);
            col_of.gpu_tile(s, so, si, 64, guard);
            col_of.update().gpu_tile(s, so, si, 64, guard);
            list.gpu_tile(s, so, si, 64, guard);
        } else {
            before.parallel(y);
            before.update().parallel(y);
            sums_row.parallel(y);
            sums_row.update().reorder(k, px, y).unroll(k).parallel(y);
            sums.update().reorder(k, py, s);
        }
    }
};

HALIDE_REGISTER_GENERATOR(DropsWeights, ms_drops_weights)
HALIDE_REGISTER_GENERATOR(DropsCentres, ms_drops_centres)
