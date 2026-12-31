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

#include <memory>
#include <vector>
#include "command.h"
#include "gtest/gtest.h"
#include "nextpnr.h"
#include "placer_heap.h"
#include "uarch/xilinx/xilinx.h"
#define HIMBAECHEL_CONSTIDS "uarch/xilinx/constids.inc"
#include "himbaechel_constids.h"

USING_NEXTPNR_NAMESPACE

class XilinxPlacerHeapRegionTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        init_share_dirname();
        chipArgs.device = "xc7a50tcsg324-1";
        ctx = new Context(chipArgs);
        ctx->uarch->init(ctx);
        ctx->late_init();
        for (auto bel : ctx->getBels()) {
            if (ctx->getBelType(bel) == id_SLICE_LUTX) {
                sample_bels.push_back(bel);
                if (sample_bels.size() == 6)
                    break;
            }
        }
        ASSERT_EQ(sample_bels.size(), 6U);
    }

    void TearDown() override { delete ctx; }

    IdString make_region(const char *name, const std::vector<BelId> &bels)
    {
        IdString rname = ctx->id(name);
        ctx->createRectangularRegion(rname, 0, 0, -1, -1);
        for (BelId b : bels)
            ctx->addBelToRegion(rname, b);
        return rname;
    }

    void add_cell(const char *name, IdString rname)
    {
        IdString cname = ctx->id(name);
        ctx->createCell(cname, id_SLICE_LUTX);
        ctx->constrainCellToRegion(cname, rname);
    }

    ArchArgs chipArgs;
    Context *ctx = nullptr;
    std::vector<BelId> sample_bels;
};

TEST_F(XilinxPlacerHeapRegionTest, disjoint_active_regions_report_no_overlap)
{
    IdString ra = make_region("reg_a", {sample_bels[0], sample_bels[1]});
    IdString rb = make_region("reg_b", {sample_bels[2], sample_bels[3]});
    add_cell("cell_a", ra);
    add_cell("cell_b", rb);

    EXPECT_TRUE(find_overlapping_regions(ctx).empty());
}

TEST_F(XilinxPlacerHeapRegionTest, overlapping_and_contained_active_regions_report_exact_counts)
{
    IdString outer = make_region("compute_region", {sample_bels[0], sample_bels[1], sample_bels[2], sample_bels[3]});
    IdString inner = make_region("csr_region", {sample_bels[1], sample_bels[2]});
    add_cell("c0", outer);
    add_cell("c1", outer);
    add_cell("c2", inner);

    auto overlaps = find_overlapping_regions(ctx);
    ASSERT_EQ(overlaps.size(), 1U);
    EXPECT_EQ(overlaps[0].region_a, outer);
    EXPECT_EQ(overlaps[0].region_b, inner);
    EXPECT_EQ(overlaps[0].shared_bels, 2);
    EXPECT_EQ(overlaps[0].total_bels_a, 4);
    EXPECT_EQ(overlaps[0].total_bels_b, 2);
    EXPECT_EQ(overlaps[0].cells_a, 2);
    EXPECT_EQ(overlaps[0].cells_b, 1);
}

TEST_F(XilinxPlacerHeapRegionTest, empty_overlapping_region_is_ignored)
{
    IdString ra = make_region("reg_a", {sample_bels[0], sample_bels[1]});
    make_region("reg_empty", {sample_bels[0], sample_bels[1]});
    add_cell("cell_a", ra);

    EXPECT_TRUE(find_overlapping_regions(ctx).empty());
}

TEST_F(XilinxPlacerHeapRegionTest, three_mutually_overlapping_regions_report_all_pairs_sorted)
{
    IdString ra = make_region("reg_a", {sample_bels[0], sample_bels[1], sample_bels[2]});
    IdString rb = make_region("reg_b", {sample_bels[1], sample_bels[2], sample_bels[3]});
    IdString rc = make_region("reg_c", {sample_bels[2], sample_bels[3], sample_bels[4]});
    add_cell("cell_a", ra);
    add_cell("cell_b", rb);
    add_cell("cell_c", rc);

    auto overlaps = find_overlapping_regions(ctx);
    ASSERT_EQ(overlaps.size(), 3U);

    EXPECT_EQ(overlaps[0].region_a, ra);
    EXPECT_EQ(overlaps[0].region_b, rb);
    EXPECT_EQ(overlaps[0].shared_bels, 2);

    EXPECT_EQ(overlaps[1].region_a, ra);
    EXPECT_EQ(overlaps[1].region_b, rc);
    EXPECT_EQ(overlaps[1].shared_bels, 1);

    EXPECT_EQ(overlaps[2].region_a, rb);
    EXPECT_EQ(overlaps[2].region_b, rc);
    EXPECT_EQ(overlaps[2].shared_bels, 2);
}

TEST_F(XilinxPlacerHeapRegionTest, pseudo_cells_only_region_is_ignored)
{
    IdString ra = make_region("reg_a", {sample_bels[0], sample_bels[1]});
    IdString rp = make_region("reg_pseudo", {sample_bels[0], sample_bels[1]});
    add_cell("cell_a", ra);
    add_cell("cell_pseudo", rp);
    ctx->cells.at(ctx->id("cell_pseudo"))->pseudo_cell = std::make_unique<RegionPlug>(Loc(0, 0, 0));

    EXPECT_TRUE(find_overlapping_regions(ctx).empty());
}

TEST_F(XilinxPlacerHeapRegionTest, max_pairs_caps_reported_overlaps_and_sets_truncated)
{
    IdString ra = make_region("reg_a", {sample_bels[0], sample_bels[1], sample_bels[2]});
    IdString rb = make_region("reg_b", {sample_bels[1], sample_bels[2], sample_bels[3]});
    IdString rc = make_region("reg_c", {sample_bels[2], sample_bels[3], sample_bels[4]});
    add_cell("cell_a", ra);
    add_cell("cell_b", rb);
    add_cell("cell_c", rc);

    bool truncated = false;
    auto overlaps = find_overlapping_regions(ctx, 2, &truncated);
    ASSERT_EQ(overlaps.size(), 2U);
    EXPECT_TRUE(truncated);
    for (const auto &ov : overlaps) {
        if (ov.region_a == ra && ov.region_b == rb)
            EXPECT_EQ(ov.shared_bels, 2);
        else if (ov.region_a == ra && ov.region_b == rc)
            EXPECT_EQ(ov.shared_bels, 1);
        else if (ov.region_a == rb && ov.region_b == rc)
            EXPECT_EQ(ov.shared_bels, 2);
        else
            ADD_FAILURE() << "Unexpected overlap pair: " << ov.region_a.str(ctx) << ", " << ov.region_b.str(ctx);
    }
}
