// schematic FindWiredPieces and CountCrossings (M8b2-T3): the join cases of the plan's T2.4 (K1 points, K2
// junctions) one by one, as the spike's script counts them. Points in mm on a made-up page.

#include "perfboard/schematic/ReadabilityWires.hpp"

#include "SchematicTestSupport.hpp"

#include <gtest/gtest.h>
#include <map>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::P;

PointNm Mm(const std::int64_t xMm, const std::int64_t yMm)
{
    constexpr std::int64_t k_mmNm = 1'000'000;
    return {xMm * k_mmNm, yMm * k_mmNm};
}

using Pins = std::map<PinRef, std::vector<PointNm>>;

TEST(ReadabilityWiresTest, APinOnAJunctionInAWiresMiddleJoinsIt)
{
    // A at the wire's end (0, 0), B at (10, 0) on its middle where a junction sits: one piece of 2 pins, 20
    // mm.
    const std::vector<ScoredWire> wires{{Mm(0, 0), Mm(20, 0)}};
    const Pins pins{{P("A", "1"), {Mm(0, 0)}}, {P("B", "1"), {Mm(10, 0)}}};
    const std::vector<WiredPiece> pieces = FindWiredPieces(wires, {Mm(10, 0)}, pins);
    ASSERT_EQ(pieces.size(), 1U);
    EXPECT_EQ(pieces[0].pins.size(), 2U);
    EXPECT_EQ(pieces[0].wireNm, 20'000'000);
}

TEST(ReadabilityWiresTest, APinOnAWiresMiddleWithNoJunctionDoesNotJoin)
{
    // The same with no junction: B touches nothing at a wire's end, so the piece holds A alone.
    const std::vector<ScoredWire> wires{{Mm(0, 0), Mm(20, 0)}};
    const Pins pins{{P("A", "1"), {Mm(0, 0)}}, {P("B", "1"), {Mm(10, 0)}}};
    const std::vector<WiredPiece> pieces = FindWiredPieces(wires, {}, pins);
    ASSERT_EQ(pieces.size(), 1U);
    EXPECT_EQ(pieces[0].pins.size(), 1U);
}

TEST(ReadabilityWiresTest, ATeeWithAJunctionIsOnePieceAndWithoutItTwo)
{
    // (0, 0)-(20, 0) and (10, 0)-(10, 10); A at (0, 0), B at (10, 10). With a junction at (10, 0): one piece,
    // 20 + 10 = 30 mm of wire. Without: the stem's end on the bar's middle joins nothing, two pieces.
    const std::vector<ScoredWire> wires{{Mm(0, 0), Mm(20, 0)}, {Mm(10, 0), Mm(10, 10)}};
    const Pins pins{{P("A", "1"), {Mm(0, 0)}}, {P("B", "1"), {Mm(10, 10)}}};
    const std::vector<WiredPiece> joined = FindWiredPieces(wires, {Mm(10, 0)}, pins);
    ASSERT_EQ(joined.size(), 1U);
    EXPECT_EQ(joined[0].pins.size(), 2U);
    EXPECT_EQ(joined[0].wireNm, 30'000'000);
    EXPECT_EQ(FindWiredPieces(wires, {}, pins).size(), 2U);
}

TEST(ReadabilityWiresTest, ThreeWireEndsAtOnePointJoinWithNoBend)
{
    // Three wires end at (10, 0): one piece; that point has three ends, so it is no bend, and the far ends
    // have one each: 0 bends.
    const std::vector<ScoredWire> wires{
        {Mm(0, 0), Mm(10, 0)}, {Mm(10, 0), Mm(20, 0)}, {Mm(10, 0), Mm(10, 10)}};
    const Pins pins{{P("A", "1"), {Mm(0, 0)}}, {P("B", "1"), {Mm(20, 0)}}, {P("C", "1"), {Mm(10, 10)}}};
    const std::vector<WiredPiece> pieces = FindWiredPieces(wires, {}, pins);
    ASSERT_EQ(pieces.size(), 1U);
    EXPECT_EQ(pieces[0].pins.size(), 3U);
    EXPECT_EQ(pieces[0].bends, 0);
}

TEST(ReadabilityWiresTest, AZeroLengthWireJoinsByItsEndAndCrossesNothing)
{
    // A wire of length 0 at (5, 5) and one from (5, 5) to (15, 5); pins at both ends: one piece, 10 mm; the
    // point wire crosses nothing.
    const std::vector<ScoredWire> wires{{Mm(5, 5), Mm(5, 5)}, {Mm(5, 5), Mm(15, 5)}};
    const Pins pins{{P("A", "1"), {Mm(5, 5)}}, {P("B", "1"), {Mm(15, 5)}}};
    const std::vector<WiredPiece> pieces = FindWiredPieces(wires, {}, pins);
    ASSERT_EQ(pieces.size(), 1U);
    EXPECT_EQ(pieces[0].pins.size(), 2U);
    EXPECT_EQ(pieces[0].wireNm, 10'000'000);
    EXPECT_EQ(CountCrossings(wires, {}).free, 0);
}

TEST(ReadabilityWiresTest, ACrossingAtAPinPointStillCountsAndThePinJoinsNothing)
{
    // Two wires cross at (10, 0), where a pin sits and no wire ends and no junction is: one crossing, and the
    // pin is on no piece.
    const std::vector<ScoredWire> wires{{Mm(0, 0), Mm(20, 0)}, {Mm(10, -10), Mm(10, 10)}};
    EXPECT_EQ(CountCrossings(wires, {}).free, 1);
    EXPECT_TRUE(FindWiredPieces(wires, {}, {{P("A", "1"), {Mm(10, 0)}}}).empty());
}

} // namespace
