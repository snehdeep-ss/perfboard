// HostileEdits: edits aimed where a fast check is most likely to miss something (M5-T11, the plan's "How we
// prove the fast check misses nothing": "Hostile edits, not only random ones"). Random moves on a tidy board
// change few findings; these put a part on another part, across or past the board edge, into a keepout,
// with a pad on a via of another net, at an odd angle, flipped at an odd angle, or move a net-tie part.
//
// Each edit is one place_at op on one part, so the oracle judges it like any other (ScopedDrcJudge.hpp).
// Before an edit is given, the transaction planner (kernel::PlanTransaction, no KiCad call, no journal
// entry) must accept it; a kind the board can't have (no keepout, no via, no net-tie part) or whose tries
// are all refused is skipped and counted, never hidden.
//
// No KiCad types here.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "ScopedDrcOracle.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::oracle {

enum class HostileKind : std::uint8_t {
    k_OntoPart,     // the part's anchor exactly on another part's anchor
    k_AcrossEdge,   // the anchor on the board outline's box edge: the part straddles it
    k_OffBoard,     // the whole part just outside the board outline's box
    k_IntoKeepout,  // the anchor inside a board keepout (a rule area that forbids something)
    k_PadOnVia,     // the part's first pad on a via of a net the part has none of
    k_OddAngle,     // turned to an angle that is no multiple of 45 degrees
    k_FlipOddAngle, // to the other side, at an odd angle, nudged
    k_NetTie,       // a net-tie part (its library ID names a net tie) onto another part's place
};

inline constexpr std::array<HostileKind, 8> k_hostileKinds = {
    HostileKind::k_OntoPart,     HostileKind::k_AcrossEdge, HostileKind::k_OffBoard,
    HostileKind::k_IntoKeepout,  HostileKind::k_PadOnVia,   HostileKind::k_OddAngle,
    HostileKind::k_FlipOddAngle, HostileKind::k_NetTie};

[[nodiscard]] std::string_view HostileKindName(HostileKind kind) noexcept;

// The same seed on the same board gives the same edits (own arithmetic on the generator's output, as
// EditMaker).
class HostileMaker
{
public:
    // Reads the board's vias once: a placement edit never moves one. On a board with a via plain data can't
    // hold (kicad::BoardEditor::ListTracks refuses it: a blind via, unused layers left out), no via is read
    // and AreViasUnreadable says so; any other failure is thrown.
    HostileMaker(kernel::Session& session, std::uint64_t seed);

    // The next hostile edit for the board as it is now, the kinds in turn. It is remembered in `maker`
    // (EditMaker::Remember), so an undo can take it back. Nothing if no kind can be made on this board.
    [[nodiscard]] std::optional<Edit> Next(const kernel::Session& session, EditMaker& maker);

    // Per kind's name: the edits made, and the times a kind was passed over (the board can't have it, or the
    // planner refused every try).
    [[nodiscard]] const std::map<std::string, std::int64_t>& GetMadeConst() const noexcept { return m_made; }
    [[nodiscard]] const std::map<std::string, std::int64_t>& GetSkippedConst() const noexcept
    {
        return m_skipped;
    }
    // The vias read (none on a board without vias), and whether the board's vias couldn't be read at all.
    [[nodiscard]] std::size_t CountVias() const noexcept { return m_vias.size(); }
    [[nodiscard]] bool AreViasUnreadable() const noexcept { return m_areViasUnreadable; }
    // The board's keepouts (rule areas that forbid something), and those that forbid only pours
    // (One-Air-Max's: a part dropped there breaks no rule, so into_keepout tests little on such a board).
    [[nodiscard]] static std::int64_t CountKeepouts(const kernel::Session& session);
    [[nodiscard]] static std::int64_t CountPourOnlyKeepouts(const kernel::Session& session);
    // into_keepout edits whose anchor lies outside the keepout's own outline (an L-shaped or odd keepout
    // where no random point of its box fell inside: the box's centre is used then, which may be outside it).
    [[nodiscard]] std::int64_t CountAnchorsOutside() const noexcept { return m_anchorsOutside; }

private:
    [[nodiscard]] std::int64_t Between(std::int64_t low, std::int64_t high);
    // The place_at op for `kind` on `part`, or nothing if this board can't have it for that part.
    [[nodiscard]] std::optional<kernel::PlaceAt> MakeOp(HostileKind kind, const kernel::Session& session,
                                                        const kicad::FootprintInfo& part,
                                                        const std::vector<kicad::FootprintInfo>& movable);
    [[nodiscard]] std::optional<kernel::PlaceAt> OntoEdge(const kernel::Session& session,
                                                          const kicad::FootprintInfo& part, bool isOutside);
    [[nodiscard]] std::optional<kernel::PlaceAt> IntoKeepout(const kernel::Session& session,
                                                             const kicad::FootprintInfo& part);
    [[nodiscard]] std::optional<kernel::PlaceAt> PadOnVia(const kernel::Session& session,
                                                          const kicad::FootprintInfo& part);
    [[nodiscard]] core::Ddeg OddAngle();

    std::mt19937_64 m_generator;
    std::vector<kicad::TrackData> m_vias;
    bool m_areViasUnreadable = false;
    std::int64_t m_anchorsOutside = 0;
    std::size_t m_next = 0; // the kind to try first next time
    std::map<std::string, std::int64_t> m_made;
    std::map<std::string, std::int64_t> m_skipped;
};

} // namespace perfboard::oracle
