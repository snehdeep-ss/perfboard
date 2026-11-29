// The readable drawing's wiring of one page (M8b2-T6a-2, T2.9b): the router's run, each wired net's items
// in place of its labelled form, and W6. See TidyWiring.hpp.

#include "perfboard/schematic/TidyWiring.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

bool IsLabel(const DrawnKind kind) noexcept
{
    return kind == DrawnKind::k_GlobalLabel || kind == DrawnKind::k_LocalLabel;
}

// A net's own items of the wiring: its wires, junctions and labels (a power net's symbols are not).
bool IsNetItem(const DrawnItem& item, const std::string& net)
{
    return item.text == net &&
           (item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Junction || IsLabel(item.kind));
}

std::int32_t CountLabels(const std::vector<DrawnItem>& items)
{
    return static_cast<std::int32_t>(
        std::ranges::count_if(items, [](const DrawnItem& item) { return IsLabel(item.kind); }));
}

// The net's items taken out of `items` and given back; `replacement` put in their place.
std::vector<DrawnItem> Swap(std::vector<DrawnItem>& items, const std::string& net,
                            std::vector<DrawnItem> replacement)
{
    std::vector<DrawnItem> taken;
    std::vector<DrawnItem> kept;
    for (DrawnItem& item : items) {
        (IsNetItem(item, net) ? taken : kept).push_back(std::move(item));
    }
    kept.insert(kept.end(), std::make_move_iterator(replacement.begin()),
                std::make_move_iterator(replacement.end()));
    items = std::move(kept);
    return taken;
}

void CountFailures(const RoutedNet& routed, SheetWiringNote& note)
{
    for (const JoinAttempt& attempt : routed.attempts) {
        if (!attempt.failure) {
            continue;
        }
        switch (*attempt.failure) {
        case RouteFailure::k_NoPath:
            ++note.failedNoPath;
            break;
        case RouteFailure::k_VisitLimit:
            ++note.failedVisitLimit;
            break;
        case RouteFailure::k_TooLong:
            ++note.failedTooLong;
            break;
        case RouteFailure::k_TooManyCrossings:
            ++note.failedTooManyCrossings;
            break;
        }
    }
}

// The counts that follow from what is drawn: the nets wired and their joins, the labels, the nets with no
// name in 2 or more pieces.
void Recount(WiredPage& page)
{
    SheetWiringNote& note = page.note;
    note.netsWired = static_cast<std::int32_t>(page.joinsOf.size());
    note.joins = 0;
    for (const auto& [net, joins] : page.joinsOf) {
        note.joins += joins;
    }
    note.labelsAfter = CountLabels(page.items);
    note.unnamedNetsSplit.clear();
    for (const auto& [net, pieces] : page.piecesOf) {
        if (IsEngineNetName(net) && pieces > 1) {
            note.unnamedNetsSplit.push_back(net);
        }
    }
}

} // namespace

WiredPage WirePage(const SheetInputs& inputs, const PageDrawing& page, const PageSize size,
                   const PagePieces& pieces, const std::vector<DrawnItem>& labelled,
                   const std::map<std::string, std::set<PinRef>>& notCarriers)
{
    WiredPage wired;
    wired.items = labelled;
    wired.note.labelsBefore = CountLabels(labelled);
    for (const auto& [net, netPieces] : pieces) {
        wired.labelledPiecesOf.emplace(net, static_cast<std::int32_t>(netPieces.size()));
    }
    wired.piecesOf = wired.labelledPiecesOf;
    SheetNets nets = PlanNets(inputs, page, pieces, notCarriers);
    wired.note.sharedRoomPoints = CountSharedRoomPoints(nets.toRoute);
    if (!nets.toRoute.empty()) {
        RoutingGrid grid = GridOfPage(page, size, labelled);
        const std::vector<RoutedNet> routed = RouteSheet(grid, nets.toRoute);
        for (std::size_t index = 0; index < routed.size(); ++index) {
            const NetToRoute& net = nets.toRoute[index];
            ++wired.note.netsRouted;
            CountFailures(routed[index], wired.note);
            NetDrawing drawing = DrawRoutedNet(inputs, page, net, routed[index], nets.pieces.at(net.name));
            wired.note.joinsTakenBack += drawing.takenBack;
            if (drawing.joins == 0) {
                ++wired.note.netsKeptAsLabels; // every piece keeps its labelled form
                continue;
            }
            wired.piecesOf[net.name] = drawing.pieces;
            wired.joinsOf.emplace(net.name, drawing.joins);
            wired.carriersOf.emplace(net.name, std::move(drawing.carriers));
            wired.labelledForms.emplace(net.name, Swap(wired.items, net.name, std::move(drawing.items)));
        }
    }
    Recount(wired);
    return wired;
}

void PutBackFaultyNets(WiredPage& page, const PageCheck& check)
{
    // Each round puts back at least one net, and a net once only: at most one round more than nets wired.
    const std::size_t rounds = page.joinsOf.size() + 1;
    for (std::size_t round = 0; round < rounds; ++round) {
        std::set<std::string> named;
        for (const WiringFinding& finding : check(page.items)) {
            for (const std::string& net : finding.nets) {
                if (page.joinsOf.contains(net)) {
                    named.insert(net);
                }
            }
        }
        if (named.empty()) {
            break;
        }
        for (const std::string& net : named) {
            (void)Swap(page.items, net, page.labelledForms.at(net));
            page.joinsOf.erase(net);
            page.carriersOf.erase(net);
            page.piecesOf[net] = page.labelledPiecesOf.at(net);
            page.note.netsPutBack.push_back(net);
        }
    }
    Recount(page);
}

} // namespace perfboard::schematic::tidy_detail
