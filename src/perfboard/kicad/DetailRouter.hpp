// DetailRouter (M7-T4, ADR-0020): KiCad's push-and-shove router (PNS) with no screen, on PNS's own copy of
// the board, so the board is not changed. Connections in (pairs of the model's pads), plain tracks out
// (TrackData, for BoardEditor::ImportTracks).
//
// Since Loom 2.0 (M7b-T8) Loom draws on its own copper (solvers::RouteCopper) and uses this class only for:
// - the fallback (kernel/LoomFallback.hpp): the copy is loaded with Loom's copper (LoadCopper), each
//   connection Loom left gets one try in shove mode along its plan (Draw), a try not kept is put back (Save,
//   Restore), and the copper is read back (CollectTracks);
// - the trace's look at what Loom left, on a copy with nothing drawn (kernel/LoomLook.hpp: Draw in
//   walk-around mode, along the plan and with none);
// - M7-T7's check that the routing facts are the sizes PNS draws with (GetSizesAt).
// The cross-check (LoomCrossCheck.hpp) makes its own copy.
//
// How:
// - PNS's copy is made once, when the DetailRouter is made, on our subclass of KiCad's screen-free
//   interface. The board's unlocked tracks, arcs and vias are held off the board's track list for the
//   length of that copy, and put back at once in their order, so PNS starts from the locked copper only.
// - A connection with no plan starts at its first pad, on Draw's layers in turn (by default F.Cu, then B.Cu),
//   and makes ROUTER::Finish's moves toward the named end pad (never ROUTER::Finish itself: it picks its own
//   end, B311). PNS never changes layer by itself, so there are no vias.
// - A planned one (M7-T11, the global router's path) starts on the plan's layer and passes its waypoints in
//   turn, each moved to the nearest place clear of other copper first; where the plan changes layer, a
//   through via goes there (as KiCad's router tool places one) and the new layer's sizes are read again. A
//   waypoint the route can't reach is passed over; a via it can't place, or a waypoint that would end the
//   route, drops the route.
// - A route that would break a pair of pads joined earlier (drawn, or found joined), leave a loose track end
//   or via, or break clearance is not kept: shove can lose a segment of a branching net (B312), and in shove
//   mode PNS checks only pads before it fixes a route (M7-T12 found a short so). The connection then tries
//   its next layer.
// - Widths come from the rules: while a DetailRouter lives, the board's track and via size choice is the
//   net classes', and a new track doesn't copy a connected one's width (put back when it goes).
// - Making one checks that KiCad's router never gives a new item a freed item's clearance (KiCad patch 0010,
//   PnsCacheCheck.hpp): without the patch the same board gave another route now and then (B333). It also
//   checks that a via taken out of the router's copy leaves its layers apart (patch 0011, PnsJointCheck.hpp;
//   B344: Restore takes vias out). Either missing throws core::EngineException k_Internal naming the patch.
// - PNS's clock limits are set out of the way (DrawLimits). Every Draw times each call into PNS, so
//   MayHaveHitTimeLimit says, at no cost, whether a call ran as long as a limit (M7-T12b, the user's Q1 a): a
//   limit's clock starts inside one call, so a shorter call can't reach it. When asked, the times they fired
//   are also counted from PNS's own messages (the user's M7-T2 answer Q4 a; tests and check runs only).
//
// One DetailRouter at a time in a process: KiCad's PNS router is a process-wide singleton (pns_router.cpp).
// Needs a running HeadlessProgram and a loaded board that outlives it; use it on the thread that loaded the
// board. Errors: core::EngineException (Zone B).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

enum class DrawMode : std::uint8_t {
    k_Walkaround, // go round what is in the way
    k_Shove,      // push earlier tracks aside (Loom 2.0: the fallback's tries)
};

// One place a planned route passes (M7-T11): the route reaches `at` on the layer it is on and goes on from
// there on `layer` (KiCad's number); another layer means a through via at `at`.
struct DrawWaypoint
{
    PointNm at;
    std::int32_t layer = 0;
};

// How far a planned waypoint may move to sit clear of other copper, at most (Loom asks for half a grid cell,
// 0.5 to 1 mm).
inline constexpr core::Nm k_maxSnapReach{10 * core::k_nmPerMm};

// One connection to draw: two pads of one net, by the model's pad index (ModelOrder.hpp: the board's pads in
// the model's order), from `from` to `to`. M7-T11, a plan from the global router: the layer to start on
// (`layer`, KiCad's number), the waypoints, and how far a waypoint may move to sit clear of other copper
// (`snapReach`). With no plan (`layer` -1) the connection tries Draw's layers in turn.
struct DrawConnection
{
    model::PadIndex from;
    model::PadIndex to;
    std::int32_t layer = -1;
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" so `{from, to}` needs no more (GCC's warning)
    std::vector<DrawWaypoint> waypoints{};
    core::Nm snapReach{}; // NOLINT(readability-redundant-member-init): "{}" for GCC, as in SessionTypes.hpp
};

enum class DrawOutcome : std::uint8_t {
    k_Drawn,      // a track joins the two pads, kept in PNS's copy
    k_Failed,     // PNS started but didn't get there on any layer (or only by breaking a joined pair)
    k_Joined,     // the two pads were already joined by copper: nothing to do
    k_NotStarted, // PNS refused to start on every layer both pads share
};

[[nodiscard]] const char* DrawOutcomeName(DrawOutcome outcome) noexcept;

struct DrawTry
{
    DrawOutcome outcome = DrawOutcome::k_Failed;
    std::int32_t layer = -1; // KiCad's layer it was drawn on, or -1
    double durationMs =
        0.0; // the whole try: PNS's calls and our checks (steady clock; never part of a result)
    double slowestCallMs =
        0.0; // the slowest single call into PNS in it (start, move, fix, layer, commit, stop)
    // Routes that got to the end but broke a joined pair, left a loose end or broke clearance, so were not
    // kept.
    std::int32_t droppedRoutes = 0;
    // M7-T11: a planned try; the vias in the route kept; waypoints the route couldn't reach, so passed over.
    bool isPlanned = false;
    std::int32_t vias = 0;
    std::int32_t passedWaypoints = 0;
    // M7-T12f: a planned try that followed its plan to the end but stopped with its head within k_nearEnd of
    // its end pad, so couldn't get in (Loom then draws it once more from its end, ReversedConnection).
    bool isStuckNearEnd = false;
};

// How near its end pad a stopped head counts as "stuck near the end" (M7-T12f's rule: 3 mm).
inline constexpr core::Nm k_nearEnd{3 * core::k_nmPerMm};

// M7-T12f: `connection` (a planned one: `layer` set) the other way round: from its `to` pad to its `from`
// pad, starting on the layer it would have ended on, through the same waypoints in the reverse order, each
// going on with the layer the route had before it. The same snap reach.
[[nodiscard]] DrawConnection ReversedConnection(const DrawConnection& connection);

// PNS's clock limits, and whether to count the times they fire. The limits' defaults are Loom's; tests lower
// them to see the count work.
struct DrawLimits
{
    // The walk-around's per cluster: off, as the shove's is (M7-T12h, BACKLOG B348; it was 10 s, the most
    // KiCad's settings allow, but Loom sets it straight, so it isn't held to that). A cluster's loop goes
    // through a fixed list of items, so a try still ends; it can only take longer.
    int clusterTimeoutMs = std::numeric_limits<int>::max();
    int shoveTimeLimitMs = std::numeric_limits<int>::max(); // the shove step's
    // Turns PNS's debug messages on, which costs 6-13 % of Loom's time (M7-T12b): tests and check runs only.
    bool isCountingTimeouts = false;
};

// What a piece of copper ran into, by the item KiCad's router holds for it (the cross-check's,
// LoomCrossCheck.hpp).
enum class HitKind : std::uint8_t {
    k_Pad,
    k_Hole, // a pad's or a via's hole
    k_Track,
    k_Arc,
    k_Via,
    k_Text,        // text on a copper layer (a footprint's too)
    k_DrawnCopper, // a drawn shape on a copper layer
    k_Edge,        // the board's outline (Edge.Cuts or Margin)
    k_Keepout,     // a rule area that keeps tracks or vias out
    k_Other,
};

// Inline (M7b-T7): the kernel's JSON names a cross-check's hits, and builds without KiCad (B144).
[[nodiscard]] inline const char* HitKindName(const HitKind kind) noexcept
{
    switch (kind) {
    case HitKind::k_Pad:
        return "pad";
    case HitKind::k_Hole:
        return "hole";
    case HitKind::k_Track:
        return "track";
    case HitKind::k_Arc:
        return "arc";
    case HitKind::k_Via:
        return "via";
    case HitKind::k_Text:
        return "text";
    case HitKind::k_DrawnCopper:
        return "drawn_copper";
    case HitKind::k_Edge:
        return "edge";
    case HitKind::k_Keepout:
        return "keepout";
    case HitKind::k_Other:
        return "other";
    }
    return "?";
}

// One item a piece of copper collided with (the cross-check's).
struct PieceHit
{
    HitKind kind = HitKind::k_Other;
    std::string name;             // a pad's (or a pad's hole's) "refdes.number"; empty otherwise
    std::string net;              // its net's name; empty for none
    bool isDrawn = false;         // copper Loom drew (not the board's own)
    PointNm at;                   // its anchor (a pad's or via's centre, a track's start)
    std::int64_t clearanceNm = 0; // the clearance KiCad's router's check asked between the two
    // How much closer than that the piece came (the clearance minus the gap between their shapes), if KiCad's
    // shapes could measure the gap.
    std::optional<std::int64_t> shortNm;

    bool operator==(const PieceHit&) const = default;
};

// The drawing as DetailRouter::Save keeps it (M7-T12c; Loom 2.0: for the fallback's tries not kept): a copy
// of every track, arc and via drawn so far, and the pairs joined. Only DetailRouter makes one (Save) and
// reads it (Restore), once.
class DrawSnapshot
{
public:
    ~DrawSnapshot();
    DrawSnapshot(const DrawSnapshot&) = delete;
    DrawSnapshot& operator=(const DrawSnapshot&) = delete;
    DrawSnapshot(DrawSnapshot&&) noexcept;
    DrawSnapshot& operator=(DrawSnapshot&&) noexcept;

private:
    friend class DetailRouter;
    DrawSnapshot();
    struct Items; // KiCad's items (DetailRouter.cpp)
    std::unique_ptr<Items> m_items;
};

class DetailRouter
{
public:
    // Makes PNS's copy of `board`. `existing` (M7b-T11): k_Clear, the copy holds the board's locked copper
    // only (its unlocked copper is held off while PNS copies it); k_Keep, it holds all of the board's copper.
    // Throws core::EngineException: k_InvalidArgument (k_RipUp: Loom never rips up the board's tracks,
    // BACKLOG B369), k_Conflict (another DetailRouter lives), k_Internal (KiCad failed, or KiCad patch 0010
    // or 0011 is missing: PnsCacheCheck.hpp, PnsJointCheck.hpp).
    DetailRouter(BOARD& board, ExistingTracks existing, const DrawLimits& limits = {});
    ~DetailRouter();

    DetailRouter(const DetailRouter&) = delete;
    DetailRouter& operator=(const DetailRouter&) = delete;
    DetailRouter(DetailRouter&&) = delete;
    DetailRouter& operator=(DetailRouter&&) = delete;

    // Tries each connection in order and returns one DrawTry per connection. A connection with no plan starts
    // on the first of `layers` its two pads share, then the next (M7-T5: the route job's allowed layers;
    // empty: F.Cu, then B.Cu); a planned one follows its plan (M7-T11). Every connection and layer is checked
    // first (both pads exist, differ and are on the same net, which isn't "no net"; each layer, the plan's
    // included, is one of the board's copper layers; the snap reach 0 to k_maxSnapReach; each waypoint, moved
    // by it, within BoardEditor::k_maxReachNm); a bad one draws nothing: core::EngineException
    // k_InvalidArgument, naming it. Can be called again (the fallback's tries): the copper drawn so far stays
    // in PNS's copy. If KiCad fails part-way (k_Internal), the copper drawn before stays and the route under
    // way is dropped.
    [[nodiscard]] std::vector<DrawTry> Draw(std::span<const DrawConnection> connections, DrawMode mode,
                                            std::span<const std::int32_t> layers = {});

    // Every track, arc and via drawn so far, as plain data, sorted (the same in every process): ImportTracks
    // takes it in that order.
    [[nodiscard]] std::vector<TrackData> CollectTracks() const;

    // M7b-T8 (the M7b plan's rule for T6 to T10, point 7: the fallback): puts a route's pieces into PNS's
    // copy as drawn copper, as they are and in their order, with no check and no drawing by PNS: Loom's own
    // copper (solvers::RouteCopper), already checked by Loom, so that Draw can then try what Loom left,
    // around it or shoving it. A piece that is there already goes in again. Joined pairs aren't looked at:
    // after a Draw the caller checks what is still joined on its own copper. core::EngineException
    // k_InvalidArgument for a piece on a net or a layer the board hasn't, or a track whose ends meet (the
    // pieces before it stay in). L1-V2: a piece marked `isLocked` goes in locked (PNS::MK_LOCKED), so a shove
    // never moves it (Loom's power and ground joins).
    void LoadCopper(std::span<const TrackData> tracks);

    // The drawing so far, to put back with Restore.
    [[nodiscard]] DrawSnapshot Save();

    // Takes out everything drawn and puts back what `saved` holds, in the order it was drawn, with its joined
    // pairs: CollectTracks then gives what it gave when `saved` was taken.
    void Restore(DrawSnapshot saved);

    // The sizes Draw starts a route with at `pad` on `layer` (PnsHeadless.hpp's ImportSizesAt, with the net
    // classes' values): M7-T7's check that the routing facts are what Loom draws with. Nothing if PNS has no
    // item for the pad (a pad on no copper layer: no route starts there). Throws core::EngineException
    // k_InvalidArgument for a pad or a layer Draw would refuse.
    [[nodiscard]] std::optional<model::NetSizes> GetSizesAt(model::PadIndex pad, std::int32_t layer);

    // True if a call into PNS (in any Draw so far) ran as long as one of the clock limits, so a limit may
    // have fired and changed a route (M7-T12b). PNS starts each limit's clock inside one call (the
    // walk-around's per cluster, the shove step's at its start), so a call that ends sooner can't reach it:
    // false is certain. (KiCad's shove clock reads the wall clock: a clock change bigger than its limit could
    // also fire it; Loom's is 24 days.)
    [[nodiscard]] bool MayHaveHitTimeLimit() const noexcept;

    [[nodiscard]] double GetSyncMs() const noexcept;                // making PNS's copy
    [[nodiscard]] std::int64_t GetClusterTimeouts() const noexcept; // -1 if not counted
    [[nodiscard]] std::int64_t GetShoveTimeouts() const noexcept;   // -1 if not counted

private:
    struct State; // KiCad's router, our interface, the settings put back at the end (DetailRouter.cpp)
    std::unique_ptr<State> m_state;
};

} // namespace perfboard::kicad
