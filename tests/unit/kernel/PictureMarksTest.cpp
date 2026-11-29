// Tests for what a picture marks (D1-T15; perfboard/kernel/PictureMarks.hpp), on small model boards and a
// made-up DRC result: no KiCad.

#include "perfboard/kernel/PictureMarks.hpp"

#include "perfboard/model/BoardBuilder.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;
using core::Nm;
using kernel::PictureCounts;
using kicad::LineColour;
using kicad::RenderMarks;
using kicad::RenderPoint;

model::Point Mm(const double x, const double y)
{
    return {Nm(static_cast<std::int64_t>(x * 1e6)), Nm(static_cast<std::int64_t>(y * 1e6))};
}

RenderPoint MmPoint(const double x, const double y)
{
    return {static_cast<std::int64_t>(x * 1e6), static_cast<std::int64_t>(y * 1e6)};
}

// Adds a part at (x, 10 mm) with a 2 x 2 mm courtyard and one pad per (number, net), 0.5 mm apart from x.
model::PartIndex AddPart(model::BoardBuilder& builder, const std::string& refdes, const std::string& value,
                         const double x, const std::vector<std::pair<std::string, std::uint32_t>>& pins,
                         const bool isLocked = false)
{
    model::PartInput part;
    part.id = "id-" + refdes;
    part.refdes = refdes;
    part.value = value;
    part.pose = {Mm(x, 10), 0.0, 1.0, 1.0};
    part.isLocked = isLocked;
    part.courtyard = model::Box{Mm(-1, -1), Mm(1, 1)};
    const model::PartIndex index = builder.AddPart(part);
    double offset = 0.0;
    for (const auto& [number, net] : pins) {
        model::PadInput pad{index, Mm(offset, 0), model::NetIndex{net}, std::nullopt};
        pad.number = number;
        static_cast<void>(builder.AddPad(pad));
        offset += 0.5;
    }
    return index;
}

kicad::BoardInspector::DrcViolation Violation(const std::string& type, const bool isError,
                                              const std::int64_t x)
{
    kicad::BoardInspector::DrcViolation violation;
    violation.type = type;
    violation.isError = isError;
    violation.xNm = x;
    violation.yNm = 5;
    return violation;
}

// Errors only, ordered by rule then place whatever order KiCad's threads gave; a type KiCad stopped counting
// is named, never marked (its items can change between runs); an error the board excludes isn't marked
// (M5-T5).
TEST(PictureMarksTest, OnlyErrorsAreMarkedInAFixedOrder)
{
    kicad::BoardInspector::DrcResult drc;
    drc.errors = 203;
    drc.violations = {Violation("clearance", true, 20),         Violation("silk_overlap", false, 1),
                      Violation("drill_out_of_range", true, 3), Violation("annular_width", true, 9),
                      Violation("clearance", true, 10),         Violation("courtyards_overlap", true, 7)};
    drc.violations.back().isExcluded = true;
    drc.cappedTypes = {"drill_out_of_range"};
    drc.failure = "stopped";
    RenderMarks marks;
    PictureCounts counts;
    kernel::AddFindingMarks(drc, marks, counts);
    ASSERT_EQ(marks.findings.size(), 3U);
    EXPECT_EQ(marks.findings[0], (kicad::FindingMark{{9, 5}, "annular_width"}));
    EXPECT_EQ(marks.findings[1], (kicad::FindingMark{{10, 5}, "clearance"}));
    EXPECT_EQ(marks.findings[2], (kicad::FindingMark{{20, 5}, "clearance"}));
    EXPECT_EQ(counts.unmarkedTypes, std::vector<std::string>{"drill_out_of_range"});
    EXPECT_EQ(counts.drcErrors, 203);
    EXPECT_EQ(counts.drcFailure, "stopped");
}

// U1's supply pin (+3V3) at x 10 mm; C1's power pad 2.5 mm away (green), C2's 6 mm (amber), C3's 15 mm (red,
// and a guess: farther than 10 mm on the board as opened).
TEST(PictureMarksTest, DecouplingLinesAreColouredByLength)
{
    model::BoardBuilder builder({"+3V3", "GND"});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(40, 20)});
    static_cast<void>(AddPart(builder, "U1", "MCU", 10, {{"1", 0}, {"2", 1}, {"3", 1}}));
    static_cast<void>(AddPart(builder, "C1", "100nF", 12.5, {{"1", 0}, {"2", 1}}));
    static_cast<void>(AddPart(builder, "C2", "100nF", 16, {{"1", 0}, {"2", 1}}));
    static_cast<void>(AddPart(builder, "C3", "100nF", 25, {{"1", 0}, {"2", 1}}));
    const model::Board board = builder.Build();
    RenderMarks marks;
    PictureCounts counts;
    kernel::AddDecouplingMarks(board, board, marks, counts);
    ASSERT_EQ(marks.lines.size(), 3U);
    EXPECT_EQ(marks.lines[0],
              (kicad::LineMark{MmPoint(12.5, 10), MmPoint(10, 10), LineColour::k_Green, false}));
    EXPECT_EQ(marks.lines[1].colour, LineColour::k_Amber);
    EXPECT_FALSE(marks.lines[1].isDashed);
    EXPECT_EQ(marks.lines[2].colour, LineColour::k_Red);
    EXPECT_TRUE(marks.lines[2].isDashed);
    EXPECT_EQ(counts.pairsGreen, 1);
    EXPECT_EQ(counts.pairsAmber, 1);
    EXPECT_EQ(counts.pairsRed, 1);
}

// A locked part is fixed for a firm reason (solid), a connector by a guess (dashed), a resistor not at all.
TEST(PictureMarksTest, FixedPartsAreOutlinedWhereTheyAre)
{
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(40, 20)});
    static_cast<void>(AddPart(builder, "R1", "10k", 5, {{"1", 0}}));
    static_cast<void>(AddPart(builder, "U1", "MCU", 20, {{"1", 0}}, /* isLocked */ true));
    static_cast<void>(AddPart(builder, "J1", "Conn", 30, {{"1", 0}}));
    const model::Board board = builder.Build();
    RenderMarks marks;
    PictureCounts counts;
    kernel::AddFixedPartMarks(board, marks, counts);
    ASSERT_EQ(marks.outlines.size(), 2U);
    EXPECT_EQ(marks.outlines[0].corners,
              (std::vector<RenderPoint>{MmPoint(19, 9), MmPoint(21, 9), MmPoint(21, 11), MmPoint(19, 11)}));
    EXPECT_FALSE(marks.outlines[0].isDashed);
    EXPECT_TRUE(marks.outlines[1].isDashed);
    EXPECT_EQ(counts.fixedParts, 2);
    EXPECT_EQ(counts.fixedByGuess, 1);
}

} // namespace
