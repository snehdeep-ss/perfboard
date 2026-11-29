#include "perfboard/kernel/LoomFallback.hpp"

#include "perfboard/kernel/LoomTracks.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace perfboard::kernel {

namespace {

// KiCad's router's drawn copper by net name, each net's in CollectTracks' order.
using ByNet = std::map<std::string, std::vector<kicad::TrackData>>;

ByNet GroupByNet(std::vector<kicad::TrackData> tracks)
{
    ByNet nets;
    for (kicad::TrackData& track : tracks) {
        nets[track.net].push_back(std::move(track));
    }
    return nets;
}

// The nets whose copper differs between the two, by name, ascending.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): either way round gives the same nets
std::vector<std::string> TouchedNets(const ByNet& before, const ByNet& after)
{
    std::vector<std::string> touched;
    for (const auto& [net, tracks] : after) {
        const auto old = before.find(net);
        if (old == before.end() || old->second != tracks) {
            touched.push_back(net);
        }
    }
    for (const auto& [net, tracks] : before) {
        if (!after.contains(net)) {
            touched.push_back(net);
        }
    }
    std::ranges::sort(touched);
    return touched;
}

// The tried connections of `plan` that `store` doesn't join, in the plan's order.
std::vector<std::uint32_t> LeftInOrder(const LoomPlan& plan, const solvers::RouteCopper& store)
{
    std::vector<std::uint32_t> left;
    for (const std::uint32_t c : plan.Order()) {
        const solvers::Connection& connection = plan.GetConnectionConst(c);
        if (plan.IsTried(c) && !store.AreJoined(connection.from, connection.to)) {
            left.push_back(c);
        }
    }
    return left;
}

// One run of the fallback: KiCad's router's copy beside our store, kept in step.
class Fallback
{
public:
    Fallback(const LoomPlan& plan, solvers::RouteCopper& store, kicad::DetailRouter& router,
             FallbackCounts& counts, LoomTrace* trace)
        : m_plan(&plan), m_store(&store), m_router(&router), m_counts(&counts), m_trace(trace)
    {
        const std::vector<std::string>& names = plan.GetModelConst().GetDesignConst().netNames;
        for (std::uint32_t net = 0; net < names.size(); ++net) {
            m_netOf.emplace(names[net], net); // only ever asked by name, never walked
        }
        m_isTouched.assign(names.size(), 0);
        const auto count = static_cast<std::uint32_t>(plan.GetConnectionCount());
        for (std::uint32_t c = 0; c < count; ++c) {
            m_isJoined.push_back(plan.IsTried(c) && IsJoinedNow(c) ? 1 : 0);
        }
        m_before = GroupByNet(router.CollectTracks());
    }

    // One try of connection c (the header).
    void Try(const std::uint32_t c)
    {
        if (IsJoinedNow(c)) {
            return; // an earlier try's copper joined it by chance
        }
        ++m_counts->tries;
        kicad::DrawSnapshot saved = m_router->Save();
        const solvers::CopperMark mark = m_store->Save();
        const kicad::DrawTry attempt = DrawOne(*m_router, *m_plan, c, kicad::DrawMode::k_Shove);
        m_counts->slowestCallMs = std::max(m_counts->slowestCallMs, attempt.slowestCallMs);
        ByNet after = GroupByNet(m_router->CollectTracks());
        const bool isKept = !IsLeft(attempt) && TakeIn(after, c);
        if (isKept) {
            m_before = std::move(after);
            ++m_counts->drawn;
        } else {
            m_store->PutBack(mark);
            if (after != m_before) { // a dropped route can leave shoved copper behind
                m_router->Restore(std::move(saved));
            }
        }
        if (m_trace != nullptr) {
            TraceLine line = TraceDraw(TraceConnection("draw", *m_plan, c), "fallback", attempt);
            line.AddFlag("kept", isKept);
            // M7c, BACKLOG B438: the vias a kept try made, and those it only took out and put in again.
            const SwappedVias vias = isKept ? TraceSwappedVias(*m_store, m_wentOut, m_cameIn) : SwappedVias{};
            line.AddInts("new_vias", vias.fresh).AddInts("same_vias", vias.same);
            m_trace->Write(line);
        }
    }

private:
    // The joins (fixed, Loom's) in the store (L1-V2).
    [[nodiscard]] std::vector<solvers::SearchCopper> JoinsInStore() const
    {
        std::vector<solvers::SearchCopper> joins;
        std::ranges::copy_if(m_store->GetLive(), std::back_inserter(joins),
                             [](const solvers::SearchCopper& piece) { return piece.isPourJoin; });
        return joins;
    }

    // Whether `piece` is one of `joins` (JoinsInStore), either way round.
    [[nodiscard]] static bool IsJoinInStore(const solvers::SearchCopper& piece,
                                            const std::vector<solvers::SearchCopper>& joins)
    {
        return std::ranges::any_of(joins, [&piece](const solvers::SearchCopper& known) {
            return known.kind == piece.kind && known.layer == piece.layer && known.net == piece.net &&
                   known.widthNm == piece.widthNm &&
                   ((known.a == piece.a && known.b == piece.b) || (known.a == piece.b && known.b == piece.a));
        });
    }

    [[nodiscard]] bool IsJoinedNow(const std::uint32_t c) const
    {
        const solvers::Connection& connection = m_plan->GetConnectionConst(c);
        return m_store->AreJoined(connection.from, connection.to);
    }

    // Marks the nets whose copper differs between m_before and `after`; false for a net the model hasn't.
    [[nodiscard]] bool MarkTouched(const std::vector<std::string>& touched)
    {
        std::ranges::fill(m_isTouched, std::uint8_t{0});
        return std::ranges::all_of(touched, [this](const std::string& name) {
            const auto net = m_netOf.find(name);
            if (net != m_netOf.end()) {
                m_isTouched[net->second] = 1;
            }
            return net != m_netOf.end();
        });
    }

    // The store's copper of the touched nets goes out and `after`'s comes in; false if a piece can't be one
    // of ours, comes too near other copper by our own check, or is loose once all are in.
    [[nodiscard]] bool Replace(const std::vector<std::string>& touched, const ByNet& after)
    {
        std::vector<solvers::PieceId>& out = m_wentOut;
        out.clear();
        const std::span<const solvers::SearchCopper> live = m_store->GetLive();
        const std::span<const solvers::PieceId> ids = m_store->GetLiveIds();
        for (std::size_t i = 0; i < live.size(); ++i) {
            if (!live[i].isLocked && live[i].net && m_isTouched[live[i].net->value] != 0) {
                out.push_back(ids[i]);
            }
        }
        for (const solvers::PieceId piece : out) {
            m_store->Remove(piece);
        }
        // In: what KiCad's router's copy holds for them. Each piece passes our own copper check against what
        // is in the store by then (the untouched nets' copper and the pieces that came in before it): KiCad's
        // router, driven along a plan, can put a via on an earlier via of its net or too near one (BACKLOG
        // B361, B379), and its own check doesn't see that.
        const model::RoutingFacts& facts = m_plan->GetFactsConst();
        std::vector<solvers::PieceId>& in = m_cameIn;
        in.clear();
        const std::vector<solvers::SearchCopper> joins = JoinsInStore();
        for (const std::string& name : touched) {
            const auto tracks = after.find(name);
            if (tracks == after.end()) {
                continue; // all of its copper went
            }
            for (const kicad::TrackData& track : tracks->second) {
                const std::optional<solvers::SearchCopper> piece =
                    ToCopper(track, model::NetIndex{m_netOf.at(name)}, facts);
                if (!piece) {
                    return false;
                }
                if (IsJoinInStore(*piece, joins)) {
                    continue; // L1-V2: KiCad's copy of a fixed join, which the store holds already
                }
                const solvers::CopperInWay inWay =
                    solvers::FindCopperInWay(std::span(&*piece, 1), *m_store, facts);
                if (!inWay.others.empty() || inWay.hasOwnViaClash) {
                    return false;
                }
                in.push_back(m_store->Add(*piece));
            }
        }
        return std::ranges::none_of(in,
                                    [this](const solvers::PieceId piece) { return m_store->IsLoose(piece); });
    }

    // Takes KiCad's router's copper of the touched nets into the store; whether the try is kept (the header).
    // If not, the caller puts the store back.
    [[nodiscard]] bool TakeIn(const ByNet& after, const std::uint32_t c)
    {
        const std::vector<std::string> touched = TouchedNets(m_before, after);
        if (!MarkTouched(touched) || !Replace(touched, after) || !IsJoinedNow(c)) {
            return false;
        }
        std::vector<std::uint32_t> joinedNow;
        for (std::uint32_t i = 0; i < m_isJoined.size(); ++i) {
            if (!m_plan->IsTried(i) || m_isTouched[m_plan->GetConnectionConst(i).net.value] == 0) {
                continue;
            }
            const bool isJoined = IsJoinedNow(i);
            if (m_isJoined[i] != 0 && !isJoined) {
                return false; // the shove opened a connection that was done
            }
            if (isJoined) {
                joinedNow.push_back(i);
            }
        }
        for (const std::uint32_t i : joinedNow) {
            m_isJoined[i] = 1;
        }
        return true;
    }

    const LoomPlan* m_plan; // never null
    solvers::RouteCopper* m_store;
    kicad::DetailRouter* m_router;
    FallbackCounts* m_counts;
    LoomTrace* m_trace; // may be null
    std::unordered_map<std::string, std::uint32_t> m_netOf;
    std::vector<std::uint8_t> m_isTouched; // by net
    std::vector<std::uint8_t> m_isJoined;  // by connection
    ByNet m_before;                        // KiCad's router's copper as the store has it
    // The last Replace's pieces that went out of the store and came in (the trace reads them, BACKLOG B438).
    std::vector<solvers::PieceId> m_wentOut;
    std::vector<solvers::PieceId> m_cameIn;
};

} // namespace

std::optional<ErrorInfo> DrawLeftWithKicad(BOARD& board, const LoomPlan& plan, solvers::RouteCopper& store,
                                           const StopCheck& stop, const bool isCountingTimeLimits,
                                           FallbackCounts& counts, LoomTrace* const trace)
{
    const std::vector<std::uint32_t> left = LeftInOrder(plan, store);
    if (left.empty()) {
        return std::nullopt;
    }
    kicad::DetailRouter router(board,
                               plan.GetExisting(), // M7b-T11: the copy holds what the store holds fixed
                               {.isCountingTimeouts = isCountingTimeLimits});
    std::vector<kicad::TrackData> ours;
    for (const solvers::SearchCopper& piece : store.GetLive()) {
        // The board's own copper is in KiCad's router's copy already; Loom's joins are not (L1-V2).
        if (!piece.isLocked || piece.isPourJoin) {
            kicad::TrackData track = ToTrack(piece, plan);
            track.isLocked = piece.isPourJoin; // a join is fixed: loaded locked, never shoved
            ours.push_back(track);
        }
    }
    router.LoadCopper(ours);
    Fallback fallback(plan, store, router, counts, trace);
    std::optional<ErrorInfo> reason;
    for (const std::uint32_t c : left) {
        reason = stop();
        if (reason) {
            break;
        }
        fallback.Try(c);
    }
    counts.mayHaveHitTimeLimit = router.MayHaveHitTimeLimit();
    counts.walkaroundLimitsFired = router.GetClusterTimeouts();
    counts.shoveLimitsFired = router.GetShoveTimeouts();
    counts.isCutShort =
        reason.has_value() && reason.value_or(ErrorInfo{}).code == error_code::k_routerTimeout;
    return reason.has_value() && !counts.isCutShort ? reason : std::nullopt; // a cancel stops the whole route
}

} // namespace perfboard::kernel
