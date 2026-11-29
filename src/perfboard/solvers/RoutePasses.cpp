#include "perfboard/solvers/RoutePasses.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/CopperTouch.hpp"
#include "perfboard/solvers/RoutePieces.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>
#include <utility>

namespace perfboard::solvers {

namespace {

// Whether two pieces of one net are the same copper: two vias on one spot, or two tracks on one layer with
// the same two ends (either way round) and the same width.
bool IsSameCopper(const SearchCopper& one, const SearchCopper& other) noexcept
{
    if (one.kind != other.kind || !(one.net == other.net)) {
        return false;
    }
    if (one.kind == CopperKind::k_Via) {
        return one.a == other.a;
    }
    return one.layer == other.layer && one.widthNm == other.widthNm &&
           ((one.a == other.a && one.b == other.b) || (one.a == other.b && one.b == other.a));
}

} // namespace

bool ShapeWalls::IsClear(const SearchCopper& piece) const
{
    return WallHitsOf(piece, *m_walls, *m_facts).empty();
}

RoutePasses::RoutePasses(const model::Board& board, const model::RoutingFacts& facts, RouteCopper& store,
                         const PassJob& job, const PassWalls* const walls)
    : m_board(&board), m_facts(&facts), m_store(&store), m_job(job), m_walls(walls), m_search(board, facts),
      m_rank(job.connections.size(), 0), m_netConnections(board.NetCount()),
      m_isDone(job.connections.size(), 0), m_takeOuts(board.NetCount(), 0),
      m_memory(facts.copperLayers.size()), m_legLayers(job.connections.size() * 2),
      m_closed(job.connections.size()), m_wasOpenedByRepair(job.connections.size(), 0)
{
    PB_PRECONDITION(job.isTried.size() == job.connections.size() &&
                        job.ways.size() == job.connections.size() &&
                        job.order.size() == job.connections.size(),
                    "RoutePasses: the job's lists are one entry for each connection");
    PB_PRECONDITION(job.passPriceNm >= 0 && job.takeOutPriceNm >= 0 && job.memoryPriceNm >= 0,
                    "RoutePasses: a price below nothing");
    for (std::uint32_t place = 0; place < job.order.size(); ++place) {
        m_rank[job.order[place]] = place;
    }
    for (std::uint32_t c = 0; c < job.connections.size(); ++c) {
        if (job.isTried[c] != 0) {
            m_netConnections[job.connections[c].net.value].push_back(c);
        }
    }
    for (std::uint32_t net = 0; net < m_netConnections.size(); ++net) {
        Settle(net);
    }
    m_joinedAtStart = JoinedCount();
}

void RoutePasses::Tell(const std::uint32_t c, const TryMark mark, const TryOutcome outcome,
                       const FoundPath* const path, const std::int32_t refusals,
                       const std::span<const std::uint32_t> takenOutNets,
                       const std::span<const PieceId> written) const
{
    if (m_observer != nullptr) {
        m_observer->OnTry({c, mark.pass, mark.move, outcome, path != nullptr ? path->costNm : 0,
                           path != nullptr ? path->vias : 0, refusals, takenOutNets, written});
    }
}

std::vector<std::uint32_t> RoutePasses::GetLeft() const
{
    std::vector<std::uint32_t> left;
    for (std::uint32_t c = 0; c < m_isDone.size(); ++c) {
        if (m_job.isTried[c] != 0 && m_isDone[c] == 0) {
            left.push_back(c);
        }
    }
    return left;
}

std::int64_t RoutePasses::JoinedCount() const noexcept
{
    return std::ranges::count_if(m_isDone, [](const std::uint8_t done) { return done != 0; });
}

std::vector<std::uint32_t> RoutePasses::InOrder(std::vector<std::uint32_t> some) const
{
    std::ranges::sort(some, {}, [this](const std::uint32_t c) { return m_rank[c]; });
    return some;
}

// By piece of the store's list: what entering it costs in `pass` (the header): its own net's nothing, a wall
// in the first pass and the clean-up (pass 0), a rising price in the passes.
std::vector<std::int64_t> RoutePasses::Prices(const model::NetIndex net, const std::int32_t pass) const
{
    std::vector<std::int64_t> prices;
    prices.reserve(m_store->GetLive().size());
    for (const SearchCopper& piece : m_store->GetLive()) {
        const std::uint32_t other = piece.net.value_or(model::NetIndex{}).value;
        if (other == net.value) {
            prices.push_back(0);
        } else if (pass == 0) {
            prices.push_back(k_wallPrice);
        } else {
            prices.push_back((m_job.passPriceNm * pass) + (m_job.takeOutPriceNm * m_takeOuts[other]));
        }
    }
    return prices;
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): a connection, a pass, a reach, then the layers
std::optional<FoundPath> RoutePasses::Search(const std::uint32_t c, const std::int32_t pass,
                                             const std::int64_t reachNm, const std::uint64_t layers,
                                             const std::span<const SearchCopper> closed)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    // The memory of crowded places is paid only where a pass may take copper out.
    return Find({c, reachNm, layers, m_job.ways[c], closed}, Prices(m_job.connections[c].net, pass),
                pass >= 1 ? &m_memory : nullptr);
}

std::optional<FoundPath> RoutePasses::Find(const Ask& ask, const std::span<const std::int64_t> prices,
                                           const PlaceMemory* const memory)
{
    // Join anywhere: the copper joined to each pad now (the store doesn't change between a try's searches,
    // but a search is far dearer than these two walks).
    const Connection& pads = m_job.connections[ask.connection];
    PathQuery query{pads.from, pads.to,        pads.net, ask.layers, ask.way, core::Nm(ask.reachNm),
                    prices,    m_job.viaCostNm};
    query.closed = ask.closed;
    query.walls = m_job.walls;
    const std::vector<std::uint8_t> joined = JoinMarks(pads);
    query.joined = joined;
    query.memory = memory;
    query.memoryPriceNm = memory != nullptr ? m_job.memoryPriceNm : 0;
    ++m_counts.searches;
    const auto start = std::chrono::steady_clock::now(); // for the time only (GetSearchMs)
    std::optional<FoundPath> found = m_search.Find(query, m_store->GetLive());
    m_searchMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return found;
}

RoutePasses::Written RoutePasses::Write(const std::uint32_t c, const std::span<const SearchCopper> pieces,
                                        const std::vector<PieceId>& inWay, const FoundPath& path)
{
    const Connection& pads = m_job.connections[c];
    const Joins joins = JoinsOf(path); // before the store's list changes
    const CopperMark mark = m_store->Save();
    TakenOutCopper out = m_store->TakeOut(inWay);
    SplitAtJoins(joins, path);
    std::vector<PieceId> written;
    written.reserve(pieces.size());
    for (const SearchCopper& piece : pieces) {
        written.push_back(m_store->Add(piece, c));
    }
    Written end;
    end.isKept = std::ranges::none_of(written, [this](const PieceId id) { return m_store->IsLoose(id); }) &&
                 m_store->AreJoined(pads.from, pads.to);
    if (!end.isKept) {
        m_store->PutBack(mark);
        return end;
    }
    m_isDone[c] = 1;
    end.takenOutNets = std::move(out.nets);
    end.pieces = std::move(written);
    for (const std::uint32_t net : end.takenOutNets) {
        ++m_takeOuts[net];
        for (const std::uint32_t other : m_netConnections[net]) {
            const Connection& theirs = m_job.connections[other];
            if (m_isDone[other] != 0 && !m_store->AreJoined(theirs.from, theirs.to)) {
                m_isDone[other] = 0;
                end.opened.push_back(other);
            }
        }
    }
    return end;
}

std::vector<std::uint32_t> RoutePasses::Try(const std::uint32_t c, const std::int32_t pass)
{
    const Connection& pads = m_job.connections[c];
    if (m_store->AreJoined(pads.from, pads.to)) { // joined by copper an earlier try wrote
        m_isDone[c] = 1;
        Tell(c, PassMark(pass), TryOutcome::k_JoinedBefore, nullptr, 0);
        return {};
    }
    if (!HasRoomForLegs(c, PassMark(pass))) {
        return {};
    }
    // The lines closed to this try: what the exact check refused against a wall earlier in the route, and
    // whatever it refuses in this try.
    std::vector<SearchCopper> closed = m_closed[c];
    std::optional<FoundPath> path;
    for (std::int32_t refusals = 0; refusals < k_refusalsPerTry; ++refusals) {
        path.reset();
        if (pass == 0) {
            path = Search(c, 0, k_firstPassReachNm, m_job.layers, closed);
        }
        if (!path) {
            path = Search(c, pass, k_passReachNm, m_job.layers, closed);
        }
        // (A path of one corner would start and end in one cell: two bits of the net's copper that meet there
        // and yet aren't joined. The store's joins rule that out; if it ever came, there is nothing to
        // write.)
        if (!path || path->corners.size() < 2) {
            Tell(c, PassMark(pass), TryOutcome::k_NoPath, nullptr, refusals);
            return {}; // no path in the window: no try
        }
        std::vector<SearchCopper> pieces = PathCopper(*path, pads, *m_board, *m_facts);
        DropCopperAlreadyThere(pieces);
        const CopperInWay inWay = FindCopperInWay(pieces, *m_store, *m_facts);
        if (IsRefused(pieces, pass == 0, inWay.others, inWay.hasOwnViaClash)) {
            CloseRefused(c, pieces, PassMark(pass), pass == 0, *path, closed);
            continue;
        }
        ++m_counts.tries;
        // Where the copper to be taken out stands, asked while it is still in the store.
        // And how the copper of the nets in the way runs: what the take-out opens is drawn again along it.
        const bool isTakingOut = pass >= 1 && !inWay.others.empty();
        const std::vector<MemorySpot> spots =
            isTakingOut ? TakeOutSpots(pieces, inWay.others) : std::vector<MemorySpot>();
        const std::vector<OldWay> old = isTakingOut ? OldWaysOf(inWay.others) : std::vector<OldWay>();
        Written end = Write(c, pieces, inWay.others, *path);
        if (end.isKept) {
            ++m_counts.kept;
            Settle(pads.net.value);
            Remember(spots);
        }
        Tell(c, PassMark(pass), end.isKept ? TryOutcome::k_Kept : TryOutcome::k_NotKept, &*path, refusals,
             end.takenOutNets, end.pieces);
        if (end.isKept && !end.opened.empty()) {
            LayOpenedAgain(end.opened, old, pass);
        }
        return std::move(end.opened);
    }
    Tell(c, PassMark(pass), TryOutcome::k_Refused, path ? &*path : nullptr, k_refusalsPerTry);
    return {};
}

// M7b-T12, the memory (the header): for each piece in the way, the spot halfway between it and the new piece
// whose centre line is nearest to it (of several as near, the first in the path's order; only new pieces that
// share a layer with it count), on the track's layer if one of the two is a track, on every layer if both
// are vias.
std::vector<RoutePasses::MemorySpot> RoutePasses::TakeOutSpots(const std::span<const SearchCopper> pieces,
                                                               const std::vector<PieceId>& inWay) const
{
    std::vector<MemorySpot> spots;
    spots.reserve(inWay.size());
    for (const PieceId id : inWay) {
        const SearchCopper& old = m_store->GetPiece(id);
        const SearchCopper* nearest = nullptr;
        double nearestNm = 0.0;
        for (const SearchCopper& piece : pieces) {
            const bool isOnSharedLayer =
                piece.kind == CopperKind::k_Via || old.kind == CopperKind::k_Via || piece.layer == old.layer;
            const double apartNm = isOnSharedLayer ? BetweenCentreLinesNm(piece, old) : 0.0;
            if (isOnSharedLayer && (nearest == nullptr || apartNm < nearestNm)) {
                nearest = &piece;
                nearestNm = apartNm;
            }
        }
        if (nearest == nullptr) {
            continue; // (in the way of no new piece on a layer of its own: the geometry rules it out)
        }
        std::optional<std::size_t> layer;
        if (old.kind == CopperKind::k_Track) {
            layer = old.layer;
        } else if (nearest->kind == CopperKind::k_Track) {
            layer = nearest->layer;
        }
        spots.push_back({SpotBetween(*nearest, old), layer});
    }
    return spots;
}

// Each spot's cell rises by one, and each cell within k_memoryReachNm of the spot along both axes; a cell on
// a layer at most once for one try.
void RoutePasses::Remember(const std::span<const MemorySpot> spots)
{
    std::vector<MemorySpot> raised; // one point in each cell raised so far, with its layer
    const auto raise = [this, &raised](const model::Point& at, const std::size_t layer) {
        const bool isRaised = std::ranges::any_of(raised, [&](const MemorySpot& known) {
            return known.layer == layer && PlaceMemory::IsSameCell(known.at, at);
        });
        if (!isRaised) {
            raised.push_back({at, layer});
            m_memory.Raise(at, layer);
        }
    };
    const core::Nm reach(k_memoryReachNm);
    for (const MemorySpot& spot : spots) {
        const std::array<model::Point, 4> corners = {model::Point{spot.at.x - reach, spot.at.y - reach},
                                                     model::Point{spot.at.x + reach, spot.at.y - reach},
                                                     model::Point{spot.at.x - reach, spot.at.y + reach},
                                                     model::Point{spot.at.x + reach, spot.at.y + reach}};
        for (const model::Point& corner : corners) {
            for (std::size_t layer = 0; layer < m_memory.GetLayerCount(); ++layer) {
                if (!spot.layer || *spot.layer == layer) {
                    raise(corner, layer);
                }
            }
        }
    }
}

// Copper of the net that is in the store already isn't written twice: a via on its spot, or a track another
// connection of the net wrote on the very same line (the search takes its own net's copper as free, so two of
// its paths often share a stretch).
void RoutePasses::DropCopperAlreadyThere(std::vector<SearchCopper>& pieces) const
{
    std::erase_if(pieces, [this](const SearchCopper& piece) {
        return std::ranges::any_of(m_store->FindNear(CopperBox(piece)), [&](const PieceId id) {
            return IsSameCopper(m_store->GetPiece(id), piece);
        });
    });
}

// The connections of `net` that copper joins now are done.
void RoutePasses::Settle(const std::uint32_t net)
{
    for (const std::uint32_t c : m_netConnections[net]) {
        if (m_isDone[c] == 0 && m_store->AreJoined(m_job.connections[c].from, m_job.connections[c].to)) {
            m_isDone[c] = 1;
        }
    }
}

bool RoutePasses::RunFirstPass(const std::function<bool()>& shouldStop)
{
    for (const std::uint32_t c : InOrder(GetLeft())) {
        if (shouldStop()) {
            m_counts.drawnFirst = JoinedCount() - m_joinedAtStart;
            return false;
        }
        if (m_isDone[c] == 0) {
            (void)Try(c, 0); // walls only: nothing is taken out, so nothing opens
        }
    }
    m_counts.drawnFirst = JoinedCount() - m_joinedAtStart;
    m_counts.isFirstPassDone = true;
    return true;
}

// The connections a pass tries: the ones left, or during a repair only those of them the repair opened (and
// what their tries opened in turn).
std::vector<std::uint32_t> RoutePasses::LeftToTry() const
{
    std::vector<std::uint32_t> left = GetLeft();
    if (!m_repairSet.empty()) {
        std::erase_if(left, [this](const std::uint32_t c) { return m_repairSet[c] == 0; });
    }
    return left;
}

// "Joined" for every tried connection, read again from the store.
void RoutePasses::SettleAll()
{
    std::ranges::fill(m_isDone, 0);
    for (std::uint32_t net = 0; net < m_netConnections.size(); ++net) {
        Settle(net);
    }
}

// One pass: the connections to try in the plan's order, and each one a try opens at the end of the list,
// once.
bool RoutePasses::RunPass(const std::int32_t pass, const std::function<bool()>& shouldStop)
{
    std::vector<std::uint32_t> queue = InOrder(LeftToTry());
    std::vector<std::uint8_t> isAdded(m_isDone.size(), 0);
    for (std::size_t k = 0; k < queue.size(); ++k) {
        if (m_isDone[queue[k]] != 0) {
            continue; // joined since the pass began
        }
        if (shouldStop()) {
            return false;
        }
        for (const std::uint32_t opened : Try(queue[k], pass)) {
            if (!m_repairSet.empty()) {
                m_repairSet[opened] = 1; // a repair goes on with what its own tries open
            }
            if (isAdded[opened] == 0) {
                isAdded[opened] = 1;
                queue.push_back(opened);
            }
        }
    }
    return true;
}

// Passes over the connections to try (LeftToTry), until none is left, the pass count is used up or three in
// a row gain nothing; the best drawing is put back at the end, also when stopped.
bool RoutePasses::PassesKeepingBest(const std::function<bool()>& shouldStop)
{
    CopperMark best = m_store->Save();
    std::int64_t bestJoined = JoinedCount();
    std::int32_t withoutGain = 0;
    bool isGoingOn = true;
    for (std::int32_t pass = 1;
         isGoingOn && pass <= k_passCount && !LeftToTry().empty() && withoutGain < k_passesWithoutGain;
         ++pass) {
        if (m_repairSet.empty()) {
            ++m_counts.passes; // a repair's passes are not counted: PassCounts::passes is the route's own
        }
        isGoingOn = RunPass(pass, shouldStop);
        if (JoinedCount() > bestJoined) {
            best = m_store->Save();
            bestJoined = JoinedCount();
            withoutGain = 0;
        } else {
            ++withoutGain;
        }
    }
    m_store->PutBack(best); // the best drawing; nothing to undo if the last pass made it
    SettleAll();
    return isGoingOn;
}

bool RoutePasses::RunPasses(const std::function<bool()>& shouldStop)
{
    const bool isGoingOn = PassesKeepingBest(shouldStop);
    m_counts.drawnInPasses = JoinedCount() - m_joinedAtStart - m_counts.drawnFirst;
    return isGoingOn;
}

void RoutePasses::Run(const std::function<bool()>& shouldStop)
{
    m_counts.isCutShort = !(RunFirstPass(shouldStop) && RunPasses(shouldStop) && RunCleanUp(shouldStop));
}

} // namespace perfboard::solvers
