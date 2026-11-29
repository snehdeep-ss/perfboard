#include "perfboard/kernel/Analysis.hpp"

#include "perfboard/analysis/Decoupling.hpp"
#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace perfboard::kernel {

namespace {

bool Asks(const AnalysisAsk& ask, const AnalysisKind kind)
{
    return std::ranges::find(ask.kinds, kind) != ask.kinds.end();
}

} // namespace

std::variant<analysis::AnalysisScope, ErrorInfo> ResolveAnalysisScope(const model::Board& board,
                                                                      const AnalysisAsk& ask)
{
    switch (ask.scope) {
    case AnalysisAsk::Scope::k_Full:
        return analysis::AnalysisScope{};
    case AnalysisAsk::Scope::k_Region: {
        analysis::AnalysisScope region;
        region.kind = analysis::AnalysisScope::Kind::k_Region;
        region.region = ask.region;
        return region;
    }
    case AnalysisAsk::Scope::k_Items:
        break;
    }
    std::vector<analysis::ScopeName> names;
    for (const ItemRef& ref : ask.items) {
        switch (ref.kind) {
        case ItemRef::Kind::k_Refdes:
            names.push_back({analysis::ScopeName::Kind::k_Part, ref.value});
            break;
        case ItemRef::Kind::k_Uuid:
            names.push_back({analysis::ScopeName::Kind::k_PartId, ref.value});
            break;
        case ItemRef::Kind::k_Net:
            names.push_back({analysis::ScopeName::Kind::k_Net, ref.value});
            break;
        case ItemRef::Kind::k_Group:
        case ItemRef::Kind::k_Region:
            return ErrorInfo{
                std::string(error_code::k_refKindNotAllowed),
                "an analysis scope names parts and nets, not " +
                    std::string(ref.kind == ItemRef::Kind::k_Group ? "a group" : "a region name") + " (" +
                    ref.value + ")",
                {ref},
                "name the parts (by refdes) or nets, or give a region box"};
        }
    }
    analysis::ResolvedScope resolved = analysis::ResolveItems(board, names);
    if (!resolved.unknown.empty()) {
        std::string list;
        for (const std::string& name : resolved.unknown) {
            list += (list.empty() ? "" : ", ") + name;
        }
        return ErrorInfo{std::string(error_code::k_unknownRef),
                         "the board has no part or net named " + list,
                         {},
                         "name parts by refdes and nets by their name on the board (a net query lists them)"};
    }
    return std::move(resolved.scope);
}

bool NeedsPadCopper(const AnalysisAsk& ask) noexcept
{
    return Asks(ask, AnalysisKind::k_TooThin) && !ask.currents.empty();
}

AnalysisAnswer RunAnalyses(const model::Board& head, const model::Board& asOpened,
                           const model::Copper& copper, const model::RoutingFacts* pads,
                           const AnalysisHead& at, const AnalysisAsk& ask,
                           const analysis::AnalysisScope& scope)
{
    AnalysisAnswer answer;
    answer.revision = at.revision;
    answer.pours = at.pours;
    answer.scope = scope;
    answer.areFillsStale = copper.AreFillsStale();
    answer.isStackupAssumed = copper.GetStackupConst().isAssumed;
    answer.whyStackupAssumed = copper.GetStackupConst().whyAssumed;
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(head);
    // The loops serve the too-thin check's switch nodes too (only their specs and straight lines are read).
    const bool needsLoops = Asks(ask, AnalysisKind::k_PowerLoops) || Asks(ask, AnalysisKind::k_TooThin);
    const analysis::PowerLoopsResult loops =
        needsLoops ? analysis::MeasurePowerLoops(head, analysis::FindHotLoops(head),
                                                 analysis::FindDecoupling(head, roles, &asOpened).pairs)
                   : analysis::PowerLoopsResult{};
    if (Asks(ask, AnalysisKind::k_PowerLoops)) {
        answer.powerLoops = analysis::ScopePowerLoops(head, loops, scope);
    }
    if (Asks(ask, AnalysisKind::k_ReturnPath)) {
        answer.returnPath = analysis::ScopeReturnPath(
            head, analysis::FindReturnPathProblems(head, copper, roles), scope, ask.shouldListSlow);
    }
    if (Asks(ask, AnalysisKind::k_TooThin)) {
        answer.tooThin = analysis::ScopeTooThin(head, copper,
                                                analysis::FindTooThinTracks(head, copper, ask.currents, pads),
                                                analysis::MeasureSwitchNodeTracks(copper, loops), scope);
    }
    return answer;
}

} // namespace perfboard::kernel
