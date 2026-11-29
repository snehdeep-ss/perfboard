// Board: our board model (M4, ADR-0014). Flat arrays for the search (structure of arrays: one column per
// field) plus the cold design data (IDs and names) the hot loops never read. No KiCad: the KiCad layer builds
// it through BoardBuilder (BoardBuilder.hpp), which checks every rule.
//
// - Parts: search pose (anchor, angle in tenths of a degree), KiCad's exact pose (double angle, scale), flags
//   (bottom side, locked, estimated courtyard) and a courtyard box in the part's own frame.
// - Pads: grouped by part (each part's pads are one block), with a lib-frame offset and a net (or none).
// - Nets: the pads of each net, and the nets of each part (each once), as compressed lists.
// - Holes (D1-T13b): each part's pads with a drilled hole (through-hole pins, mounting holes), as one block
//   per part, each with the box of its copper joined with its hole's, in the part's frame. A drilled pad goes
//   through the board, so the score counts a courtyard over it as an overlap (Score.hpp).
//
// Read-only once built, except BoardBuilder::RefreshPart (a part re-read after a commit, M4-T6). Safe to read
// from many threads while nothing refreshes it.

#pragma once

#include "perfboard/model/Design.hpp"
#include "perfboard/model/Geometry.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace perfboard::model {

// Small index types, so a part index can't be passed where a pad index is wanted.
struct PartIndex
{
    std::uint32_t value = 0;
    bool operator==(const PartIndex&) const = default;
};
struct PadIndex
{
    std::uint32_t value = 0;
    bool operator==(const PadIndex&) const = default;
};
struct NetIndex
{
    std::uint32_t value = 0;
    bool operator==(const NetIndex&) const = default;
};
struct HoleIndex
{
    std::uint32_t value = 0;
    bool operator==(const HoleIndex&) const = default;
};

// Where a part's courtyard comes from: KiCad's own, or an estimate (BoardBuilder.hpp) from its body lines on
// the fab layer and its pads (D1-T5), or from its pads' copper alone (no fab lines).
enum class CourtyardSource : std::uint8_t { k_Kicad, k_FabLines, k_Pads };

class Board
{
public:
    [[nodiscard]] std::size_t PartCount() const noexcept { return m_partXNm.size(); }
    [[nodiscard]] std::size_t PadCount() const noexcept { return m_padXNm.size(); }
    [[nodiscard]] std::size_t NetCount() const noexcept { return m_netFirst.size() - 1; }
    [[nodiscard]] std::size_t HoleCount() const noexcept { return m_holeLibBox.size(); }

    // The part with this KiCad item ID, or nothing (a binary search over the IDs).
    [[nodiscard]] std::optional<PartIndex> FindPart(std::string_view id) const noexcept;
    // Every part with this refdes, as part indices in ID order (empty if none; real boards can repeat a
    // refdes). The span lives as long as the board.
    [[nodiscard]] std::span<const std::uint32_t> FindPartsByRefdes(std::string_view refdes) const noexcept;
    // The part with this unique name (Design::partNames: its refdes, or "<refdes>@<id digits>" when several
    // parts share the refdes), or nothing (D1-T17d; a linear search: names are asked for rarely).
    [[nodiscard]] std::optional<PartIndex> FindPartByName(std::string_view name) const noexcept;

    [[nodiscard]] SearchPose GetPose(PartIndex part) const noexcept;
    [[nodiscard]] const ExactPose& GetExactPoseConst(PartIndex part) const noexcept;
    [[nodiscard]] bool IsBottom(PartIndex part) const noexcept;
    [[nodiscard]] bool IsLocked(PartIndex part) const noexcept;
    // In a locked group (then IsLocked too): it can't be unlocked on its own.
    [[nodiscard]] bool IsLockedByGroup(PartIndex part) const noexcept;
    // How far any part of it (texts included) reaches from its anchor, rounded up: for the range check of an
    // edit (the transaction planner, M4-T14).
    [[nodiscard]] core::Nm GetReach(PartIndex part) const noexcept;
    [[nodiscard]] bool IsCourtyardEstimated(PartIndex part) const noexcept;
    [[nodiscard]] CourtyardSource GetCourtyardSource(PartIndex part) const noexcept;
    // The part draws lines on the board edge (Edge.Cuts) itself: moving it reshapes the board outline, which
    // KiCad rebuilds in the commit (BACKLOG B100). The search keeps such parts fixed.
    [[nodiscard]] bool HasEdgeCuts(PartIndex part) const noexcept;
    // KiCad's angle is not on the 0.1° grid: GetPose's angle is only the nearest step, and the search form's
    // pad positions differ from KiCad's for this part (GetBoardPosition, from the exact pose, stays exact).
    [[nodiscard]] bool IsAngleOffGrid(PartIndex part) const noexcept;
    [[nodiscard]] Box GetLibCourtyard(PartIndex part) const noexcept;
    [[nodiscard]] PadIndex GetFirstPad(PartIndex part) const noexcept;
    [[nodiscard]] std::uint32_t GetPadCount(PartIndex part) const noexcept;
    // The part's holes (D1-T13b), as one block: GetHoleCount of them from GetFirstHole.
    [[nodiscard]] HoleIndex GetFirstHole(PartIndex part) const noexcept;
    [[nodiscard]] std::uint32_t GetHoleCount(PartIndex part) const noexcept;
    // A hole's box in its part's own frame: the copper around it, and the hole itself.
    [[nodiscard]] Box GetHoleLibBox(HoleIndex hole) const noexcept;
    // The hole is plated (a through-hole pad's), not bare (M5-T13; PadInput::isPlatedHole). Not in the
    // digest: no score reads it.
    [[nodiscard]] bool IsHolePlated(HoleIndex hole) const noexcept;

    [[nodiscard]] Point GetLibPosition(PadIndex pad) const noexcept;
    [[nodiscard]] std::optional<NetIndex> GetNet(PadIndex pad) const noexcept;
    [[nodiscard]] PartIndex GetPart(PadIndex pad) const noexcept;
    // Where the pad is on the board, exactly as KiCad computes it from the part's exact pose.
    [[nodiscard]] Point GetBoardPosition(PadIndex pad) const noexcept;

    [[nodiscard]] std::span<const std::uint32_t> GetNetPads(NetIndex net) const noexcept;
    [[nodiscard]] std::span<const std::uint32_t> GetPartNets(PartIndex part) const noexcept;

    // The board outline's box, if the board has a closed outline (else nothing): the box of its rings'
    // corners.
    [[nodiscard]] std::optional<Box> GetOutlineBox() const noexcept { return m_outline; }
    // The board outline as KiCad builds it (D1-T4, BACKLOG B55): closed rings of points, outer edges and
    // holes alike; a point is on the board if it lies inside an odd number of them (the even-odd rule). KiCad
    // turns arcs into short lines within its max error, so an edge can be a few um off the true arc. Empty:
    // no closed outline.
    [[nodiscard]] std::span<const std::vector<Point>> GetOutlineRings() const noexcept
    {
        return m_outlineRings;
    }

    [[nodiscard]] const Design& GetDesignConst() const noexcept { return m_design; }

    // Memory the board holds, in bytes (vector capacities, and the strings' heap memory): the search columns
    // only (parts, pads, nets), and everything (plus exact poses, the ID index and the design data).
    [[nodiscard]] std::size_t GetSearchBytes() const noexcept;
    [[nodiscard]] std::size_t GetTotalBytes() const noexcept;

private:
    friend class BoardBuilder;
    friend std::uint64_t Digest(const Board& board) noexcept;

    // Bits of m_partFlags.
    static constexpr std::uint8_t k_bottom = 1U;
    static constexpr std::uint8_t k_locked = 2U;
    static constexpr std::uint8_t k_estimatedCourtyard = 4U;
    static constexpr std::uint8_t k_angleOffGrid = 8U;
    static constexpr std::uint8_t k_lockedByGroup = 16U;
    static constexpr std::uint8_t k_hasEdgeCuts = 32U;
    static constexpr std::uint8_t k_courtyardFromFab = 64U; // estimated, from the fab lines

    // Parts (search columns: 32-bit nanometres, as KiCad's own coordinates).
    std::vector<std::int32_t> m_partXNm;
    std::vector<std::int32_t> m_partYNm;
    std::vector<std::int16_t> m_partDdeg;
    std::vector<std::uint8_t> m_partFlags;
    std::vector<std::uint32_t> m_partFirstPad;
    std::vector<std::uint32_t> m_partPadCount;
    std::vector<std::uint32_t> m_partFirstHole;
    std::vector<std::uint32_t> m_partHoleCount;
    std::vector<Box> m_partLibCourtyard;
    std::vector<ExactPose> m_partExactPose;  // cold: for KiCad parity, not the search
    std::vector<std::int64_t> m_partReachNm; // cold: for the planner's range check
    // Pads.
    std::vector<std::int32_t> m_padXNm;
    std::vector<std::int32_t> m_padYNm;
    std::vector<std::int32_t> m_padNet; // -1: no net
    std::vector<std::uint32_t> m_padPart;
    // Holes (D1-T13b).
    std::vector<Box> m_holeLibBox;
    std::vector<std::uint8_t> m_holeIsPlated; // cold: 1 plated, 0 bare (M5-T13)
    // Nets (compressed lists).
    std::vector<std::uint32_t> m_netFirst{0};
    std::vector<std::uint32_t> m_netPads;
    std::vector<std::uint32_t> m_partNetFirst{0};
    std::vector<std::uint32_t> m_partNets;

    std::optional<Box> m_outline;
    std::vector<std::vector<Point>> m_outlineRings;
    Design m_design;
    // Part indices in ID order (cold: for FindPart; derived from the IDs, so not in the digest).
    std::vector<std::uint32_t> m_partsById;
    // Part indices in (refdes, ID) order (cold: for FindPartsByRefdes; not in the digest).
    std::vector<std::uint32_t> m_partsByRefdes;
};

} // namespace perfboard::model
