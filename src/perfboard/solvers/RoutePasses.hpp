// RoutePasses (M7b-T8; ADR-0020 point 13; the M7b plan's "The rule for T6 to T10", points 3 to 6): Loom's
// drawing on its own copper, with no KiCad: the first pass, the passes and the via clean-up. Until Loom 2.0
// KiCad's router drew the first pass and a shove retry, and the passes ran on its copy of the board
// (Loom 1.0's kernel::LoomSearch, gone since); here our own search finds every path and the copper lives in
// solvers::RouteCopper.
//
// - The first pass: every connection once, in the plan's order, other nets' copper as walls, in a window of
//   2 mm round its planned way; if that holds no path, in the 10 mm window. What it can't draw is left for
//   the passes.
// - A pass: the connections still left, in the plan's order, each searched in the 10 mm window. Going through
//   another net's piece costs 5 mm of track times the pass number, plus (since M7b-T14's tuning round: 0;
//   before it, Loom 1.0's 5 mm) for each earlier time that net's copper was taken out. Up to 10 passes; 3 in
//   a row that join no more than the best so far end them; the best drawing is kept (the store is put back
//   to it).
// - A try: the path's copper is worked out (RoutePieces.hpp). In a pass, the other nets' pieces it would run
//   into are taken out, with what they leave loose. In the first pass nothing may be in its way. Then the
//   copper is written. The try is kept if none of its pieces is loose and its two pads are joined; if not,
//   the store is put back exactly. A kept try's take-outs open other connections again: they join the end of
//   the pass's list (once a pass).
// - The exact check (the rule's point 3): a path whose copper fails it is refused: counted, and the search
//   runs again with the lines of the pieces that failed closed to that connection, up to 3 refusals a try: a
//   piece that failed against a wall for the rest of the route, one that failed against copper (another
//   net's piece, or a via of its own net) for that try only, since that copper can be gone later. Here the
//   check is against the store's copper (first pass: any other net's piece too near; always: a via's hole too
//   near a via of its own net) and, through PassWalls, against the board's fixed walls.
// - The via clean-up, after the passes: for each joined connection whose own copper has a via, that copper is
//   taken out and a path with no via is searched on one layer, passing nothing, from and to anywhere on the
//   copper still joined to its pads; it stays if the connection's chain then has fewer vias, is at most a
//   via's price longer for each via saved, and every connection of its net is still joined. If not, the
//   store is put back exactly.
// - The memory of crowded places (M7b-T12, the M7b plan's "T12 rule, part 1"; PlaceMemory.hpp): each time a
//   kept try of a pass takes copper out, the place where the new copper and each piece in its way were
//   nearest is remembered (the map's cell there, and each cell within k_memoryReachNm of the spot). A pass's
//   search then pays the memory's price for each such time, on top of a piece's price, where it enters
//   another net's copper. So two nets that keep taking each other out of one narrow place stop: one of them
//   finds another way cheaper. The first pass and the via clean-up see walls and never pay it. The memory is
//   the route's: no put back of the store takes it back.
// - Drawn again at once (M7b-T12, the M7b plan's "T12 rule, part 2", A; RoutePassesLayAgain.cpp): right after
//   a kept try of a pass, each connection its take-out opened gets one try to be drawn again: in the passes'
//   window round the way its copper ran before, every other net's copper a wall, nothing taken out. It is
//   kept if its pads are joined with no more vias than before; if not, it waits for its turn in the pass as
//   before. In a count on One-Air-Max 44.5 % of the opened connections fit again this way.
// - The via clean-up has only its plain try. (M7b-T12 gave it a second, "negotiated" try that could move
//   other nets' copper; M7b-T13 measured it too slow for what it saved and took it out: the M7b plan's
//   "T13 rule", point 9, and the user's Q22 b.)
// - Join anywhere (M7b-T10, the rule's point 9): a search for a connection may start on any copper already
//   joined to its first pad and end on any copper joined to its last (PathQuery::joined); the work list stays
//   the pad-to-pad tree. A path that starts or ends on copper has no leg to that pad.
// - A pad no track can end at (BACKLOG B399): every path to a pad ends with a leg at the pad's centre point.
//   Before a try searches, that spot is checked for a track of the net's width: if a wall is too near on
//   every layer of the pad, the connection has no access (TryOutcome::k_NoAccess, counted at the end if it is
//   still open); if only another net's copper is too near, the first pass runs no search for it
//   (TryOutcome::k_PadCrowded) and leaves it to the passes, which may take that copper out. Without this the
//   search found a path three times and the exact check refused its leg three times. A pad that already has
//   copper joined to it is not checked: a path may end on that copper instead (join anywhere). The via
//   clean-up has no such check.
// - "Joined" is always read from the store, never from a try's outcome: one path can join another
//   connection's pads by chance.
// - The same route every time: the plan's order, the store's order of making, whole-number costs, and work
//   capped by counts, never by a clock. `shouldStop` is asked between tries; if it says yes the passes end
//   there with the best so far (a stop for time: the caller decides what that means).
//
// The board, the facts, the store and the job must outlive it.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/NetTrees.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/PlaceMemory.hpp"
#include "perfboard/solvers/RouteCopper.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

// The rule's numbers. The passes' are Loom 1.0's, the first pass's window is the rule's
// point 5.
inline constexpr std::int32_t k_passCount = 10;
inline constexpr std::int32_t k_passesWithoutGain = 3;
inline constexpr std::int64_t k_passReachNm = 10'000'000;     // a pass's window
inline constexpr std::int64_t k_firstPassReachNm = 2'000'000; // the first pass's first window
inline constexpr std::int64_t k_passPriceNm = 5'000'000;      // times the pass number
inline constexpr std::int64_t k_passTakeOutPriceNm = 0;       // times that net's earlier take-outs (M7b-T14)
inline constexpr std::int32_t k_refusalsPerTry = 3;
// M7b-T12 (the rule's part 1, points 2 and 4), written before any run: the memory's price for each time
// copper was taken out in a place, and how far from a take-out's spot the map's cells rise.
inline constexpr std::int64_t k_memoryPriceNm = 5'000'000;
inline constexpr std::int64_t k_memoryReachNm = 500'000;

// What to route: the work list (pad to pad), which of it the layers leave a way, the plan's order, each
// connection's planned way (empty: no plan), the job's layers (bit i: the facts' copper layer i), the
// search's price of a via, and the passes' three prices (M7b-T12: the tuning round sets them; none below 0).
struct PassJob
{
    std::span<const Connection> connections;
    std::span<const std::uint8_t> isTried;           // by connection
    std::span<const std::uint32_t> order;            // every connection once, the plan's order
    std::span<const std::vector<model::Point>> ways; // by connection
    std::uint64_t layers = 0;
    std::int64_t viaCostNm = k_viaCostNm;
    // The board's fixed walls as KiCad's router holds them (model/RoutingWalls.hpp), for every search's
    // marking (PathQuery::walls). Null: the searches mark from the model's boxes, as before M7b.
    const model::RoutingWalls* walls = nullptr;
    // M7b-T12: the passes' prices, in nm of track (last here, so a job written as a list needn't name them).
    std::int64_t passPriceNm = k_passPriceNm;           // times the pass number
    std::int64_t takeOutPriceNm = k_passTakeOutPriceNm; // times that net's earlier take-outs
    std::int64_t memoryPriceNm = k_memoryPriceNm;       // times the place's earlier take-outs (0: no memory)
};

// The board's fixed walls, for the exact check (M7b-T7's shapes behind it): whether a piece of copper keeps
// its clearances from them. None given: every piece passes.
class PassWalls
{
public:
    PassWalls() = default;
    PassWalls(const PassWalls&) = delete;
    PassWalls& operator=(const PassWalls&) = delete;
    PassWalls(PassWalls&&) = delete;
    PassWalls& operator=(PassWalls&&) = delete;
    virtual ~PassWalls() = default;

    [[nodiscard]] virtual bool IsClear(const SearchCopper& piece) const = 0;
};

// How a try ended, for whoever watches (PassObserver).
enum class TryOutcome : std::uint8_t {
    k_JoinedBefore, // copper an earlier try wrote joins its pads already
    k_NoPath,       // a search ran and the window holds no path
    k_Refused,      // the exact check refused its path as often as a try may be refused
    k_NotKept,      // written, but a piece was loose or the pads weren't joined: put back
    k_Kept,
    // BACKLOG B399: a wall stands so near one of its pads' centre points that no track of its net's width
    // can end at that point on any of the pad's layers (a fine-pitch pin beside another net's pad, say). No
    // search is run: no path could be written, since every path to a pad ends at its centre point.
    k_NoAccess,
    // The same, but only another net's copper in the store is too near, and only in the first pass: no
    // search is run, and the connection is left to the passes, which may take that copper out.
    k_PadCrowded,
    // M7b-T12: a connection a take-out just opened, drawn again at once (or not: it waits for its turn).
    k_LaidAgain,
    k_NotLaidAgain,
};

// The pass a via clean-up try is told with (PassTry::pass).
inline constexpr std::int32_t k_cleanUpPass = -1;

// Which move a try was (M7b-T13, for the trace): `pass` alone can't tell them, since a connection drawn again
// at once is told with the pass of the try that opened it. A thermal repair's tries are not marked apart:
// they are told by the moves they make (the trace's `stage` line says a repair runs).
enum class TryMove : std::uint8_t {
    k_FirstPass, // the first pass's try
    k_Pass,      // a pass's try
    k_LayAgain,  // drawn again at once, after a kept try of a pass opened it
    k_CleanUp,   // the via clean-up's try
};

// One try, as a watcher is told of it: the connection, the pass (0: the first pass; -1: the via clean-up),
// the move, how it ended, its last path's cost and vias (0 with no path), how often the exact check refused
// a path in it, the nets a kept try took copper out of, and (M7c, BACKLOG B438) the pieces a try that set
// copper (kept, or drawn again at once) wrote into the store: their numbers, which hold while the watcher is
// called (empty for any other try; the halves of a track split where the path joins it are not among them,
// since they are old copper under new numbers). `vias` is only the found path's: a path may start and end on
// copper already joined to its pads, so the vias it wrote can be fewer, and old ones stay.
struct PassTry
{
    std::uint32_t connection = 0;
    std::int32_t pass = 0;
    TryMove move = TryMove::k_FirstPass;
    TryOutcome outcome = TryOutcome::k_NoPath;
    std::int64_t costNm = 0;
    std::int32_t vias = 0;
    std::int32_t refusals = 0;
    std::span<const std::uint32_t> takenOutNets;
    std::span<const PieceId> written;
};

// Why the exact check refused a piece.
enum class RefusalReason : std::uint8_t {
    k_Walls, // too near one of the board's fixed walls (PassWalls)
    // In the first pass, the clean-up or drawn again at once: too near another net's piece.
    k_Copper,
    k_OwnVia, // a new via's hole too near a via of its own net
};

// One piece of a refused path that fails the exact check by itself, as a watcher is told of it: the
// connection, the pass and the move (as in PassTry), why, the piece, and for k_Copper the other nets' pieces
// it is too near. `tooNear` holds only while the watcher is called.
struct PassRefusal
{
    std::uint32_t connection = 0;
    std::int32_t pass = 0;
    TryMove move = TryMove::k_FirstPass;
    RefusalReason reason = RefusalReason::k_Walls;
    SearchCopper piece;
    std::span<const SearchCopper> tooNear;
};

// Told of every try as it ends, and of every piece the exact check refused (Loom's trace). It may only read.
class PassObserver
{
public:
    PassObserver() = default;
    PassObserver(const PassObserver&) = delete;
    PassObserver& operator=(const PassObserver&) = delete;
    PassObserver(PassObserver&&) = delete;
    PassObserver& operator=(PassObserver&&) = delete;
    virtual ~PassObserver() = default;

    virtual void OnTry(const PassTry& ended) = 0;
    virtual void OnRefusal(const PassRefusal& refused) = 0;
};

// The exact check against the board's walls as plain shapes (solvers/WallShapes.hpp's WallHitsOf): a piece is
// clear if it comes too close to none of them.
class ShapeWalls final : public PassWalls
{
public:
    // Both must outlive it.
    ShapeWalls(const model::RoutingWalls& walls, const model::RoutingFacts& facts) noexcept
        : m_walls(&walls), m_facts(&facts)
    {
    }

    [[nodiscard]] bool IsClear(const SearchCopper& piece) const override;

private:
    const model::RoutingWalls* m_walls; // never null
    const model::RoutingFacts* m_facts;
};

struct PassCounts
{
    std::int64_t drawnFirst = 0; // connections joined when the first pass ended
    // More joined when the passes ended (the best drawing). After a repair (RunRepair): with its net change.
    std::int64_t drawnInPasses = 0;
    std::int32_t passes = 0;
    std::int64_t tries = 0; // paths found and tried, the first pass's too
    std::int64_t kept = 0;
    std::int64_t searches = 0;
    std::int64_t ownCheckRefused = 0; // paths the exact check refused
    // Of those, by what refused them (a path refused for more than one reason counts for the first here):
    std::int64_t refusedByWalls = 0;  // a piece too near one of the board's fixed walls (PassWalls)
    std::int64_t refusedByCopper = 0; // where copper is a wall (IsRefused): too near another net's piece
    std::int64_t refusedByOwnVia = 0; // a new via's hole too near a via of its own net
    std::int64_t viasCleaned = 0;     // vias fewer after the clean-up
    // M7b-T12: connections a pass's take-out opened that got a try to be drawn again at once, and those
    // drawn again.
    std::int64_t layAgainTries = 0;
    std::int64_t laidAgain = 0;
    bool isFirstPassDone = false; // the first pass tried every connection
    bool isCutShort = false;      // `shouldStop` ended the work early
};

class RoutePasses
{
public:
    RoutePasses(const model::Board& board, const model::RoutingFacts& facts, RouteCopper& store,
                const PassJob& job, const PassWalls* walls = nullptr);

    // A watcher for the tries (null: none). It must outlive the runs.
    void SetObserver(PassObserver* observer) noexcept { m_observer = observer; }

    // The three steps, in this order; each says whether it ran to its end (false: `shouldStop` said yes).
    // Connections that copper in the store joins already are done before the first one starts. RunPasses ends
    // with the best drawing put back, also when it is stopped.
    [[nodiscard]] bool RunFirstPass(const std::function<bool()>& shouldStop);
    [[nodiscard]] bool RunPasses(const std::function<bool()>& shouldStop);
    [[nodiscard]] bool RunCleanUp(const std::function<bool()>& shouldStop);

    // All three; a step that is stopped ends the work (PassCounts::isCutShort).
    void Run(const std::function<bool()>& shouldStop);

    // What RunRepair took out, and what became of the connections that opened.
    struct RepairCounts
    {
        std::int64_t piecesTakenOut = 0; // pieces too near a new wall, and what they left loose
        // Connections joined before that this opened: by what it took out, or by a try of its own.
        std::int64_t connectionsOpened = 0;
        std::int64_t connectionsLeftOpen = 0; // of those, not joined when the repair ended
        // L1-V2 (B693's count, for the trace only): the connections the take-out itself opened, and of all
        // that opened those not joined when the repair ended (both ascending).
        std::vector<std::uint32_t> takenOut;
        std::vector<std::uint32_t> lost;
    };
    // M7b-T10b (the thermal repair, the M7b plan's T10b rule, point 4): `newWalls` are walls that were just
    // added behind PassWalls and the job's walls (the rings round starved pads). Every piece in the store
    // that comes too near one of them is taken out, with what that leaves loose. The connections that opened
    // are drawn again: each tried once as the first pass tries (other nets' copper as walls), then passes
    // over those still open (and what their tries open), then the via clean-up for them. Nothing else is
    // touched: with nothing too near a new wall, nothing at all. Whether it ran to its end (false:
    // `shouldStop` said yes; asked first, before anything is taken out). The tries and searches go on
    // counting in PassCounts; its passes don't (they stay the route's own). The passes' gain
    // (PassCounts::drawnInPasses) takes the repair's net change, so the counts still add up to what is
    // joined: it falls by one for each connection a repair leaves open, and can so go below 0.
    [[nodiscard]] bool RunRepair(const std::function<bool()>& shouldStop, const PassWalls& newWalls,
                                 RepairCounts& counts);
    // Of all the connections any repair opened (by what it took out, or by a try of its own): those not
    // joined now.
    [[nodiscard]] std::int64_t GetRepairLeft() const noexcept;

    // The tried connections not joined now, ascending.
    [[nodiscard]] std::vector<std::uint32_t> GetLeft() const;
    [[nodiscard]] const PassCounts& GetCounts() const noexcept { return m_counts; }
    // Of the connections not joined now: those with a bare pad (no copper on it) at whose centre point no
    // track of their net's width can end, for a wall (TryOutcome::k_NoAccess).
    [[nodiscard]] std::int64_t GetNoAccess() const noexcept;
    // The time spent inside the searches so far, added up (M7b-T9, BACKLOG B396): a steady clock round each
    // one, for the route's times only. No count or choice reads it.
    [[nodiscard]] double GetSearchMs() const noexcept { return m_searchMs; }
    // The memory of crowded places as it stands (M7b-T12).
    [[nodiscard]] const PlaceMemory& GetMemoryConst() const noexcept { return m_memory; }

private:
    [[nodiscard]] std::vector<std::uint32_t> InOrder(std::vector<std::uint32_t> some) const;
    [[nodiscard]] std::vector<std::int64_t> Prices(model::NetIndex net, std::int32_t pass) const;
    [[nodiscard]] std::vector<std::uint8_t> JoinMarks(const Connection& pads) const;
    [[nodiscard]] std::optional<FoundPath> Search(std::uint32_t c, std::int32_t pass, std::int64_t reachNm,
                                                  std::uint64_t layers, std::span<const SearchCopper> closed);
    // What one search asks: the connection, the window (its reach round `way`), the layers, and the lines
    // closed to it.
    struct Ask
    {
        std::uint32_t connection = 0;
        std::int64_t reachNm = 0;
        std::uint64_t layers = 0;
        std::span<const model::Point> way;
        std::span<const SearchCopper> closed;
    };
    // The search for `ask` with one price for each piece of the store's list, and the memory to pay (null:
    // none).
    [[nodiscard]] std::optional<FoundPath> Find(const Ask& ask, std::span<const std::int64_t> prices,
                                                const PlaceMemory* memory);
    // M7b-T12, drawn again at once (RoutePassesLayAgain.cpp): the way a connection's copper ran before a
    // take-out, with its vias.
    struct OldWay
    {
        std::uint32_t connection = 0;
        std::vector<model::Point> way;
        std::int32_t vias = 0;
    };
    [[nodiscard]] std::vector<OldWay> OldWaysOf(const std::vector<PieceId>& inWay) const;
    // What a watcher is told a try was: its pass and its move (PassTry).
    struct TryMark
    {
        std::int32_t pass = 0;
        TryMove move = TryMove::k_FirstPass;
    };
    // A try of the first pass (pass 0) or of a pass.
    [[nodiscard]] static TryMark PassMark(std::int32_t pass) noexcept
    {
        return {pass, pass == 0 ? TryMove::k_FirstPass : TryMove::k_Pass};
    }
    // A try of the via clean-up.
    [[nodiscard]] static TryMark PlainCleanUpMark() noexcept { return {k_cleanUpPass, TryMove::k_CleanUp}; }
    // `told`: the pass of the try that opened the connection, with k_LayAgain.
    [[nodiscard]] bool LayAgain(const OldWay& old, TryMark told);
    void LayOpenedAgain(std::vector<std::uint32_t>& opened, std::span<const OldWay> old, std::int32_t pass);
    // Whether the exact check refuses `pieces`; if so, the refusal is counted by its reason. With
    // `isCopperAWall` (the first pass, the clean-up, drawn again at once) another net's copper in the way
    // (`inWay`) refuses it too; in a pass that copper is taken out instead.
    [[nodiscard]] bool IsRefused(std::span<const SearchCopper> pieces, bool isCopperAWall,
                                 const std::vector<PieceId>& inWay, bool hasOwnViaClash);
    // What Write did: whether the try is kept, and for a kept one the connections it opened, the nets it
    // took copper out of and the pieces it wrote (for the watcher only).
    struct Written
    {
        bool isKept = false;
        std::vector<std::uint32_t> opened;
        std::vector<std::uint32_t> takenOutNets;
        std::vector<PieceId> pieces;
    };
    // The pieces of the store a path starts and ends on (join anywhere); none: at the pad.
    struct Joins
    {
        std::optional<PieceId> first;
        std::optional<PieceId> last;
    };
    [[nodiscard]] Joins JoinsOf(const FoundPath& path) const;
    void SplitAtJoins(const Joins& joins, const FoundPath& path);
    // Writes `pieces` (`path`'s copper) for connection c after taking `inWay` out and splitting the tracks
    // the path joins. A try not kept leaves the store as before.
    [[nodiscard]] Written Write(std::uint32_t c, std::span<const SearchCopper> pieces,
                                const std::vector<PieceId>& inWay, const FoundPath& path);
    // A piece of a refused path that fails the exact check by itself, and why.
    struct Failing
    {
        SearchCopper piece;
        RefusalReason reason = RefusalReason::k_Walls;
    };
    // The pieces of a refused path that fail by themselves, by IsRefused's rule with `isCopperAWall`; the
    // watcher is told of each with `mark`.
    [[nodiscard]] std::vector<Failing> FailingPieces(std::uint32_t c, std::span<const SearchCopper> pieces,
                                                     TryMark mark, bool isCopperAWall,
                                                     const FoundPath& path) const;
    // Whether a track of the connection's net can end at a pad's centre point on one of the pad's layers. The
    // worse is the larger (Try takes the worse of a connection's two pads).
    enum class LegRoom : std::uint8_t {
        k_Open,
        k_Crowded, // only another net's copper in the store is too near: it may be gone later
        k_Walled,  // a wall of the board is too near, on every layer: for good
    };
    [[nodiscard]] LegRoom RoomAt(std::uint32_t c, model::PadIndex pad, bool isWithCopper);
    [[nodiscard]] bool HasRoomForLegs(std::uint32_t c, TryMark mark);
    void CloseRefused(std::uint32_t c, std::span<const SearchCopper> pieces, TryMark mark, bool isCopperAWall,
                      const FoundPath& path, std::vector<SearchCopper>& closed);
    // M7b-T12: a place to remember, on one layer or (nothing) on every layer.
    struct MemorySpot
    {
        model::Point at;
        std::optional<std::size_t> layer;
    };
    // For each piece of `inWay` (still in the store), where it and the nearest of `pieces` are nearest.
    [[nodiscard]] std::vector<MemorySpot> TakeOutSpots(std::span<const SearchCopper> pieces,
                                                       const std::vector<PieceId>& inWay) const;
    void Remember(std::span<const MemorySpot> spots);
    // One try of connection c in `pass` (0: the first pass); the connections it opened.
    [[nodiscard]] std::vector<std::uint32_t> Try(std::uint32_t c, std::int32_t pass);
    void Settle(std::uint32_t net);
    [[nodiscard]] std::int64_t JoinedCount() const noexcept;
    [[nodiscard]] bool RunPass(std::int32_t pass, const std::function<bool()>& shouldStop);
    [[nodiscard]] bool PassesKeepingBest(const std::function<bool()>& shouldStop);
    [[nodiscard]] std::vector<std::uint32_t> LeftToTry() const;
    void SettleAll();
    [[nodiscard]] bool RedrawOpened(const std::vector<std::uint32_t>& opened,
                                    const std::function<bool()>& shouldStop);
    void CleanVias(std::uint32_t c);
    [[nodiscard]] std::vector<PieceId> OwnCopper(std::uint32_t c, bool& hasVia) const;
    // The via clean-up's redraw of connection c with no via, its own copper taken out already: the path
    // written, or nothing (no path, or the exact check refused it: the caller puts the store back).
    [[nodiscard]] std::optional<FoundPath> RedrawWithNoVia(std::uint32_t c, std::vector<PieceId>& written);
    // Whether connection c's new copper (`written`) is a gain over its old `chain` by the clean-up's rule,
    // with every connection of `ofNet` still joined.
    [[nodiscard]] bool IsCleanUpGain(std::uint32_t c, const CopperChain& chain,
                                     std::span<const PieceId> written,
                                     std::span<const std::uint32_t> ofNet) const;
    void DropCopperAlreadyThere(std::vector<SearchCopper>& pieces) const;
    void Tell(std::uint32_t c, TryMark mark, TryOutcome outcome, const FoundPath* path, std::int32_t refusals,
              std::span<const std::uint32_t> takenOutNets = {}, std::span<const PieceId> written = {}) const;

    const model::Board* m_board; // never null
    const model::RoutingFacts* m_facts;
    RouteCopper* m_store;
    PassJob m_job;
    const PassWalls* m_walls; // may be null
    PathSearch m_search;
    std::vector<std::uint32_t> m_rank;                        // by connection: its place in the plan's order
    std::vector<std::vector<std::uint32_t>> m_netConnections; // by net: its tried connections, ascending
    std::vector<std::uint8_t> m_isDone;                       // by connection: joined
    std::vector<std::int64_t> m_takeOuts;                     // by net: how often its copper was taken out
    PlaceMemory m_memory; // by place: how often a kept try of a pass took copper out there (M7b-T12)
    // By connection and end (2c: its first pad, 2c + 1: its last): the pad's layers (of the job's) on which
    // no wall keeps a track of the net from the pad's centre point, worked out the first time it is asked.
    // 0 once asked: walled off on every layer, which stays true (walls are only ever added: RunRepair's are
    // the only ones that come after the route starts, and it asks the others again).
    std::vector<std::optional<std::uint64_t>> m_legLayers;
    // By connection: the pieces the exact check refused for it so far against a wall; their lines stay closed
    // to it for the rest of the route (a wall stays; copper doesn't: the rule's point 3 as changed).
    std::vector<std::vector<SearchCopper>> m_closed;
    // During a repair: by connection, whether the passes may try it (what the repair opened, and what its
    // tries opened in turn). Empty at all other times: the passes try everything left.
    std::vector<std::uint8_t> m_repairSet;
    std::vector<std::uint8_t> m_wasOpenedByRepair; // by connection: a repair opened it, in any call
    PassCounts m_counts;
    PassObserver* m_observer = nullptr;
    std::int64_t m_joinedAtStart = 0;
    double m_searchMs = 0.0; // never read by the work (GetSearchMs)
};

} // namespace perfboard::solvers
