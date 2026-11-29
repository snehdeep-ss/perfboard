// BoardBuilder: makes a model::Board from plain data (M4, ADR-0014) and checks every rule. A broken rule is a
// bug in the adapter that feeds it (kicad::ModelBuilder, M4-T5), never a user error: PB_ASSERT_ALWAYS stops
// the program with a message, also in Release builds, so a broken board never reaches the search.
//
// Rules: parts first, each followed by its pads (each part's pads one block, and so its holes); net indices
// below the net count; part IDs unique; every coordinate within KiCad's 32-bit range; boxes not upside down;
// scales finite and not 0; angles finite and folded into (-180°, 180°] as KiCad's Normalize180. An angle off
// the 0.1° grid (KiCad keeps 10 digits) is not an error: the part keeps KiCad's exact angle, its search angle
// is the nearest 0.1° step, and Board::IsAngleOffGrid says so.
//
// RefreshPart puts one part, re-read after a commit, into a built board (M4-T6) under the same rules.
//
// Design data (M4-T10): groups and rule areas name parts by index (checked in Build), and are sorted by name
// (natural order, then ID); unnamed ones get the model's names there, in ID order. A rule area's box must
// hold every point of its outlines (the score uses it to skip far areas, D1-T4).

#pragma once

#include "perfboard/model/Board.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace perfboard::model {

// No courtyard on its side (M4-Q7 a, D1-T5): the box around its body on the fab layer (PartInput::fabBody)
// and its pads' copper, plus this margin, marked estimated (Board::GetCourtyardSource says from what). So a
// part with no courtyard needs every pad's copper box (PadInput::libCopper).
inline constexpr core::Nm k_estimatedCourtyardMarginNm{250'000};

// What the builder takes for one part.
struct PartInput
{
    std::string id;     // KiCad's item ID (UUID text): unique
    std::string refdes; // can repeat on real boards
    ExactPose pose;
    bool isBottom = false;
    bool isLocked = false;        // as KiCad reports it: also true when the part's group is locked
    std::optional<Box> courtyard; // in the part's own frame; nothing: estimated from the pads' copper
    bool isLockedByGroup = false; // in a locked group: it can't be unlocked on its own
    core::Nm reach;               // how far any of it (texts too) reaches from its anchor, rounded up; >= 0
    std::string sheet = "/";      // the sheet it comes from (KiCad's sheet name)
    bool hasEdgeCuts = false;     // it draws lines on the board edge itself (Board::HasEdgeCuts)
    // Its body lines on the fab layer, in its own frame (D1-T5); only used to estimate a missing courtyard.
    // Nothing: no fab lines (the estimate then comes from the pads alone).
    std::optional<Box> fabBody = std::nullopt;
    // Cold data (D1-T5), read by AddPart only: a placement commit doesn't change them, so RefreshPart keeps
    // the board's (and a refresh needn't read them).
    // NOLINTBEGIN(readability-redundant-member-init): with an initializer, callers may list only the fields
    // before it (GCC's -Wmissing-field-initializers)
    std::string value = std::string();
    std::string libId = std::string();
    // NOLINTEND(readability-redundant-member-init)
};

struct PadInput
{
    PartIndex part;
    Point lib;                   // lib-frame position (KiCad's PAD::GetLibraryPosition)
    std::optional<NetIndex> net; // nothing: no net
    // The pad's copper in the part's own frame. Only used to estimate a missing courtyard: needed when the
    // part has none, else it may be left out (reading it from KiCad is the slow part of a refresh).
    std::optional<Box> libCopper;
    // Its schematic pin (D1-T5), read by AddPad only (RefreshPart keeps the board's): name and electrical
    // type; and its number in the footprint (D1-T9: "1", "A3"; the views name a pad "<part>.<number>").
    // NOLINTBEGIN(readability-redundant-member-init): as PartInput's value
    std::string pinName = std::string();
    std::string pinType = std::string();
    std::string number = std::string();
    // A pad with a drilled hole (a through-hole pin, a mounting hole; D1-T13b): the box of its copper and its
    // hole in the part's own frame (Board::GetHoleLibBox). Nothing: a surface pad. A refresh must keep how
    // many pads have one.
    std::optional<Box> libHole = std::nullopt;
    // NOLINTEND(readability-redundant-member-init)
    // With `libHole`: its hole is plated (KiCad's PTH pad, a pin or a via's barrel), not a bare hole (NPTH).
    // M5-T13 (B600): a part that is one plated hole and nothing else is a via made a footprint
    // (EstimatedOverlaps.hpp).
    bool isPlatedHole = false;
};

class BoardBuilder
{
public:
    explicit BoardBuilder(std::vector<std::string> netNames);

    PartIndex AddPart(PartInput part);
    PadIndex AddPad(const PadInput& pad);
    // The board outline (Board::GetOutlineRings): closed rings, outer edges and holes; each at least 3 points
    // within KiCad's 32-bit range. Empty: no closed outline.
    void SetOutline(std::vector<std::vector<Point>> rings);
    // A rectangular outline (one ring around the box), or none: for hand-made boards.
    void SetOutlineBox(std::optional<Box> outline);

    // The board's design data (M4-T10). Part indices must be those AddPart returned. An empty name is named
    // by the model in Build ("group-1", "area-1", ...). Net classes: one class index per net (or none at
    // all).
    void AddGroup(Group group);
    void AddRuleArea(RuleArea area);
    void SetNetClasses(std::vector<NetClass> classes, std::vector<std::uint32_t> classOfNet);
    // The nets a copper zone of the board is on (D1-T5; Design::netHasZone). Net indices below the net count.
    void MarkNetsWithZones(std::span<const NetIndex> nets);

    // Finishes the board (the builder is empty afterwards).
    [[nodiscard]] Board Build();

    // Puts a part's new pose, side, lock and courtyard, and its pads' lib-frame positions and copper, into a
    // built board: for a part a commit moved, turned, flipped or (un)locked. `pads` in the board's pad order
    // for that part. Besides AddPart's and AddPad's rules: the same ID and refdes, the same number of pads,
    // and every pad on the net it had (so the net lists stay as they are).
    static void RefreshPart(Board& board, PartIndex part, const PartInput& input,
                            std::span<const PadInput> pads);
    // Puts a new outline into a built board, under SetOutline's rules: after a commit moved a part with
    // Edge.Cuts lines (KiCad rebuilt the outline, BACKLOG B100).
    static void RefreshOutline(Board& board, std::vector<std::vector<Point>> rings);

private:
    // Checks a part and writes its search columns, exact pose, flags and courtyard (if it has one) at `part`.
    static void WritePart(Board& board, std::uint32_t part, const PartInput& input);
    void FinishCourtyards();
    void FinishDesign();
    void FinishNets();

    Board m_board;
    std::vector<Box> m_padCopper;              // by pad; only used to estimate courtyards
    std::vector<std::optional<Box>> m_fabBody; // by part; the same
};

} // namespace perfboard::model
