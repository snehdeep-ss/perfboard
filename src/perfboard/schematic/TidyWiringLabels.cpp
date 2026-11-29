// One routed net drawn (M8b2-T6a-2, T2.9b W5 and W7): which joins stay, one label a piece, and the net's
// wires in KiCad's form. See TidyWiring.hpp.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyWiring.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// One grid step of a wire, its two ends in YxLess order.
using GridStep = std::pair<PointNm, PointNm>;

GridStep StepOf(const PointNm a, const PointNm b)
{
    return YxLess(a, b) ? GridStep{a, b} : GridStep{b, a};
}

// Every grid step of the wires. A wire that is not along x or y on the grid throws (RequireGridWire, our own
// bug), so the walk always ends.
std::set<GridStep> StepsOf(const std::vector<WireNm>& wires)
{
    std::set<GridStep> steps;
    for (const WireNm& given : wires) {
        RequireGridWire(given);
        const WireNm wire = Normalized(given);
        const Direction forward = wire.aNm.yNm == wire.bNm.yNm ? Direction::k_Right : Direction::k_Down;
        for (PointNm at = wire.aNm; at != wire.bNm;) {
            const PointNm next = Step(at, forward, k_gridNm);
            steps.insert(StepOf(at, next));
            at = next;
        }
    }
    return steps;
}

// W5 point 2: the pin's wire runs straight through its whole room, so its label lies on the lane at its end;
// a staggered pin never carries one there (its label box is past its neighbour's, A5).
bool CanCarry(const PinPlace& pin, const std::set<GridStep>& steps)
{
    if (pin.kind != PinKind::k_Room || pin.isStaggered) {
        return false;
    }
    for (std::int32_t step = 0; step < pin.roomSteps; ++step) {
        const PointNm from = Step(pin.atNm, pin.outward, step * k_gridNm);
        if (!steps.contains(StepOf(from, Step(from, pin.outward, k_gridNm)))) {
            return false;
        }
    }
    return true;
}

// The joins of the net in their order, each with the two pieces it joins.
struct Join
{
    std::int32_t from = 0; // the piece that searched
    std::int32_t to = 0;   // the piece its wire reached
    const std::vector<WireNm>* wires = nullptr;
    bool isKept = true;
};

// A small union-find over the net's pieces (no recursion); a group's root is its lowest piece.
class Groups
{
public:
    Groups(const std::size_t pieces, const std::vector<Join>& joins) : m_parent(pieces)
    {
        for (std::size_t piece = 0; piece < pieces; ++piece) {
            m_parent[piece] = static_cast<std::int32_t>(piece);
        }
        for (const Join& join : joins) {
            if (join.isKept) {
                const std::int32_t a = Find(join.from);
                const std::int32_t b = Find(join.to);
                m_parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
            }
        }
    }
    [[nodiscard]] std::int32_t Find(std::int32_t piece) const
    {
        while (m_parent[static_cast<std::size_t>(piece)] != piece) {
            piece = m_parent[static_cast<std::size_t>(piece)];
        }
        return piece;
    }
    // Each group's pieces, by its root, ascending.
    [[nodiscard]] std::map<std::int32_t, std::vector<std::int32_t>> Members() const
    {
        std::map<std::int32_t, std::vector<std::int32_t>> members;
        for (std::size_t piece = 0; piece < m_parent.size(); ++piece) {
            members[Find(static_cast<std::int32_t>(piece))].push_back(static_cast<std::int32_t>(piece));
        }
        return members;
    }

private:
    std::vector<std::int32_t> m_parent;
};

// What one net is being drawn from: the router's pieces (in its order) and what W5 knows of them.
struct NetSource
{
    const SheetInputs* inputs = nullptr;
    const NetToRoute* net = nullptr;
    const NetPieces* pieces = nullptr;

    [[nodiscard]] const DrawnPiece& PieceAt(const std::int32_t index) const
    {
        return *pieces->routed.at(
            static_cast<std::size_t>(net->pieces.at(static_cast<std::size_t>(index)).id));
    }
};

// W5 point 2: the pin of a group of 2 pieces or more that carries its label: the net's label pin, else the
// group's first anchor pin (W5 point 1's order), else its first pin by PinRef; each only if it can carry one.
// A pin tried before (NetPieces::notCarriers; T2.11 T7 rule 5) is passed over while another can carry it.
const PinPlace* CarrierOf(const NetSource& source, const std::vector<std::int32_t>& group,
                          const std::set<GridStep>& steps)
{
    std::vector<const PinPlace*> able;
    for (const std::int32_t index : group) {
        for (const PinPlace* pin : source.PieceAt(index).pins) {
            if (CanCarry(*pin, steps)) {
                able.push_back(pin);
            }
        }
    }
    const std::set<PinRef>& tried = source.pieces->notCarriers;
    if (std::ranges::any_of(able, [&tried](const PinPlace* pin) { return !tried.contains(pin->pin); })) {
        std::erase_if(able, [&tried](const PinPlace* pin) { return tried.contains(pin->pin); });
    }
    const auto labelPin = std::ranges::find(able, source.pieces->labelPin, &PinPlace::pin);
    if (labelPin != able.end()) {
        return *labelPin;
    }
    const SheetInputs& inputs = *source.inputs;
    const std::string& net = source.net->name;
    std::ranges::stable_sort(able, [&](const PinPlace* a, const PinPlace* b) {
        const bool isAnchorA = IsAnchorPin(inputs, *a);
        if (isAnchorA != IsAnchorPin(inputs, *b)) {
            return isAnchorA;
        }
        return isAnchorA ? AnchorPinFirst(inputs, net, *a, *b) : a->pin < b->pin;
    });
    return able.empty() ? nullptr : able.front();
}

// The wires of the net as they stand: every piece's own (its stubs, its lane, an anchor's lane wire through
// its room) and every kept join's.
std::vector<WireNm> WiresOf(const NetToRoute& net, const std::vector<Join>& joins)
{
    std::vector<WireNm> wires;
    for (const NetPiece& piece : net.pieces) {
        wires.insert(wires.end(), piece.stubs.begin(), piece.stubs.end());
        wires.insert(wires.end(), piece.wires.begin(), piece.wires.end());
    }
    for (const Join& join : joins) {
        if (join.isKept) {
            wires.insert(wires.end(), join.wires->begin(), join.wires->end());
        }
    }
    return wires;
}

// One label: its pin and its point.
struct PlacedLabel
{
    const PinPlace* pin = nullptr;
    PointNm atNm;
};

// The net's pins on the page, every kind (a stacked pin too), each one exit of its symbol (WireTree.hpp).
std::vector<ExitPin> ExitPinsOf(const PageDrawing& page, const std::string& net)
{
    std::vector<ExitPin> exits;
    for (const PartDrawing& part : page.parts) {
        for (const PinPlace& pin : part.pins) {
            if (pin.net == net) {
                exits.push_back(ExitPin{std::format("{}:{}", pin.pin.refdes, pin.unit), pin.atNm});
            }
        }
    }
    return exits;
}

// W5: one label a piece. A group with no pin that can carry its label loses its last join (point 3), until
// each has one; each round takes back at least one join, so there are at most as many rounds as joins. Sets
// the drawing's pieces and joins taken back; gives the labels of the router's pieces.
std::vector<PlacedLabel> LabelThePieces(const NetSource& source, std::vector<Join>& joins,
                                        NetDrawing& drawing)
{
    const NetToRoute& net = *source.net;
    const PinPlace& first = *source.pieces->routed.front()->pins.front();
    std::vector<PlacedLabel> labels;
    for (std::size_t round = 0; round <= joins.size(); ++round) {
        const Groups groups(net.pieces.size(), joins);
        const std::map<std::int32_t, std::vector<std::int32_t>> members = groups.Members();
        drawing.pieces = static_cast<std::int32_t>(members.size() + source.pieces->kept.size());
        labels.clear();
        drawing.carriers.clear();
        // W5 point 4: a net with no name in one piece on the sheet has no label.
        if (IsEngineNetName(net.name) && !first.isGlobal && drawing.pieces == 1) {
            break;
        }
        const std::set<GridStep> steps = StepsOf(WiresOf(net, joins));
        bool isTakenBack = false;
        for (const auto& [root, group] : members) {
            if (group.size() == 1) {
                if (const std::optional<LabelPlace> place = LabelledFormOf(source.PieceAt(root))) {
                    labels.push_back({place->pin, place->atNm});
                }
                continue;
            }
            if (const PinPlace* carrier = CarrierOf(source, group, steps)) {
                labels.push_back({carrier, carrier->atNm});
                drawing.carriers.insert(carrier->pin);
                continue;
            }
            const auto last = std::ranges::find_if(joins.rbegin(), joins.rend(), [&](const Join& join) {
                return join.isKept && groups.Find(join.from) == root;
            });
            PB_ASSERT_ALWAYS(last != joins.rend(), "a group of two pieces or more is made by a kept join");
            last->isKept = false;
            ++drawing.takenBack;
            isTakenBack = true;
        }
        if (!isTakenBack) {
            break;
        }
    }
    return labels;
}

// W7: what joins nothing goes, back to a pin end or a label; the rest in KiCad's form, with the labels.
void AddNetItems(const SheetInputs& inputs, const PageDrawing& page, const std::string& net,
                 const std::vector<WireNm>& wires, const std::vector<PlacedLabel>& labels,
                 NetDrawing& drawing)
{
    const std::vector<ExitPin> exits = ExitPinsOf(page, net);
    std::vector<PointNm> keep;
    keep.reserve(exits.size() + labels.size());
    for (const ExitPin& pin : exits) {
        keep.push_back(pin.atNm);
    }
    for (const PlacedLabel& label : labels) {
        keep.push_back(label.atNm);
        drawing.items.push_back(LabelItem(inputs, *label.pin, label.atNm));
    }
    const NetWires canonical = CanonicalWires(PruneWires(wires, keep), exits);
    for (const WireNm& wire : canonical.wires) {
        drawing.items.push_back(WireItem(inputs.sheet, net, wire.aNm, wire.bNm));
    }
    for (const PointNm junction : canonical.junctions) {
        DrawnItem item;
        item.kind = DrawnKind::k_Junction;
        item.sheet = inputs.sheet;
        item.text = net;
        item.aNm = junction;
        drawing.items.push_back(std::move(item));
    }
}

} // namespace

NetDrawing DrawRoutedNet(const SheetInputs& inputs, const PageDrawing& page, const NetToRoute& net,
                         const RoutedNet& routed, const NetPieces& pieces)
{
    std::vector<Join> joins;
    for (const JoinAttempt& attempt : routed.attempts) {
        if (!attempt.failure) {
            joins.push_back(Join{attempt.piece, attempt.joinedTo, &attempt.wires});
        }
    }
    NetDrawing drawing;
    std::vector<PlacedLabel> labels = LabelThePieces(NetSource{&inputs, &net, &pieces}, joins, drawing);
    // The pieces kept out of the router (a staggered pin) keep their labelled form: a stub and its label.
    const bool isLabelled =
        !IsEngineNetName(net.name) || pieces.routed.front()->pins.front()->isGlobal || drawing.pieces > 1;
    std::vector<WireNm> wires = WiresOf(net, joins);
    for (const DrawnPiece* piece : pieces.kept) {
        if (const std::optional<LabelPlace> place = LabelledFormOf(*piece)) {
            wires.push_back({place->pin->atNm, place->atNm});
            if (isLabelled) {
                labels.push_back({place->pin, place->atNm});
            }
        }
    }
    AddNetItems(inputs, page, net.name, wires, labels, drawing);
    drawing.joins = static_cast<std::int32_t>(std::ranges::count_if(joins, &Join::isKept));
    return drawing;
}

} // namespace perfboard::schematic::tidy_detail
