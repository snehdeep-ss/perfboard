// solvers FixedParts (D1-T6): every reason a part stays where it is, the job's flags and list, and an edge
// rule that makes a connector movable.

#include "perfboard/solvers/FixedParts.hpp"

#include "HandBoards.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard;
using model::PartIndex;
using solvers::FixedParts;
using solvers::FixReason;
using solvers::PlacementJob;
using solvers::test::AddTwoPadPart;
using solvers::test::Mm;
using solvers::test::MmBox;
using solvers::test::Part;

// One part for each reason, at x 5, 10, 15, ... mm along y 10 on a 100 x 20 mm board.
model::Board ReasonBoard()
{
    const std::vector<std::string> refdes{"R1",   "U1",   "LOGO1",  "J1", "CONN5", "H1", "TP1",
                                          "FID1", "JP1",  "C3",     "R5", "U3",    "R7", "X1",
                                          "J2",   "USB2", "SOLAR1", "X2", "P5"};
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(MmBox(0, 0, 100, 20));
    for (std::size_t i = 0; i < refdes.size(); ++i) {
        model::PartInput part = Part(refdes[i], 5.0 + 5.0 * static_cast<double>(i), 10);
        part.isLocked = refdes[i] == "U1";
        part.hasEdgeCuts = refdes[i] == "C3";
        part.pose.angleDegrees = refdes[i] == "R5" ? 12.345 : 0.0;
        part.libId = "Lib:Thing";
        part.libId = refdes[i] == "CONN5" ? "Connector_USB:USB_C_Receptacle" : part.libId;
        part.libId = refdes[i] == "SOLAR1" ? "easyeda2kicad:HDR-TH_2P-P2.54-V-F" : part.libId;
        part.libId = refdes[i] == "X2" ? "easyeda2kicad:OSC-SMD_L5.0-W3.2" : part.libId;
        part.libId = refdes[i] == "P5" ? "MountingHole:MountingHole_3.2mm_M3_DIN965_Pad" : part.libId;
        if (refdes[i] == "LOGO1") {
            static_cast<void>(builder.AddPart(part));
        } else {
            static_cast<void>(AddTwoPadPart(builder, part, 0, std::nullopt));
        }
    }
    model::RuleArea keepout; // a "no tracks" area under U3 (x 60)
    keepout.id = "k";
    keepout.name = "K";
    keepout.layers = {"F.Cu"};
    keepout.outlines = {{Mm(59, 9), Mm(61, 9), Mm(61, 11), Mm(59, 11)}};
    keepout.box = MmBox(59, 9, 61, 11);
    keepout.noTracks = true;
    builder.AddRuleArea(keepout);
    return builder.Build();
}

PartIndex Find(const model::Board& board, const std::string& refdes)
{
    return {board.FindPartsByRefdes(refdes).front()};
}

TEST(FixedPartsTest, EveryReasonAPartStaysPut)
{
    const model::Board board = ReasonBoard();
    PlacementJob job;
    job.fixed = {Find(board, "R7")};
    const FixedParts fixed(board, job);
    const auto reason = [&](const std::string& refdes) { return fixed.GetReason(Find(board, refdes)); };
    EXPECT_EQ(reason("R1"), FixReason::k_Movable);
    EXPECT_EQ(reason("U1"), FixReason::k_Locked);
    EXPECT_EQ(reason("LOGO1"), FixReason::k_NoPads);
    EXPECT_EQ(reason("J1"), FixReason::k_Connector);
    EXPECT_EQ(reason("CONN5"), FixReason::k_Connector); // by its library ID
    EXPECT_EQ(reason("USB2"), FixReason::k_Connector);
    EXPECT_EQ(reason("X1"), FixReason::k_Connector);     // an X that isn't a crystal: a connector
    EXPECT_EQ(reason("X2"), FixReason::k_Movable);       // an oscillator named X
    EXPECT_EQ(reason("SOLAR1"), FixReason::k_Connector); // an EasyEDA header
    EXPECT_EQ(reason("P5"), FixReason::k_MountingHole);  // the library's word before the letter (as ecc83's)
    EXPECT_EQ(reason("H1"), FixReason::k_MountingHole);
    EXPECT_EQ(reason("TP1"), FixReason::k_TestPoint);
    EXPECT_EQ(reason("FID1"), FixReason::k_TestPoint);
    EXPECT_EQ(reason("JP1"), FixReason::k_Movable); // a jumper: the letters must match whole
    EXPECT_EQ(reason("C3"), FixReason::k_EdgeCuts);
    EXPECT_EQ(reason("R5"), FixReason::k_AngleOffGrid);
    EXPECT_EQ(reason("U3"), FixReason::k_OwnsKeepout);
    EXPECT_EQ(reason("R7"), FixReason::k_Listed);
    EXPECT_EQ(fixed.GetMovable().size(), 3U); // R1, JP1, X2
    EXPECT_EQ(solvers::ReasonText(FixReason::k_OwnsKeepout), "a keepout belongs to it");
}

TEST(FixedPartsTest, TheJobCanMoveKindsAndAnEdgeRuleMovesAConnector)
{
    const model::Board board = ReasonBoard();
    PlacementJob job;
    job.shouldMoveMountingHoles = true;
    job.shouldMoveTestPoints = true;
    job.edgeRules = {
        {Find(board, "J2"), model::BoardEdge::k_Bottom, std::nullopt, core::Nm(0), std::nullopt}};
    const FixedParts fixed(board, job);
    EXPECT_FALSE(fixed.IsFixed(Find(board, "H1")));
    EXPECT_FALSE(fixed.IsFixed(Find(board, "TP1")));
    EXPECT_FALSE(fixed.IsFixed(Find(board, "FID1")));
    EXPECT_FALSE(fixed.IsFixed(Find(board, "J2"))); // its edge rule
    EXPECT_TRUE(fixed.IsFixed(Find(board, "J1")));
    job.shouldMoveConnectors = true;
    EXPECT_FALSE(FixedParts(board, job).IsFixed(Find(board, "J1")));
    EXPECT_TRUE(solvers::IsAlwaysFixed(FixReason::k_Locked));
    EXPECT_FALSE(solvers::IsAlwaysFixed(FixReason::k_Connector));
    EXPECT_FALSE(solvers::IsAlwaysFixed(FixReason::k_OwnsKeepout));
}

TEST(FixedPartsTest, AMovableListFixesTheRestAndOverrulesTheGuesses)
{
    const model::Board board = ReasonBoard();
    PlacementJob job;
    job.movable = {Find(board, "R1"), Find(board, "J1"), Find(board, "U3"), Find(board, "U1")};
    const FixedParts fixed(board, job);
    EXPECT_FALSE(fixed.IsFixed(Find(board, "R1")));
    EXPECT_FALSE(fixed.IsFixed(Find(board, "J1"))); // asked for by name: the "connector" guess is overruled
    EXPECT_FALSE(fixed.IsFixed(Find(board, "U3"))); // and the keepout-owner guess too
    EXPECT_EQ(fixed.GetReason(Find(board, "U1")), FixReason::k_Locked); // a firm reason stays
    EXPECT_EQ(fixed.GetReason(Find(board, "JP1")), FixReason::k_NotMovable);
    EXPECT_EQ(fixed.GetMovable().size(), 3U);
    EXPECT_EQ(solvers::ReasonText(FixReason::k_NotMovable), "not in the job's movable list");
}

// Two parts with pads and a logo on one keepout: the part with pads that overlaps it most owns it.
TEST(FixedPartsTest, AKeepoutBelongsToThePartWithPadsThatOverlapsItMost)
{
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(MmBox(0, 0, 40, 20));
    static_cast<void>(AddTwoPadPart(builder, Part("U1", 10, 10, 8, 8), 0, std::nullopt)); // 4 mm in
    static_cast<void>(AddTwoPadPart(builder, Part("U2", 20, 10, 8, 8), 0, std::nullopt)); // wholly in
    static_cast<void>(AddTwoPadPart(builder, Part("R1", 30, 10), 0, std::nullopt));       // not touching
    static_cast<void>(builder.AddPart(Part("LOGO1", 20, 10, 30, 10))); // over it all, no pads
    model::RuleArea keepout;
    keepout.id = "k";
    keepout.name = "K";
    keepout.layers = {"In1.Cu"};
    keepout.outlines = {{Mm(10, 4), Mm(26, 4), Mm(26, 16), Mm(10, 16)}};
    keepout.box = MmBox(10, 4, 26, 16);
    keepout.noZoneFills = true;
    builder.AddRuleArea(keepout);
    const model::Board board = builder.Build();
    const FixedParts fixed(board, {});
    EXPECT_EQ(fixed.GetReason(Find(board, "U2")), FixReason::k_OwnsKeepout);
    EXPECT_FALSE(fixed.IsFixed(Find(board, "U1"))); // touches it, but less
    EXPECT_FALSE(fixed.IsFixed(Find(board, "R1")));
    EXPECT_EQ(fixed.GetReason(Find(board, "LOGO1")), FixReason::k_NoPads); // never the owner
}

} // namespace
