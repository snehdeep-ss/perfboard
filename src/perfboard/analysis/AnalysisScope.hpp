// AnalysisScope (M5-T18): which findings of the three physics estimates (power loops, return paths, tracks
// too thin) an Analyze call keeps, when it asks for a region or names parts and nets, and the return path's
// order for the caller (likely fast first, the others summed). Plain C++ on the model and the copper: no
// KiCad. The proto's AnalyzeRequest says the same rules for the caller.
//
// The rules, and why each is so:
// - **Full:** everything, in each check's own order. The lists then equal what `hello` prints.
// - **Region** (board axes, edges included): the place each finding is about.
//   - a loop (hot or decoupling): one of its pads' centres lies in the region (the chip's switch, input and
//     ground pins, the capacitor's two pads, the inductor's pads), or one of its two straight lines
//     (capacitor + to the chip's pin, the chip's ground pin to capacitor -) meets it. A loop is pads joined
//     by straight lines, so that is where it is;
//   - a return-path gap: its stretch meets the region, read as the two straight lines start-middle-end (a
//     stretch that bends between them is read straight there); a layer change: its via lies in the region;
//   - a too-thin check (one net on one layer): one of that net's tracks on that layer meets the region (a
//     segment, or a straight piece of an arc's polyline). The verdict is about the net's narrowest track
//     there, so a net whose copper passes through the region is one the caller sees there;
//   - a net with tracks and no current: one of its tracks meets the region; a switch node: one of its net's
//     tracks does, or one of its pads lies in the region.
// - **Items** (parts and nets named): a finding is named when one of its parts or nets is.
//   - a loop: its chip, its capacitor or an inductor of its switch net; or its switch, input or ground net (a
//     ground net names every loop on it: what the caller asked for);
//   - a gap: its net, a plane net at its ends or its far plane's net; a layer change: its net or either plane
//     net; a too-thin check, a net with no current, a switch node: its net; for each of these, a named part
//     names the nets it has a pad on (the signals and supplies of a part).
//   - the return path lists in full what is named by its own net (or a part with a pad on it). A finding kept
//     only because a plane net is named (naming GND keeps every gap over a GND plane) is listed only when its
//     net is likely fast, as in a full scope; the others are counted in the slow sums, not listed (B813:
//     naming a ground net must not flood the answer).
// What the request itself holds (given names not on the board, given twice, with no tracks) and the board's
// own counts (pieces checked, unknown nets, the stackup) are kept whole: they are not findings of a place.

#pragma once

#include "perfboard/analysis/PowerLoops.hpp"
#include "perfboard/analysis/ReturnPath.hpp"
#include "perfboard/analysis/TooThin.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"
#include "perfboard/model/Geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace perfboard::analysis {

struct AnalysisScope
{
    enum class Kind : std::uint8_t { k_Full, k_Region, k_Items };
    Kind kind = Kind::k_Full;
    model::Box region;                // k_Region: board axes, nm, min at most max, edges included
    std::vector<std::uint32_t> parts; // k_Items: part indices, sorted, each once
    std::vector<std::uint32_t> nets;  // k_Items: net indices, sorted, each once

    bool operator==(const AnalysisScope&) const = default;
};

// One name of an items scope, as the caller gives it.
struct ScopeName
{
    enum class Kind : std::uint8_t {
        k_Part,   // a refdes (every part that has it) or a part's unique name
        k_PartId, // a part's KiCad item ID
        k_Net,    // a net's name
    };
    Kind kind = Kind::k_Part;
    std::string name;
};

// An items scope from names. `unknown`: the names the board hasn't, in the given order (each once).
struct ResolvedScope
{
    AnalysisScope scope;
    std::vector<std::string> unknown;
};
[[nodiscard]] ResolvedScope ResolveItems(const model::Board& board, std::span<const ScopeName> names);

// Whether the straight line from `a` to `b` (both ends included) meets `box` (edges included). Exact: integer
// cross products in 128 bits.
[[nodiscard]] bool SegmentMeetsBox(model::Point a, model::Point b, const model::Box& box) noexcept;

// The power loops in the scope. Every list keeps its order; the totals are of what is kept. `keptHot`: the
// index in `all.hotSpecs` of each hot loop kept, in order (MeasureSwitchNodeTracks' order is the same).
struct ScopedPowerLoops
{
    PowerLoopsResult loops;
    std::vector<std::size_t> keptHot;
    std::size_t leftOut = 0; // hot and decoupling loops the scope left out
};
[[nodiscard]] ScopedPowerLoops ScopePowerLoops(const model::Board& board, const PowerLoopsResult& all,
                                               const AnalysisScope& scope);

// The return-path findings in the scope, the likely fast first (each group in the check's order, worst
// first), and the others only counted unless `shouldListSlow` or the scope names them by their own net (or a
// part with a pad on it). The board's own counts are kept as they are.
struct ScopedReturnPath
{
    ReturnPathResult result;
    std::size_t leftOut = 0;     // gaps and layer changes outside the scope
    std::size_t gapsInScope = 0; // listed or not
    std::size_t changesInScope = 0;
    std::size_t gapsWithFarPlane = 0; // of the gaps in the scope, listed or not
    std::size_t slowGapsNotListed = 0;
    std::size_t slowChangesNotListed = 0;
};
[[nodiscard]] ScopedReturnPath ScopeReturnPath(const model::Board& board, ReturnPathResult all,
                                               const AnalysisScope& scope, bool shouldListSlow);

// The too-thin checks, the nets with no current and the switch nodes in the scope; the counts are of what is
// kept. `switchNodes`: MeasureSwitchNodeTracks's.
struct ScopedTooThin
{
    TooThinResult result;
    std::vector<SwitchNodeTracks> switchNodes;
    std::size_t leftOut = 0; // checks (a net on a layer) outside the scope only: the nets with no current and
                             // the switch nodes it left out are not counted
};
[[nodiscard]] ScopedTooThin ScopeTooThin(const model::Board& board, const model::Copper& copper,
                                         TooThinResult all, std::vector<SwitchNodeTracks> switchNodes,
                                         const AnalysisScope& scope);

} // namespace perfboard::analysis
