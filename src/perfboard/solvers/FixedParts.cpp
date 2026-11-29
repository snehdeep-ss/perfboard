#include "perfboard/solvers/FixedParts.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Overlap.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string>

namespace perfboard::solvers {

namespace {

// The refdes's leading letters (upper case), if a digit follows them: "J" for "J12", nothing for "JP1x".
std::string LetterPrefix(const std::string_view refdes)
{
    std::string letters;
    std::size_t i = 0;
    for (; i < refdes.size() && std::isalpha(static_cast<unsigned char>(refdes[i])) != 0; ++i) {
        letters += static_cast<char>(std::toupper(static_cast<unsigned char>(refdes[i])));
    }
    const bool isDigitNext = i < refdes.size() && std::isdigit(static_cast<unsigned char>(refdes[i])) != 0;
    return isDigitNext ? letters : std::string();
}

std::string LowerCase(const std::string_view text)
{
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](const char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return lower;
}

// A crystal, oscillator or resonator by its (lower-case) library ID: many boards name these X (One-Air-Max's
// X1), the letter German-style names give connectors.
bool IsCrystal(const std::string_view lowerLibId)
{
    return std::ranges::any_of(
        std::array<std::string_view, 4>{"osc", "crystal", "xtal", "resonator"},
        [&](const std::string_view word) { return lowerLibId.find(word) != std::string_view::npos; });
}

// The kind a part's library ID or refdes suggests (k_Movable: none of them). The library's words first: they
// say more than a letter (ecc83 calls its mounting holes P5 to P8).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a part's refdes, then its library ID, as in Design
FixReason KindOf(const std::string_view refdes, const std::string_view libId)
{
    struct Kind
    {
        FixReason reason = FixReason::k_Movable;
        std::array<std::string_view, 5> prefixes; // empty ones unused
        std::array<std::string_view, 7> words;
    };
    // "conn" also finds "connector" and EasyEDA's "CONN-SMD"; "hdr" EasyEDA's headers ("HDR-TH").
    static constexpr std::array<Kind, 3> k_kinds{{
        {FixReason::k_Connector,
         {"J", "P", "X", "CN", "USB"},
         {"conn", "usb", "hdr", "header", "jack", "dc-in", "terminal"}},
        {FixReason::k_MountingHole, {"H", "MH", "", "", ""}, {"mountinghole", "", "", "", "", "", ""}},
        {FixReason::k_TestPoint, {"TP", "FID", "", "", ""}, {"testpoint", "fiducial", "", "", "", "", ""}},
    }};
    const std::string lowerLibId = LowerCase(libId);
    for (const Kind& kind : k_kinds) {
        if (std::ranges::any_of(kind.words, [&](const std::string_view w) {
                return !w.empty() && lowerLibId.find(w) != std::string::npos;
            })) {
            return kind.reason;
        }
    }
    const std::string prefix = LetterPrefix(refdes);
    for (const Kind& kind : k_kinds) {
        const bool isPrefix =
            !prefix.empty() &&
            std::ranges::any_of(kind.prefixes, [&](const std::string_view p) { return p == prefix; });
        if (isPrefix && !(prefix == "X" && IsCrystal(lowerLibId))) {
            return kind.reason;
        }
    }
    return FixReason::k_Movable;
}

bool IsKindMoved(const FixReason kind, const PlacementJob& job)
{
    return (kind == FixReason::k_Connector && job.shouldMoveConnectors) ||
           (kind == FixReason::k_MountingHole && job.shouldMoveMountingHoles) ||
           (kind == FixReason::k_TestPoint && job.shouldMoveTestPoints);
}

// Each board-level keepout's owner (a rule area that forbids anything and is not a placement area), as
// placed: of the parts with pads it touches, the one whose courtyard box overlaps the keepout's box most
// (ties: the first). Not a part with no pads: a keepout isn't drawn for a logo (One-Air-Max's big logo lies
// over the module's).
std::vector<bool> KeepoutOwners(const model::Board& board)
{
    std::vector<bool> isOwner(board.PartCount(), false);
    for (const model::RuleArea& area : board.GetDesignConst().ruleAreas) {
        // A keepout that forbids footprints is a placement rule (the score keeps every part off it), never a
        // part's own.
        const bool isKeepout = !area.isPlacementArea && !area.noFootprints &&
                               (area.noPads || area.noTracks || area.noVias || area.noZoneFills);
        std::optional<std::uint32_t> owner;
        std::int64_t most = -1;
        for (std::uint32_t p = 0; p < board.PartCount() && isKeepout; ++p) {
            if (board.GetPadCount({p}) == 0) {
                continue;
            }
            const model::Box box = model::CourtyardBox(board, {p});
            const std::int64_t overlap = model::OverlapAreaNm2(box, area.box);
            if (overlap > most && model::Touches(area, box)) {
                owner = p;
                most = overlap;
            }
        }
        if (owner) {
            isOwner[*owner] = true;
        }
    }
    return isOwner;
}

// The reasons nothing in a job can overrule (k_Movable: none).
FixReason FirmReason(const model::Board& board, const model::PartIndex part)
{
    if (board.IsLocked(part)) {
        return FixReason::k_Locked;
    }
    if (board.GetPadCount(part) == 0) {
        return FixReason::k_NoPads;
    }
    if (board.HasEdgeCuts(part)) {
        return FixReason::k_EdgeCuts;
    }
    return board.IsAngleOffGrid(part) ? FixReason::k_AngleOffGrid : FixReason::k_Movable;
}

// By part: whether `parts` (job indices, checked) holds it.
std::vector<bool> Marks(const std::size_t count, const std::span<const model::PartIndex> parts)
{
    std::vector<bool> marks(count, false);
    for (const model::PartIndex part : parts) {
        PB_ASSERT_ALWAYS(part.value < count, "FixedParts: a job names a part the board doesn't have");
        marks[part.value] = true;
    }
    return marks;
}

} // namespace

std::string_view ReasonText(const FixReason reason) noexcept
{
    switch (reason) {
    case FixReason::k_Movable:
        return "movable";
    case FixReason::k_Locked:
        return "locked";
    case FixReason::k_NoPads:
        return "no pads";
    case FixReason::k_EdgeCuts:
        return "draws on Edge.Cuts";
    case FixReason::k_AngleOffGrid:
        return "angle off the 0.1 degree grid";
    case FixReason::k_OwnsKeepout:
        return "a keepout belongs to it";
    case FixReason::k_Listed:
        return "in the job's fixed list";
    case FixReason::k_NotMovable:
        return "not in the job's movable list";
    case FixReason::k_Connector:
        return "a connector";
    case FixReason::k_MountingHole:
        return "a mounting hole";
    case FixReason::k_TestPoint:
        return "a test point or fiducial";
    }
    return "?";
}

bool IsAlwaysFixed(const FixReason reason) noexcept
{
    return reason == FixReason::k_Locked || reason == FixReason::k_NoPads ||
           reason == FixReason::k_EdgeCuts || reason == FixReason::k_AngleOffGrid ||
           reason == FixReason::k_Listed || reason == FixReason::k_NotMovable;
}

FixedParts::FixedParts(const model::Board& board, const PlacementJob& job) : m_reasons(board.PartCount())
{
    std::vector<model::PartIndex> ruled;
    ruled.reserve(job.edgeRules.size());
    for (const model::EdgeRule& rule : job.edgeRules) {
        ruled.push_back(rule.part);
    }
    const std::vector<bool> isRuled = Marks(board.PartCount(), ruled);
    const std::vector<bool> isListed = Marks(board.PartCount(), job.fixed);
    const std::vector<bool> isAsked = Marks(board.PartCount(), job.movable); // asked by name
    const std::vector<bool> isKeepoutOwner = KeepoutOwners(board);
    const model::Design& design = board.GetDesignConst();
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        FixReason reason = FirmReason(board, {p});
        if (reason == FixReason::k_Movable && isListed[p]) {
            reason = FixReason::k_Listed;
        }
        if (reason == FixReason::k_Movable && !job.movable.empty() && !isAsked[p]) {
            reason = FixReason::k_NotMovable;
        }
        // The guesses (a keepout's owner, a kind of part): a part asked for by name or given an edge rule
        // moves.
        const bool isOverruled = isAsked[p] || isRuled[p];
        if (reason == FixReason::k_Movable && !isOverruled) {
            const FixReason kind = KindOf(design.partRefdes[p], design.partLibIds[p]);
            if (isKeepoutOwner[p]) {
                reason = FixReason::k_OwnsKeepout;
            } else if (!IsKindMoved(kind, job)) {
                reason = kind;
            }
        }
        m_reasons[p] = reason;
        if (reason == FixReason::k_Movable) {
            m_movable.push_back(p);
        }
    }
}

} // namespace perfboard::solvers
