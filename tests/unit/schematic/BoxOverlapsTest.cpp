// schematic FindBoxOverlaps (M8b2-T3, H1 by T2.5 rule 5): the 0.254 mm sliver, a symbol and its own fields,
// an item on its own symbol's pin, and a field of one symbol over another item.

#include "perfboard/schematic/BoxOverlaps.hpp"

#include <gtest/gtest.h>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types

OverlapBox Box(const char* name, const char* owner, const std::int64_t x0, const std::int64_t y0,
               const std::int64_t x1, const std::int64_t y1)
{
    return OverlapBox{name, owner, {{x0, y0}, {x1, y1}}, std::nullopt, {}};
}

TEST(BoxOverlapsTest, TheSliverOfTwoGlobalLabelsDoesNotCount)
{
    // Two global labels on pins 2.54 mm apart, each 2.6996 mm high (KiCad's box): they share 0.1596 mm.
    const std::vector<OverlapBox> sliver{Box("a", "a", 0, -1'349'800, 5'000'000, 1'349'800),
                                         Box("b", "b", 0, 1'190'200, 5'000'000, 3'889'800)};
    EXPECT_TRUE(FindBoxOverlaps(sliver).empty());
    // 0.255 mm deep both ways counts; exactly 0.254 does not.
    EXPECT_EQ(FindBoxOverlaps({Box("a", "a", 0, 0, 1'000'000, 1'000'000),
                               Box("b", "b", 745'000, 745'000, 2'000'000, 2'000'000)})
                  .size(),
              1U);
    EXPECT_TRUE(FindBoxOverlaps({Box("a", "a", 0, 0, 1'000'000, 1'000'000),
                                 Box("b", "b", 746'000, 746'000, 2'000'000, 2'000'000)})
                    .empty());
}

TEST(BoxOverlapsTest, ASymbolAndItsOwnFieldsNeverCountButAnotherSymbolsFieldDoes)
{
    const std::vector<OverlapBox> boxes{
        Box("symbol U1", "U1", 0, 0, 10'000'000, 10'000'000),
        Box("field U1 Value", "U1", 2'000'000, 2'000'000, 8'000'000, 4'000'000),
        Box("field U2 Value", "U2", 2'000'000, 2'000'000, 8'000'000, 4'000'000)};
    const std::vector<OverlapPair> pairs = FindBoxOverlaps(boxes);
    ASSERT_EQ(pairs.size(), 2U); // U2's field against U1's body and against U1's field; U1 with itself never
    EXPECT_EQ(pairs[0], (OverlapPair{"symbol U1", "field U2 Value"}));
    EXPECT_EQ(pairs[1], (OverlapPair{"field U1 Value", "field U2 Value"}));
}

TEST(BoxOverlapsTest, ALabelOnItsOwnSymbolsPinDoesNotCount)
{
    OverlapBox symbol = Box("symbol R1", "R1", 0, 0, 2'000'000, 10'000'000);
    symbol.pinEndsNm = {{1'000'000, 0}};
    OverlapBox label = Box("label A", "label1", 500'000, -2'000'000, 3'000'000, 600'000);
    label.pointNm = PointNm{1'000'000, 0};
    EXPECT_TRUE(FindBoxOverlaps({symbol, label}).empty());
    label.pointNm = PointNm{1'270'000, 0}; // not on its pin: it counts
    EXPECT_EQ(FindBoxOverlaps({symbol, label}).size(), 1U);
}

} // namespace
