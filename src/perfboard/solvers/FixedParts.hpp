// FixedParts (D1-T6): which parts the placement search keeps where they are, each with its reason (reported
// back, so the AI can correct the list).
//
// Always fixed (firm: nothing in a job overrules them): locked parts; parts with no pads (logos); parts that
// draw on Edge.Cuts (moving one reshapes the board, BACKLOG B100); parts at an angle off the 0.1° grid
// (BACKLOG B66: kept as they are); the job's own `fixed` list; with a `movable` list, every part not on it.
//
// Fixed by a good guess, which the job overrules by naming the part in its `movable` list or giving it an
// edge rule (the guess is then taken to be wrong):
// - the part each board-level keepout that allows footprints belongs to, as placed (one that forbids them is
// a
//   placement rule, kept by the score): of the parts with pads it touches, the one whose
//   courtyard box overlaps it most (the keepout doesn't move with the part; the parts that only sit on a big
//   "no pour" area, 25 on One-Air-Max, may move);
// - connectors, mounting holes, test points and fiducials, unless the job moves that kind. Found first by
//   words in the library ID, any case ("conn", which also finds "connector" and EasyEDA's "CONN-SMD", "usb",
//   "hdr", "header", "jack", "dc-in", "terminal"; "mountinghole"; "testpoint", "fiducial"), then by the
//   refdes letters of IEEE 315 / ASME Y14.44 (J, P, X, CN, USB; H, MH; TP; FID, each followed by a digit; an
//   X the library ID calls a crystal or oscillator is not a connector). Checked by hand on One-Air-Max (D1-T6
//   notes); still guesses, so the report names each reason and the AI can correct them.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/solvers/PlacementJob.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace perfboard::solvers {

enum class FixReason : std::uint8_t {
    k_Movable,
    k_Locked,
    k_NoPads,
    k_EdgeCuts,
    k_AngleOffGrid,
    k_OwnsKeepout,
    k_Listed,     // in the job's `fixed` list
    k_NotMovable, // the job has a `movable` list, and the part is not on it
    k_Connector,
    k_MountingHole,
    k_TestPoint, // test points and fiducials
};

// A short reason in words, for reports: "locked", "no pads", ...
[[nodiscard]] std::string_view ReasonText(FixReason reason) noexcept;

// Whether nothing in a job can move a part with this reason (a firm reason above; an edge rule or the
// `movable` list moves a connector or a keepout's owner, not a locked part).
[[nodiscard]] bool IsAlwaysFixed(FixReason reason) noexcept;

class FixedParts
{
public:
    // The job's part indices (`fixed`, `movable`, edge rules) must be the board's (EdgeRules.hpp's CheckJob
    // checks a job first; a bad one here stops the program).
    FixedParts(const model::Board& board, const PlacementJob& job);

    [[nodiscard]] FixReason GetReason(model::PartIndex part) const noexcept { return m_reasons[part.value]; }
    [[nodiscard]] bool IsFixed(model::PartIndex part) const noexcept
    {
        return m_reasons[part.value] != FixReason::k_Movable;
    }
    // The movable parts' indices, ascending.
    [[nodiscard]] std::span<const std::uint32_t> GetMovable() const noexcept { return m_movable; }

private:
    std::vector<FixReason> m_reasons; // by part
    std::vector<std::uint32_t> m_movable;
};

} // namespace perfboard::solvers
