// schematic WireTree (M8b2-T5): KiCad's count of exits (K4, read in eeschema/junction_helpers.cpp at our
// pin), the form its clean-up leaves alone (K7) and pruning, case by case. Points are G(column, row) of the
// area.

#include "perfboard/schematic/WireTree.hpp"

#include "RouterTestSupport.hpp"

#include <gtest/gtest.h>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::G;
using test_support::W;

using Wires = std::vector<WireNm>;
using Points = std::vector<PointNm>;

// What else is at the point besides wires and pins.
struct Marks
{
    Points labels;
    Points junctions;
};

// KiCad's count at G(5, 5).
std::int32_t Exits(const Wires& wires, const std::vector<ExitPin>& pins = {}, const Marks& marks = {})
{
    return CountExits(ExitItems{wires, pins, marks.labels, marks.junctions}, G(5, 5));
}

// ---- CountExits ----

TEST(WireTreeTest, ABendHasTwoExitsAndATeeThree)
{
    EXPECT_EQ(Exits({W(G(5, 5), G(1, 5)), W(G(5, 5), G(5, 1))}), 2);
    EXPECT_EQ(Exits({W(G(5, 5), G(1, 5)), W(G(5, 5), G(9, 5)), W(G(5, 5), G(5, 9))}), 3);
}

TEST(WireTreeTest, AStraightCrossingHasNoExitUnlessALabelBreaksIt)
{
    // K5: nothing ends at G(5, 5), so the two wires passing through count nothing. A label there "breaks" the
    // point (junction_helpers.cpp:268-277): each wire then counts its two ways, 4.
    const Wires crossing{W(G(1, 5), G(9, 5)), W(G(5, 1), G(5, 9))};
    EXPECT_EQ(Exits(crossing), 0);
    EXPECT_EQ(Exits(crossing, {}, {.labels = {G(5, 5)}, .junctions = {}}), 4);
}

TEST(WireTreeTest, AWirePassingALabelHasTwoExits)
{
    EXPECT_EQ(Exits({W(G(1, 5), G(9, 5))}, {}, {.labels = {G(5, 5)}, .junctions = {}}), 2);
}

TEST(WireTreeTest, TwoWiresEndToEndInALineAreMergedFirst)
{
    // Merged into one wire passing through, nothing ends: 0. With a junction dot there KiCad does not merge:
    // two ends, 2. With a pin there: the merged wire's two ways and the pin, 3 (K6: a pin on a wire's
    // middle).
    const Wires inLine{W(G(1, 5), G(5, 5)), W(G(5, 5), G(9, 5))};
    EXPECT_EQ(Exits(inLine), 0);
    EXPECT_EQ(Exits(inLine, {}, {.labels = {}, .junctions = {G(5, 5)}}), 2);
    EXPECT_EQ(Exits(inLine, {{"U1", G(5, 5)}}), 3);
}

TEST(WireTreeTest, AWireEndOnAnotherWiresMiddleHasThreeExits)
{
    // K6: the wire along row 5 passes, the other ends on it: 2 + 1.
    EXPECT_EQ(Exits({W(G(1, 5), G(9, 5)), W(G(5, 5), G(5, 9))}), 3);
}

TEST(WireTreeTest, ThreeWireEndsAreNotMergedAway)
{
    // Ends leaving left, right and down: 3 different ways already, so KiCad keeps them apart (:101-118): 3.
    EXPECT_EQ(Exits({W(G(5, 5), G(1, 5)), W(G(5, 5), G(9, 5)), W(G(5, 5), G(5, 9))}), 3);
}

TEST(WireTreeTest, EverySymbolsPinCountsOnceAPowerSymbolAndAFlagToo)
{
    // A stub's end: the wire 1, the part's pin 1 (2); with a power symbol there too 3; with a PWR_FLAG as
    // well 4 (rule 15: CountExits counts power symbols' and flags' pins). Two pins of one symbol at the point
    // count once (sch_symbol.cpp:4659-4680, doIsConnected answers once per symbol).
    const Wires stub{W(G(5, 5), G(5, 9))};
    EXPECT_EQ(Exits(stub, {{"U1", G(5, 5)}}), 2);
    EXPECT_EQ(Exits(stub, {{"U1", G(5, 5)}, {"#PWR1", G(5, 5)}}), 3);
    EXPECT_EQ(Exits(stub, {{"U1", G(5, 5)}, {"#PWR1", G(5, 5)}, {"#FLG1", G(5, 5)}}), 4);
    EXPECT_EQ(Exits(stub, {{"U1", G(5, 5)}, {"U1", G(5, 5)}}), 2);
}

TEST(WireTreeTest, NothingThereHasNoExit)
{
    EXPECT_EQ(Exits({W(G(1, 1), G(9, 1))}), 0);
    EXPECT_EQ(Exits({}, {{"U1", G(5, 5)}}), 1);
}

// ---- CanonicalWires ----

TEST(WireTreeTest, CollinearAndOverlappingWiresAreMerged)
{
    const NetWires touching = CanonicalWires({W(G(1, 5), G(3, 5)), W(G(3, 5), G(6, 5))}, {});
    EXPECT_EQ(touching.wires, (Wires{W(G(1, 5), G(6, 5))}));
    EXPECT_TRUE(touching.junctions.empty());
    const NetWires overlapping = CanonicalWires({W(G(6, 5), G(1, 5)), W(G(3, 5), G(8, 5))}, {});
    EXPECT_EQ(overlapping.wires, (Wires{W(G(1, 5), G(8, 5))}));
}

TEST(WireTreeTest, AWireIsCutWhereAnotherEndsOnItsMiddleWithAJunction)
{
    const NetWires tee = CanonicalWires({W(G(1, 5), G(9, 5)), W(G(5, 5), G(5, 9))}, {});
    EXPECT_EQ(tee.wires, (Wires{W(G(1, 5), G(5, 5)), W(G(5, 5), G(9, 5)), W(G(5, 5), G(5, 9))}));
    EXPECT_EQ(tee.junctions, (Points{G(5, 5)}));
}

TEST(WireTreeTest, ABendHasNoJunction)
{
    const NetWires bend = CanonicalWires({W(G(1, 5), G(5, 5)), W(G(5, 5), G(5, 9))}, {});
    EXPECT_EQ(bend.wires, (Wires{W(G(1, 5), G(5, 5)), W(G(5, 5), G(5, 9))}));
    EXPECT_TRUE(bend.junctions.empty());
}

TEST(WireTreeTest, APinOnAWiresMiddleCutsItWithAJunction)
{
    const NetWires onPin = CanonicalWires({W(G(1, 5), G(9, 5))}, {{"U1", G(5, 5)}});
    EXPECT_EQ(onPin.wires, (Wires{W(G(1, 5), G(5, 5)), W(G(5, 5), G(9, 5))}));
    EXPECT_EQ(onPin.junctions, (Points{G(5, 5)}));
}

TEST(WireTreeTest, AFlaggedStubAsA13DrawsIt)
{
    // A13: the part's pin at G(5, 1), its stub 3 steps down, the PWR_FLAG's pin at G(5, 3) on the stub, the
    // power symbol on the free end G(5, 4). At the flag: 2 ways and its pin, 3: cut, one junction. At the
    // symbol: 1 way and its pin, 2: none. At the part's pin: 2: none.
    const NetWires flagged =
        CanonicalWires({W(G(5, 1), G(5, 4))}, {{"U1", G(5, 1)}, {"#FLG1", G(5, 3)}, {"#PWR1", G(5, 4)}});
    EXPECT_EQ(flagged.wires, (Wires{W(G(5, 1), G(5, 3)), W(G(5, 3), G(5, 4))}));
    EXPECT_EQ(flagged.junctions, (Points{G(5, 3)}));
    // Part 1's way, the flag and the power symbol both on the stub's end: 1 way and 2 pins, 3 exits, so KiCad
    // wants a junction there (why A13 moves the flag).
    const NetWires partOne =
        CanonicalWires({W(G(5, 1), G(5, 3))}, {{"U1", G(5, 1)}, {"#FLG1", G(5, 3)}, {"#PWR1", G(5, 3)}});
    EXPECT_EQ(partOne.junctions, (Points{G(5, 3)}));
}

TEST(WireTreeTest, TwoStackedPinsOfOneSymbolNeedNoJunction)
{
    EXPECT_TRUE(CanonicalWires({W(G(5, 1), G(5, 3))}, {{"U1", G(5, 1)}, {"U1", G(5, 1)}}).junctions.empty());
}

TEST(WireTreeTest, TheFormIsInTheDrawingsOrder)
{
    // Wires by their upper-left end (y, then x), then the other end; junctions by y then x.
    const NetWires form = CanonicalWires(
        {W(G(9, 9), G(9, 2)), W(G(1, 2), G(9, 2)), W(G(9, 9), G(1, 9)), W(G(5, 2), G(5, 9))}, {});
    EXPECT_EQ(form.wires, (Wires{W(G(1, 2), G(5, 2)), W(G(5, 2), G(9, 2)), W(G(5, 2), G(5, 9)),
                                 W(G(9, 2), G(9, 9)), W(G(1, 9), G(5, 9)), W(G(5, 9), G(9, 9))}));
    EXPECT_EQ(form.junctions, (Points{G(5, 2), G(5, 9)}));
}

// ---- PruneWires ----

TEST(WireTreeTest, ADanglingBranchIsPrunedBackToItsTee)
{
    const Wires pruned = PruneWires({W(G(1, 5), G(9, 5)), W(G(5, 5), G(5, 9))}, {G(1, 5), G(9, 5)});
    EXPECT_EQ(pruned, (Wires{W(G(1, 5), G(9, 5))}));
    EXPECT_TRUE(CanonicalWires(pruned, {{"U1", G(1, 5)}, {"U2", G(9, 5)}}).junctions.empty());
}

TEST(WireTreeTest, AWireEndIsPrunedBackToALabelOrAPin)
{
    EXPECT_EQ(PruneWires({W(G(1, 5), G(9, 5))}, {G(1, 5), G(4, 5)}), (Wires{W(G(1, 5), G(4, 5))}));
    EXPECT_TRUE(PruneWires({W(G(1, 5), G(9, 5)), W(G(9, 5), G(9, 1))}, {}).empty());
}

TEST(WireTreeTest, PruningKeepsALoopAndIsTheSameInAnyOrder)
{
    // A ring joins its own points to each other: nothing on it is a free end. A tail on it goes.
    const Wires ring{W(G(1, 1), G(5, 1)), W(G(5, 1), G(5, 5)), W(G(5, 5), G(1, 5)), W(G(1, 5), G(1, 1)),
                     W(G(5, 5), G(8, 5))};
    const Wires expected{W(G(1, 1), G(5, 1)), W(G(1, 1), G(1, 5)), W(G(5, 1), G(5, 5)), W(G(1, 5), G(5, 5))};
    EXPECT_EQ(PruneWires(ring, {}), expected);
    const Wires reversed(ring.rbegin(), ring.rend());
    EXPECT_EQ(PruneWires(reversed, {}), expected);
}

} // namespace
