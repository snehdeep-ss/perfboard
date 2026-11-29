// ReturnPath (M5-T16): where a signal's return current can't flow straight back under it. An estimate from
// the copper's geometry (model::Copper, M5-T15), not a field solver: docs/design/physics-estimates.md says
// what it sees, where each number comes from, and what it does not see. No KiCad.
//
// A signal's fast return current flows in the plane next to it, right under the track. Two things force it
// out of its way, and each makes a bigger loop (more emission, more crosstalk):
// 1. **A gap under the track** (FindReturnPathProblems' `gaps`): the track's centre line runs over no plane
//    fill on its reference layers, the plane-layer neighbours of its own layer in the stack. Kinds:
//    - `split`: two of its ends lie over two different nets of one plane layer: always reported;
//    - `void`: a hole in the plane (fill found both ways along the plane's edge where the track leaves it):
//      reported if the way round (the shorter of the two reaches) is longer than the band and longer than the
//      crossing itself (that second clause is our own choice: heuristic), so a slot crossed across (also at a
//      slant) is, and a via's clearance hole or a small cut-out is not;
//    - `off-plane`: open to the plane's edge on one side: if the track leaves the plane and ends off it,
//      reported when the part off the plane is longer than the band; else when the other side's reach is
//      beyond the band; open on both: always.
//    The **band**: 90 % of the return current flows within ±tan(0.45 π)·h of the track (the share within ±x
//    is (2/π)·arctan(x/h), Johnson and Graham's density integrated; h is the height to the plane).
// 2. **A layer change with no return near** (`layerChanges`): a signal via between two layers that share no
//    plane, with no via (or plated through pad) of the plane net joining the two reference planes within
//    k_returnReachNm (two different plane nets: no capacitor between them with a pad that near).
//
// Which nets: `signal` by NetRoles. `unknown` nets are listed, not checked; ground and power nets are the
// planes. Which signals are fast the board doesn't say: each finding carries a "likely fast" flag from the
// net's name and class (heuristic).

#pragma once

#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::analysis {

// tan(0.45 π): the half width of the band that carries 90 % of the return current, in heights to the plane.
inline constexpr double k_band90PerHeight = 6.313751514675043;

// How near a return via must be to a signal via that changes reference planes: 200 mils, centre to centre
// (TI SPRAAR7J, High-Speed Interface Layout Guidelines, §2.4, p. 8). Used for a capacitor's pad too, which
// the source gives no number for (heuristic).
inline constexpr core::Nm k_returnReachNm{5'080'000};

enum class GapKind : std::uint8_t { k_Split, k_Void, k_OffPlane };

// "split", "void", "off-plane".
[[nodiscard]] std::string_view GapKindName(GapKind kind) noexcept;

// Whether a net is likely fast, and why (its name or class names a clock, a bus or a fast interface): a
// heuristic. Nothing: no name says so.
[[nodiscard]] std::optional<std::string> LikelyFastReason(const model::Board& board, model::NetIndex net);

// How much clearance round a via of the track's own net a far plane may have cut and still count as under the
// stretch (FarPlane): KiCad's usual clearances are 0.1 to 0.5 mm; heuristic.
inline constexpr core::Nm k_viaClearanceAllowanceNm{500'000};

// A ground or power plane farther than the track's neighbour layer (on the same side, beyond it) whose fill
// lies under a whole gap stretch. The return may run there; whether it can get there (a via or a capacitor
// near each end) is not judged.
struct FarPlane
{
    std::int32_t layer = 0;
    model::NetIndex net;
    core::Nm heightNm; // from the track's layer

    bool operator==(const FarPlane&) const = default;
};

// One stretch of a signal track with no plane under its centre line.
struct GapCrossing
{
    model::NetIndex net;
    std::int32_t layer = 0;                    // the track's
    std::vector<std::int32_t> referenceLayers; // its plane-layer neighbours, nearest first
    core::Nm heightNm;                         // to the nearest of them
    core::Nm bandNm;                           // k_band90PerHeight × the height, rounded
    GapKind kind = GapKind::k_Void;
    model::Point start; // the stretch's two ends along the track (sorted)
    model::Point end;
    model::Point middle; // where the reaches are measured from
    core::Nm lengthNm;   // along the track's centre line
    // From `middle` to the first plane fill each way along the plane's edge where the track leaves the plane
    // (with no plane at either end: at right angles to the track); nothing: none that way.
    std::optional<core::Nm> reachLeftNm;
    std::optional<core::Nm> reachRightNm;
    // The plane nets at its ends (each end with plane fill next to it, in order; none at a track's end).
    std::vector<model::NetIndex> planeNets;
    // How far the return current must go out of its way: the shorter reach (a void), the closed side's (an
    // edge); nothing: no way round in the plane (a split, or open both ways).
    std::optional<core::Nm> wayRoundNm;
    // `off-plane` and `void` only: the nearest farther plane under the whole stretch, if any. Named, not
    // judged.
    std::optional<FarPlane> farPlane;
    std::optional<std::string> likelyFast;
    std::string reason;

    bool operator==(const GapCrossing&) const = default;
};

// A signal via between two layers with no plane in common and no return near.
struct LayerChange
{
    model::NetIndex net;
    model::Point at;
    std::int32_t fromLayer = 0; // the upper of the two in the stack
    std::int32_t toLayer = 0;
    std::int32_t fromReference = 0; // the nearest plane layer next to each, with a plane fill near the via
    std::int32_t toReference = 0;
    model::NetIndex fromPlaneNet;
    model::NetIndex toPlaneNet;
    // The nearest via or capacitor that would close it (anywhere on the board); nothing: none at all.
    std::optional<core::Nm> nearestReturnNm;
    std::optional<std::string> likelyFast;
    std::string reason;

    bool operator==(const LayerChange&) const = default;
};

struct ReturnPathResult
{
    std::vector<GapCrossing> gaps;         // worst first: no way round, then the longest way round
    std::vector<LayerChange> layerChanges; // worst first: no return at all, then the farthest
    std::size_t signalPieces = 0;          // straight pieces of signal tracks checked
    std::size_t piecesWithNoPlane = 0;     // ... not checked: no plane layer next to theirs
    std::size_t signalViasChanging = 0;    // signal vias with tracks on two or more layers
    std::size_t viasWithNoPlaneNear = 0;   // ... not checked: a layer with no plane fill within reach
    std::vector<std::string> unknownNets;  // nets NetRoles can't place, with tracks: not checked
    bool hasTracks = false;                // false: the board has no tracks, so nothing was checked
    bool isStackupAssumed = false;         // the heights are KiCad's default stackup's
    bool areFillsStale = false;            // the fills were made for another placement
    // Zones on ground or power nets (not teardrops) with no fill at all: never filled, or filled to nothing.
    // Under them the check sees no plane, so a board whose pours were never filled can't be judged.
    std::size_t planeZonesUnfilled = 0;

    bool operator==(const ReturnPathResult&) const = default;
};

// Both checks on the board's copper. `roles`: FindNetRoles(board).
[[nodiscard]] ReturnPathResult FindReturnPathProblems(const model::Board& board, const model::Copper& copper,
                                                      std::span<const NetRoleInfo> roles);

} // namespace perfboard::analysis
