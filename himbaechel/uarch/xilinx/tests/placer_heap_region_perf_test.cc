/*
 *  nextpnr -- Next Generation Place and Route
 *
 *  Copyright (C) 2026  nextpnr contributors
 *
 *  Permission to use, copy, modify, and/or distribute this software for any
 *  purpose with or without fee is hereby granted, provided that the above
 *  copyright notice and this permission notice appear in all copies.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 *  WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 *  MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 *  ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 *  WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 *  ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 *  OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 */

#include <set>
#include <string>
#include <utility>
#include <vector>
#include "command.h"
#include "gtest/gtest.h"
#include "nextpnr.h"
#include "placer_heap.h"
#include "uarch/xilinx/xilinx.h"

#define HIMBAECHEL_CONSTIDS "uarch/xilinx/constids.inc"
#include "himbaechel_constids.h"

USING_NEXTPNR_NAMESPACE

class XilinxPlacerHeapRegionPerfTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        init_share_dirname();
        ArchArgs chipArgs;
        chipArgs.device = "xc7a50tcsg324-1";
        ctx = new Context(chipArgs);
        ctx->uarch->init(ctx);
        ctx->late_init();
        xil = reinterpret_cast<XilinxImpl *>(ctx->uarch.get());
        ctx->settings[ctx->id("timing_driven")] = Property(0, 1);
        ctx->settings[ctx->id("target_freq")] = std::to_string(100e6);
        ctx->settings[ctx->id("placerHeap/alpha")] = std::string("0.1");
        ctx->settings[ctx->id("placerHeap/beta")] = std::string("0.9");
        ctx->settings[ctx->id("placerHeap/criticalityExponent")] = Property(2);
        ctx->settings[ctx->id("placerHeap/timingWeight")] = Property(10);
        ctx->settings[ctx->id("placer/noRefine")] = Property(1, 1);
    }

    void TearDown() override { delete ctx; }

    CellInfo *make_ff(const std::string &name, NetInfo *clk, NetInfo *d)
    {
        CellInfo *ff = ctx->createCell(ctx->id(name), id_SLICE_FFX);
        for (auto p : {id_D, id_CK, id_CE, id_SR})
            ff->addInput(p);
        ff->addOutput(id_Q);
        ff->attrs[id_X_ORIG_TYPE] = Property("FDRE");
        ff->connectPort(id_CK, clk);
        ff->connectPort(id_D, d);
        ff->connectPort(id_Q, ctx->createNet(ctx->id(name + "_q")));
        return ff;
    }

    Context *ctx = nullptr;
    XilinxImpl *xil = nullptr;
};

TEST_F(XilinxPlacerHeapRegionPerfTest, adjacent_regions_keep_control_set_candidates_inside_region)
{
    std::vector<std::pair<int, int>> tiles;
    std::set<std::pair<int, int>> seen;
    for (BelId bel : ctx->getBels()) {
        if (ctx->getBelType(bel) == id_SLICE_FFX) {
            Loc l = ctx->getBelLocation(bel);
            if (seen.emplace(l.x, l.y).second) {
                tiles.emplace_back(l.x, l.y);
                if (tiles.size() == 3)
                    break;
            }
        }
    }
    ASSERT_EQ(tiles.size(), 3U);

    IdString reg_a = ctx->id("reg_a");
    IdString reg_b = ctx->id("reg_b");
    ctx->createRectangularRegion(reg_a, 0, 0, -1, -1);
    ctx->createRectangularRegion(reg_b, 0, 0, -1, -1);
    for (BelId bel : ctx->getBels()) {
        if (ctx->getBelType(bel) != id_SLICE_FFX)
            continue;
        Loc l = ctx->getBelLocation(bel);
        if (l.x == tiles[0].first && l.y == tiles[0].second)
            ctx->addBelToRegion(reg_a, bel);
        else if ((l.x == tiles[1].first && l.y == tiles[1].second) ||
                 (l.x == tiles[2].first && l.y == tiles[2].second))
            ctx->addBelToRegion(reg_b, bel);
    }

    NetInfo *clk = ctx->createNet(ctx->id("shared_clk"));
    NetInfo *raw_src = ctx->createNet(ctx->id("raw_src"));
    CellInfo *src_drv = make_ff("src_drv", clk, raw_src);
    NetInfo *src = src_drv->getPort(id_Q);
    BelId drv_bel = ctx->getBelByLocation(Loc(tiles[0].first, tiles[0].second, BEL_FF));
    ASSERT_NE(drv_bel, BelId());
    // Lock src_drv outside the test regions so all test FFs have real connectivity and enter HeAP legalisation.
    BelId drv_outside = BelId();
    for (BelId bel : ctx->getBels()) {
        if (ctx->getBelType(bel) != id_SLICE_FFX)
            continue;
        Loc l = ctx->getBelLocation(bel);
        bool in_test = false;
        for (int i = 0; i < 3; i++)
            if (l.x == tiles[i].first && l.y == tiles[i].second)
                in_test = true;
        if (!in_test) {
            drv_outside = bel;
            break;
        }
    }
    ASSERT_NE(drv_outside, BelId());

    std::vector<CellInfo *> ffs_a, ffs_b;
    for (int i = 0; i < 4; i++) {
        CellInfo *ff = make_ff("a_" + std::to_string(i), clk, src);
        ctx->constrainCellToRegion(ff->name, reg_a);
        ffs_a.push_back(ff);
    }
    for (int i = 0; i < 16; i++) {
        CellInfo *ff = make_ff("b_" + std::to_string(i), clk, src);
        ctx->constrainCellToRegion(ff->name, reg_b);
        ffs_b.push_back(ff);
    }

    ctx->assignArchInfo();
    xil->assign_cell_tags();
    xil->cell_tags_set = true;
    ctx->bindBel(drv_outside, src_drv, STRENGTH_LOCKED);

    PlacerHeapCfg cfg(ctx);
    cfg.timing_driven = false;
    cfg.ff_bel_bucket = ctx->getBelBucketForCellType(id_SLICE_FFX);
    std::vector<int> z_all;
    for (BelId bel : ctx->getBels()) {
        if (ctx->getBelType(bel) == id_SLICE_FFX) {
            Loc l = ctx->getBelLocation(bel);
            if (l.x == tiles[0].first && l.y == tiles[0].second)
                z_all.push_back(l.z);
        }
    }
    std::sort(z_all.begin(), z_all.end());
    cfg.ff_control_set_groups = {z_all};
    cfg.ctrl_set_max_radius = {18, 12, 6, 3};
    cfg.get_cell_control_set = [](Context *, const CellInfo *) { return 0; };
    ASSERT_TRUE(placer_heap(ctx, cfg));

    for (CellInfo *ff : ffs_a) {
        ASSERT_NE(ff->bel, BelId());
        EXPECT_TRUE(ff->testRegion(ff->bel));
    }
    for (CellInfo *ff : ffs_b) {
        ASSERT_NE(ff->bel, BelId());
        EXPECT_TRUE(ff->testRegion(ff->bel));
    }
}

TEST_F(XilinxPlacerHeapRegionPerfTest, sparse_two_tile_region_places_reliably_under_tight_attempt_budget)
{
    std::pair<int, int> first_xy{-1, -1}, far_xy{-1, -1};
    for (BelId bel : ctx->getBels()) {
        if (ctx->getBelType(bel) != id_SLICE_FFX)
            continue;
        Loc l = ctx->getBelLocation(bel);
        if (first_xy.first == -1) {
            first_xy = {l.x, l.y};
        } else if (std::abs(l.x - first_xy.first) >= 30 && std::abs(l.y - first_xy.second) >= 30) {
            far_xy = {l.x, l.y};
            break;
        }
    }
    ASSERT_NE(far_xy.first, -1);

    IdString sparse_reg = ctx->id("sparse_reg");
    ctx->createRectangularRegion(sparse_reg, 0, 0, -1, -1);
    for (BelId bel : ctx->getBels()) {
        if (ctx->getBelType(bel) != id_SLICE_FFX)
            continue;
        Loc l = ctx->getBelLocation(bel);
        if ((l.x == first_xy.first && l.y == first_xy.second) || (l.x == far_xy.first && l.y == far_xy.second))
            ctx->addBelToRegion(sparse_reg, bel);
    }

    NetInfo *clk = ctx->createNet(ctx->id("sp_clk"));
    NetInfo *raw_src = ctx->createNet(ctx->id("sp_raw_src"));
    CellInfo *src_drv = make_ff("sp_drv", clk, raw_src);
    NetInfo *src = src_drv->getPort(id_Q);
    BelId drv_outside = BelId();
    for (BelId bel : ctx->getBels()) {
        if (ctx->getBelType(bel) != id_SLICE_FFX)
            continue;
        Loc l = ctx->getBelLocation(bel);
        if (!(l.x == first_xy.first && l.y == first_xy.second) && !(l.x == far_xy.first && l.y == far_xy.second)) {
            drv_outside = bel;
            break;
        }
    }
    ASSERT_NE(drv_outside, BelId());

    std::vector<CellInfo *> cells;
    for (int i = 0; i < 6; i++) {
        CellInfo *ff = make_ff("sp_" + std::to_string(i), clk, src);
        ctx->constrainCellToRegion(ff->name, sparse_reg);
        cells.push_back(ff);
    }

    ctx->assignArchInfo();
    xil->assign_cell_tags();
    xil->cell_tags_set = true;
    ctx->bindBel(drv_outside, src_drv, STRENGTH_LOCKED);

    PlacerHeapCfg cfg(ctx);
    cfg.timing_driven = false;
    cfg.disableCtrlSet = true;
    cfg.cell_placement_timeout = 500;
    ASSERT_TRUE(placer_heap(ctx, cfg));

    for (CellInfo *ff : cells) {
        ASSERT_NE(ff->bel, BelId());
        EXPECT_TRUE(ff->testRegion(ff->bel));
    }
}
