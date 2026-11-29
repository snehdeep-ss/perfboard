// The homes, roles and pins of a sheet's small parts (PartRoles.hpp; T2.7 rules 4 to 6 of
// docs/plan/milestones/M8b2-readable-drawing.md).
//
// - H-a, a signal part (rule 1): the anchor of its set that is not a connector and has the fewest pins, ties
//   to the lower reference in natural order; a set of connectors only: the connector with the fewest pins.
// - H-b, rail parts (rule 2), dealt like cards, rail by rail: the rails in byte order of their names; a part
//   on two rails is dealt once, with its first rail (by name) that an anchor of its set has a pin on, and
//   then counts as a part so far on each of its rails. Each part of a rail, in natural order, goes to the
//   candidate (the set's anchors with a pin on the rail, connectors only if there is nothing else) with the
//   fewest parts so far per pin on the rail, by whole numbers multiplied across; ties: more pins on the rail,
//   then the lower reference.
// - H-c, a part behind a small part (rule 3): its mate's home, never chosen again.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/schematic/PartRolesDetail.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::roles_detail {

namespace {

std::int64_t PinsOn(const PartFacts& part, const std::string& net)
{
    return std::ranges::count(part.pins, net, &PinFacts::net);
}

std::int64_t PinCount(const SheetFacts& facts, const std::string& refdes)
{
    return static_cast<std::int64_t>(facts.parts.at(refdes).part->pins.size());
}

// H-a: the set's smallest chip; a connector only when the set has no chip.
std::string SignalHome(const SheetFacts& facts, const std::vector<std::string>& group)
{
    const bool hasChip = std::ranges::any_of(group, [](const std::string& a) { return !IsConnectorRef(a); });
    std::optional<std::string> best;
    for (const std::string& anchor : group) {
        if (hasChip && IsConnectorRef(anchor)) {
            continue;
        }
        if (!best) {
            best = anchor;
            continue;
        }
        const std::int64_t pins = PinCount(facts, anchor);
        const std::int64_t bestPins = PinCount(facts, *best);
        if (pins < bestPins || (pins == bestPins && NaturalRefLess(anchor, *best))) {
            best = anchor;
        }
    }
    return best.value_or(std::string());
}

// The rail a rule 2 part is dealt with: its first rail by name that an anchor of its set has a pin on.
std::string DealRail(const SheetFacts& facts, const SmallPart& small)
{
    for (const std::string& rail : facts.parts.at(small.refdes).rails) {
        if (std::ranges::any_of(small.group,
                                [&](const std::string& a) { return PinsOn(facts.parts.at(a), rail) > 0; })) {
            return rail;
        }
    }
    return {};
}

// One candidate for the next part of a rail: its parts so far on the rail and its pins on it.
struct Candidate
{
    std::string anchor;
    std::int64_t partsSoFar = 0;
    std::int64_t pins = 0;
};

// True when `a` takes the next part before `b`: fewer parts so far per pin on the rail (a.partsSoFar / a.pins
// against b.partsSoFar / b.pins, multiplied across: whole numbers, never a division); then more pins on the
// rail; then the lower reference.
bool IsDealtBefore(const Candidate& a, const Candidate& b)
{
    const std::int64_t perPinA = a.partsSoFar * b.pins;
    const std::int64_t perPinB = b.partsSoFar * a.pins;
    if (perPinA != perPinB) {
        return perPinA < perPinB;
    }
    if (a.pins != b.pins) {
        return a.pins > b.pins;
    }
    return NaturalRefLess(a.anchor, b.anchor);
}

using RailCounts = std::map<std::pair<std::string, std::string>, std::int64_t>; // (anchor, rail)

// H-b for one part on its rail: the candidate it goes to.
std::string DealOne(const SheetFacts& facts, const SmallPart& small, const std::string& rail,
                    const RailCounts& counts)
{
    std::vector<std::string> candidates;
    for (const bool isConnectorPass : {false, true}) {
        for (const std::string& anchor : small.group) {
            if (IsConnectorRef(anchor) == isConnectorPass && PinsOn(facts.parts.at(anchor), rail) > 0) {
                candidates.push_back(anchor);
            }
        }
        if (!candidates.empty()) {
            break;
        }
    }
    std::optional<Candidate> best;
    for (const std::string& anchor : candidates) {
        const auto found = counts.find({anchor, rail});
        Candidate candidate{anchor, found == counts.end() ? 0 : found->second,
                            PinsOn(facts.parts.at(anchor), rail)};
        if (!best || IsDealtBefore(candidate, *best)) {
            best = std::move(candidate);
        }
    }
    return best ? best->anchor : std::string();
}

void DealRailParts(const SheetFacts& facts, std::vector<SmallPart>& small)
{
    std::map<std::string, std::vector<SmallPart*>> byRail; // rails in byte order; parts in natural order
    for (SmallPart& part : small) {
        if (part.rule == GroupRule::k_Rail) {
            byRail[DealRail(facts, part)].push_back(&part);
        }
    }
    RailCounts counts;
    for (auto& [rail, parts] : byRail) {
        for (SmallPart* part : parts) {
            part->home = DealOne(facts, *part, rail, counts);
            // DealRail picked a rail an anchor of the set has a pin on, so there is a candidate.
            PB_ASSERT_ALWAYS(!part->home.empty(), "DealRailParts: a rail part with no candidate");
            for (const std::string& each : facts.parts.at(part->refdes).rails) {
                ++counts[{part->home, each}]; // a part so far on each of its rails
            }
        }
    }
}

// The first pin (PinRef order) of `part` on one of `nets`.
std::optional<PinRef> FirstPinOn(const PartFacts& part, const std::set<std::string>& nets)
{
    std::optional<PinRef> first;
    for (const PinFacts& pin : part.pins) {
        if (nets.contains(pin.net) && (!first || pin.pin < *first)) {
            first = pin.pin;
        }
    }
    return first;
}

std::set<std::string> SharedNets(const std::set<std::string>& a, const std::set<std::string>& b)
{
    std::set<std::string> shared;
    std::ranges::set_intersection(a, b, std::inserter(shared, shared.end()));
    return shared;
}

// Up first: a positive rail, then any net that is not power (or no net), then ground, then a negative rail.
int UpRank(const std::optional<NetKind> kind) noexcept
{
    if (!kind) {
        return 2;
    }
    switch (*kind) {
    case NetKind::k_PositiveRail:
        return 3;
    case NetKind::k_Signal:
    case NetKind::k_OnePin:
        return 2;
    case NetKind::k_Ground:
        return 1;
    case NetKind::k_NegativeRail:
        return 0;
    }
    return 2;
}

// The pin drawn up: the highest UpRank; one rank by the net's name in bytes, then by PinRef. A part has a
// pin.
std::optional<PinRef> UpPinOf(const PartFacts& part)
{
    std::optional<std::size_t> best;
    for (std::size_t index = 0; index < part.pins.size(); ++index) {
        const PinFacts& pin = part.pins[index];
        if (!best) {
            best = index;
            continue;
        }
        const PinFacts& other = part.pins[*best];
        const int rank = UpRank(pin.kind);
        const int otherRank = UpRank(other.kind);
        if (rank > otherRank ||
            (rank == otherRank && (pin.net < other.net || (pin.net == other.net && pin.pin < other.pin)))) {
            best = index;
        }
    }
    return best ? std::optional<PinRef>(part.pins[*best].pin) : std::nullopt;
}

bool IsPower(const std::optional<NetKind> kind) noexcept
{
    return kind && (*kind == NetKind::k_Ground || *kind == NetKind::k_PositiveRail ||
                    *kind == NetKind::k_NegativeRail);
}

// The role of a part with a group by rule 1 or 3 (it has a pin on a signal net).
PartRole SignalRole(const PartFacts& part)
{
    if (part.pins.size() == 1) {
        return PartRole::k_Tap;
    }
    if (part.pins.size() != 2) {
        return PartRole::k_Cluster;
    }
    const PinFacts& a = part.pins[0];
    const PinFacts& b = part.pins[1];
    const bool isSignalA = a.kind == NetKind::k_Signal;
    const PinFacts& signal = isSignalA ? a : b;
    const PinFacts& far = isSignalA ? b : a;
    if (IsPower(far.kind)) {
        return PartRole::k_Tap;
    }
    return far.net == signal.net ? PartRole::k_Cluster : PartRole::k_Series;
}

} // namespace

void FindHomes(const SheetFacts& facts, std::vector<SmallPart>& small)
{
    for (SmallPart& part : small) {
        if (part.rule == GroupRule::k_SignalNets) {
            part.home = SignalHome(facts, part.group);
        }
    }
    DealRailParts(facts, small);
    for (SmallPart& part : small) {
        if (part.rule == GroupRule::k_BehindSmall) {
            const auto mate = std::ranges::find(small, part.mate, &SmallPart::refdes);
            part.home = mate->home; // H-c: the mate's home, never chosen again
        }
    }
}

void FindRoleAndPins(const SheetFacts& facts, SmallPart& small)
{
    const PartFacts& own = facts.parts.at(small.refdes);
    switch (small.rule) {
    case GroupRule::k_None:
        small.role = PartRole::k_Loose;
        return;
    case GroupRule::k_Rail: {
        // 2 pins, one on ground: the other is on a rail, since a rule 2 part has one.
        const bool isDecoupling =
            own.pins.size() == 2 &&
            std::ranges::any_of(own.pins, [](const PinFacts& pin) { return pin.kind == NetKind::k_Ground; });
        small.role = isDecoupling ? PartRole::k_Decoupling : PartRole::k_RailOther;
        PB_ASSERT_ALWAYS(!small.home.empty(), "FindRoleAndPins: a rail part with no home");
        // At the supply pin it was given to: the home's first pin on the rail it was dealt on (the lead,
        // 2026-11-22), not on its other rail.
        small.attachPin = FirstPinOn(facts.parts.at(small.home), {DealRail(facts, small)});
        small.upPin = UpPinOf(own);
        return;
    }
    case GroupRule::k_SignalNets:
        PB_ASSERT_ALWAYS(!small.home.empty(), "FindRoleAndPins: a signal part with no home");
        small.attachPin = FirstPinOn(facts.parts.at(small.home),
                                     SharedNets(own.signalNets, facts.parts.at(small.home).signalNets));
        break;
    case GroupRule::k_BehindSmall:
        small.attachPin = FirstPinOn(facts.parts.at(small.mate),
                                     SharedNets(own.signalNets, facts.parts.at(small.mate).signalNets));
        break;
    }
    small.role = SignalRole(own);
    if (small.role == PartRole::k_Tap && own.pins.size() == 2) {
        small.upPin = UpPinOf(own);
    }
}

} // namespace perfboard::schematic::roles_detail
