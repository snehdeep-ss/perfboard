// The wiring's put-back and its counts on hand-made pages (M8b2-T6a-2; the lead's rules: T2.9b W6 and A7 of
// docs/plan/milestones/M8b2-readable-drawing.md): W6 puts back the nets a check names, and only those; the
// split nets with no name are named; B577's shared room points are counted. Split from
// TidyWiringLabelsTest.cpp by meaning (B901 item 3); the tests are as they were there.
// Points are G(column, row) of the page's area.

#include "RouterTestSupport.hpp"
#include "perfboard/schematic/TidyWiring.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using namespace perfboard::schematic::tidy_detail; // NOLINT(google-build-using-namespace): the same
using test_support::G;

// A page of two wired nets, each with its labelled form kept for W6.
WiredPage TwoWiredNets()
{
    const auto item = [](const DrawnKind kind, const std::string& net, const PointNm at) {
        DrawnItem one;
        one.kind = kind;
        one.sheet = "s";
        one.text = net;
        one.aNm = at;
        one.bNm = kind == DrawnKind::k_Wire ? Step(at, Direction::k_Right, 4 * k_gridNm) : PointNm{};
        return one;
    };
    WiredPage page;
    page.items = {item(DrawnKind::k_Wire, "A", G(10, 10)), item(DrawnKind::k_Wire, "B", G(10, 20)),
                  item(DrawnKind::k_Symbol, "", G(30, 30))};
    page.labelledForms["A"] = {item(DrawnKind::k_LocalLabel, "A", G(10, 10))};
    page.labelledForms["B"] = {item(DrawnKind::k_LocalLabel, "B", G(10, 20))};
    page.joinsOf = {{"A", 1}, {"B", 1}};
    page.labelledPiecesOf = {{"A", 2}, {"B", 2}};
    page.piecesOf = {{"A", 1}, {"B", 1}};
    return page;
}

TEST(TidyWiringPutBackTest, AFaultInOneNetPutsBackThatNetOnly)
{
    // W6: the check names A while A's wire is there. A goes back to its labelled form; B stays wired, and the
    // check runs again (it then finds nothing).
    WiredPage page = TwoWiredNets();
    std::int32_t runs = 0;
    PutBackFaultyNets(page, [&runs](const std::vector<DrawnItem>& items) {
        ++runs;
        const bool isAWired = std::ranges::any_of(
            items, [](const DrawnItem& one) { return one.kind == DrawnKind::k_Wire && one.text == "A"; });
        return isAWired ? std::vector<WiringFinding>{{"touches_other_net", "A on X", {"A", "X"}}}
                        : std::vector<WiringFinding>{};
    });
    EXPECT_EQ(runs, 2);
    EXPECT_EQ(page.note.netsPutBack, std::vector<std::string>{"A"});
    EXPECT_EQ(page.note.netsWired, 1);
    EXPECT_EQ(page.note.joins, 1);
    EXPECT_EQ(page.note.labelsAfter, 1);
    const std::vector<DrawnItem>& b = page.items;
    EXPECT_TRUE(std::ranges::any_of(
        b, [](const DrawnItem& one) { return one.kind == DrawnKind::k_Wire && one.text == "B"; }));
    EXPECT_TRUE(std::ranges::any_of(
        b, [](const DrawnItem& one) { return one.kind == DrawnKind::k_LocalLabel && one.text == "A"; }));
    EXPECT_FALSE(std::ranges::any_of(
        b, [](const DrawnItem& one) { return one.kind == DrawnKind::k_Wire && one.text == "A"; }));
}

TEST(TidyWiringPutBackTest, AFindingOfNoWiredNetPutsNothingBackAndTheSplitNetsWithNoNameAreNamed)
{
    // A finding that names only nets the wiring did not change is A18's (the caller's INTERNAL), not W6's.
    // The note names the nets with no name drawn in 2 or more pieces (A15 point 5).
    WiredPage page = TwoWiredNets();
    page.piecesOf.emplace("N$1", 2);
    page.piecesOf.emplace("N$2", 1);
    PutBackFaultyNets(page, [](const std::vector<DrawnItem>&) {
        return std::vector<WiringFinding>{{"box_overlap", "two fields", {}}};
    });
    EXPECT_TRUE(page.note.netsPutBack.empty());
    EXPECT_EQ(page.note.netsWired, 2);
    EXPECT_EQ(page.note.unnamedNetsSplit, std::vector<std::string>{"N$1"});
}

TEST(TidyWiringPutBackTest, SharedRoomPointsAreCounted)
{
    // B577's count: a point in the rooms of two pieces of one net, and one in two nets' rooms: 2. A7 keeps
    // every real page at 0 (DesignScoreTest holds it on every reference design).
    NetPiece first;
    first.roomPoints = {G(1, 1), G(2, 1), G(3, 1)};
    NetPiece second;
    second.roomPoints = {G(3, 1), G(4, 1)};
    NetPiece other;
    other.roomPoints = {G(1, 1), G(9, 9)};
    NetToRoute a;
    a.pieces = {first, second};
    NetToRoute b;
    b.pieces = {other};
    EXPECT_EQ(CountSharedRoomPoints({a, b}), 2);
    EXPECT_EQ(CountSharedRoomPoints({a}), 1);
    EXPECT_EQ(CountSharedRoomPoints({b}), 0);
}

} // namespace
