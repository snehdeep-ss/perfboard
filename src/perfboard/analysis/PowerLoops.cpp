#include "perfboard/analysis/PowerLoops.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Wirelength.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <format>
#include <string_view>

namespace perfboard::analysis {

namespace {

constexpr std::array<std::string_view, 3> k_switchNames{"SW", "LX", "PH"};
// A controller's gate-drive pins: its switches are outside it.
constexpr std::array<std::string_view, 12> k_gateDriveNames{"HO",    "LO",    "HG",   "LG",   "DRVH", "DRVL",
                                                            "UGATE", "LGATE", "HDRV", "LDRV", "TG",   "BG"};
// Input pins: the power input names first, plain VIN only on a chip with none of them.
constexpr std::array<std::string_view, 3> k_powerInputNames{"PVIN", "PVDD", "PMID"};
constexpr std::array<std::string_view, 1> k_plainInputNames{"VIN"};
constexpr std::array<std::string_view, 4> k_allInputNames{"PVIN", "PVDD", "PMID", "VIN"};
// A 4-switch buck-boost's boost side closes its loop through the output (BQ25672's SYS).
constexpr std::array<std::string_view, 1> k_boostSideNames{"SYS"};
constexpr std::array<std::string_view, 2> k_powerGroundNames{"PGND", "PVSS"};
constexpr std::array<std::string_view, 2> k_groundNames{"GND", "VSS"};

// The pin name with KiCad's markup taken out (V_{IN} is VIN, ~{EN} is EN) and in capitals.
std::string CleanPinName(const std::string_view name)
{
    std::string out;
    out.reserve(name.size());
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        const bool isMarkup = (c == '_' || c == '^' || c == '~') && i + 1 < name.size() && name[i + 1] == '{';
        if (isMarkup || c == '{' || c == '}') {
            continue;
        }
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return out;
}

// `name` is one of `bases`, a number may follow (SW, SW1; not SWITCH or AGND).
bool IsNamed(const std::string& name, const std::span<const std::string_view> bases)
{
    return std::ranges::any_of(bases, [&name](const std::string_view base) {
        return name.starts_with(base) &&
               std::all_of(name.begin() + static_cast<std::ptrdiff_t>(base.size()), name.end(),
                           [](const char c) { return c >= '0' && c <= '9'; });
    });
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a distance: the two pads in either order
std::int64_t SquareInFrame(const model::Board& board, const model::PadIndex a, const model::PadIndex b)
{
    const model::Point p = board.GetLibPosition(a);
    const model::Point q = board.GetLibPosition(b);
    const std::int64_t dx = (p.x - q.x).GetValue();
    const std::int64_t dy = (p.y - q.y).GetValue();
    return dx * dx + dy * dy;
}

// Of `pads`, the one nearest any of `to` in the part's own frame (ties to the lower pad), or nothing.
std::optional<model::PadIndex> NearestInFrame(const model::Board& board,
                                              const std::vector<model::PadIndex>& pads,
                                              const std::span<const model::PadIndex> to)
{
    std::optional<model::PadIndex> best;
    std::int64_t bestSquare = 0;
    for (const model::PadIndex pad : pads) {
        for (const model::PadIndex target : to) {
            const std::int64_t square = SquareInFrame(board, pad, target);
            if (!best || square < bestSquare) {
                best = pad;
                bestSquare = square;
            }
        }
    }
    return best;
}

std::string PinText(const model::Design& design, const model::PadIndex pad)
{
    const std::string& name = design.padPinNames[pad.value];
    return "pin " + design.padNumbers[pad.value] + (name.empty() ? "" : " (" + name + ")");
}

bool IsOnNet(const model::Board& board, const model::PadIndex pad, const model::NetIndex net)
{
    const std::optional<model::NetIndex> padNet = board.GetNet(pad);
    return padNet && *padNet == net;
}

// The net of a pad NamedPads kept: it has one.
model::NetIndex NetOf(const model::Board& board, const model::PadIndex pad)
{
    const std::optional<model::NetIndex> net = board.GetNet(pad);
    PB_PRECONDITION(net.has_value(), "PowerLoops: a named pin with no net");
    return net.value_or(model::NetIndex{});
}

// The chip's pads whose clean name is one of `bases`, on a net, in pad order.
std::vector<model::PadIndex> NamedPads(const model::Board& board, const model::PartIndex chip,
                                       const std::span<const std::string_view> bases)
{
    const model::Design& design = board.GetDesignConst();
    std::vector<model::PadIndex> pads;
    const std::uint32_t first = board.GetFirstPad(chip).value;
    for (std::uint32_t pad = first; pad < first + board.GetPadCount(chip); ++pad) {
        if (board.GetNet({pad}) && IsNamed(CleanPinName(design.padPinNames[pad]), bases)) {
            pads.push_back({pad});
        }
    }
    return pads;
}

// The capacitors (refdes C, 2 pads) between `plusNet` and `minusNet`, in natural refdes order.
std::vector<LoopCapacitor> CapacitorsBetween(const model::Board& board,
                                             const std::vector<std::uint32_t>& caps,
                                             const model::NetIndex plusNet, const model::NetIndex minusNet)
{
    std::vector<LoopCapacitor> found;
    for (const std::uint32_t cap : caps) {
        const model::PadIndex a = board.GetFirstPad({cap});
        const model::PadIndex b{a.value + 1};
        if (IsOnNet(board, a, plusNet) && IsOnNet(board, b, minusNet)) {
            found.push_back({{cap}, a, b});
        } else if (IsOnNet(board, b, plusNet) && IsOnNet(board, a, minusNet)) {
            found.push_back({{cap}, b, a});
        }
    }
    return found;
}

// The parts of a kind (refdes `letters`, exactly 2 pads), in natural refdes order.
std::vector<std::uint32_t> TwoPadParts(const model::Board& board, const std::vector<std::uint32_t>& ordered,
                                       const std::string_view letters)
{
    const model::Design& design = board.GetDesignConst();
    std::vector<std::uint32_t> parts;
    for (const std::uint32_t part : ordered) {
        if (HasRefdesLetters(design.partRefdes[part], letters) && board.GetPadCount({part}) == 2) {
            parts.push_back(part);
        }
    }
    return parts;
}

// One switch node of a chip: its pads on the net and the inductors' pads there.
struct SwitchNode
{
    model::NetIndex net;
    std::vector<model::PadIndex> chipPads;
    std::vector<model::PadIndex> inductorPads;
    SwitchKind kind = SwitchKind::k_Buck;
    std::string kindReason; // why it is that kind; "" for a buck
};

// The nets of `pads`, which all have one (NamedPads').
std::vector<model::NetIndex> NetsOf(const model::Board& board, const std::vector<model::PadIndex>& pads)
{
    std::vector<model::NetIndex> nets;
    nets.reserve(pads.size());
    for (const model::PadIndex pad : pads) {
        nets.push_back(NetOf(board, pad));
    }
    return nets;
}

// The inductor's pad at the other end from `pad` (an inductor has exactly 2 pads).
model::PadIndex OtherEnd(const model::Board& board, const model::PadIndex pad)
{
    const std::uint32_t first = board.GetFirstPad(board.GetPart(pad)).value;
    return {pad.value == first ? first + 1 : first};
}

// Step 1's kinds (the top of PowerLoops.hpp), for every switch node of one chip.
void SetKinds(const model::Board& board, const model::PartIndex chip, std::vector<SwitchNode>& nodes)
{
    const model::Design& design = board.GetDesignConst();
    const std::string& chipName = design.partNames[chip.value];
    const std::vector<model::PadIndex> gateDrive = NamedPads(board, chip, k_gateDriveNames);
    const std::vector<model::PadIndex> inputs = NamedPads(board, chip, k_allInputNames);
    std::vector<model::PadIndex> grounds = NamedPads(board, chip, k_powerGroundNames);
    const std::vector<model::PadIndex> plainGrounds = NamedPads(board, chip, k_groundNames);
    grounds.insert(grounds.end(), plainGrounds.begin(), plainGrounds.end());
    const std::vector<model::NetIndex> inputNets = NetsOf(board, inputs);
    const std::vector<model::NetIndex> groundNets = NetsOf(board, grounds);
    for (SwitchNode& node : nodes) {
        if (!gateDrive.empty()) {
            node.kind = SwitchKind::k_Controller;
            node.kindReason =
                std::format("{} has a gate-drive {}: a controller, its switches and so its hot loop "
                            "outside it; not measured",
                            chipName, PinText(design, gateDrive.front()));
            continue;
        }
        const model::PadIndex otherEnd = OtherEnd(board, node.inductorPads.front());
        const std::optional<model::NetIndex> otherNet = board.GetNet(otherEnd);
        if (!otherNet.has_value()) {
            continue; // an inductor end on no net: nothing to read, so a buck
        }
        const model::NetIndex net = otherNet.value_or(model::NetIndex{});
        const std::string& netName = design.netNames[net.value];
        const auto isOn = [net](const std::vector<model::NetIndex>& nets) {
            return std::ranges::find(nets, net) != nets.end();
        };
        if (std::ranges::any_of(nodes, [net](const SwitchNode& other) { return other.net == net; })) {
            node.kind = SwitchKind::k_BuckBoost;
            node.kindReason =
                std::format("{}'s other end is on {}, {}'s other switch node: a buck-boost, each "
                            "side measured as a buck",
                            PadText(board, otherEnd), netName, chipName);
        } else if (isOn(inputNets)) {
            node.kind = SwitchKind::k_Boost;
            node.kindReason =
                std::format("{}'s other end is on {}, {}'s input: a boost, its hot loop on the output "
                            "side (switch, rectifier, output capacitor); not measured",
                            PadText(board, otherEnd), netName, chipName);
        } else if (isOn(groundNets)) {
            node.kind = SwitchKind::k_Inverting;
            node.kindReason =
                std::format("{}'s other end is on {}, {}'s ground: an inverting converter, its hot "
                            "loop through the output side; not measured",
                            PadText(board, otherEnd), netName, chipName);
        }
    }
}

// The chip's switch-named pads grouped by net, in the order of each net's first pad, kept where an inductor
// has a pad on the net.
std::vector<SwitchNode> SwitchNodesOf(const model::Board& board, const model::PartIndex chip,
                                      const std::vector<std::uint32_t>& inductors)
{
    std::vector<SwitchNode> nodes;
    for (const model::PadIndex pad : NamedPads(board, chip, k_switchNames)) {
        const model::NetIndex net = NetOf(board, pad);
        const auto known =
            std::ranges::find_if(nodes, [net](const SwitchNode& node) { return node.net == net; });
        if (known != nodes.end()) {
            known->chipPads.push_back(pad);
            continue;
        }
        SwitchNode node{net, {pad}, {}, SwitchKind::k_Buck, {}};
        for (const std::uint32_t inductor : inductors) {
            for (std::uint32_t k = 0; k < 2; ++k) {
                const model::PadIndex inductorPad{board.GetFirstPad({inductor}).value + k};
                if (IsOnNet(board, inductorPad, net)) {
                    node.inductorPads.push_back(inductorPad);
                }
            }
        }
        nodes.push_back(std::move(node));
    }
    std::erase_if(nodes, [](const SwitchNode& node) { return node.inductorPads.empty(); });
    SetKinds(board, chip, nodes);
    return nodes;
}

// The spec of one switch node's hot loop: its pins by name and frame, its capacitors from the netlist.
HotLoopSpec SpecOf(const model::Board& board, const model::PartIndex chip, const SwitchNode& node,
                   const bool isBuckBoost, const std::vector<std::uint32_t>& caps)
{
    const model::Design& design = board.GetDesignConst();
    const std::string& chipName = design.partNames[chip.value];
    HotLoopSpec spec{chip, node.net, node.chipPads, node.inductorPads, node.kind, std::nullopt, std::nullopt,
                     {},   {}};
    spec.reason = std::format("{}'s {} on {} meets {} (an inductor): a switch node", chipName,
                              PinText(design, node.chipPads.front()), design.netNames[node.net.value],
                              PadText(board, node.inductorPads.front()));
    if (!node.kindReason.empty()) {
        spec.reason += "; " + node.kindReason;
    }
    if (node.kind != SwitchKind::k_Buck && node.kind != SwitchKind::k_BuckBoost) {
        return spec;
    }
    std::vector<model::PadIndex> inputs = NamedPads(board, chip, k_powerInputNames);
    if (isBuckBoost) {
        const std::vector<model::PadIndex> sys = NamedPads(board, chip, k_boostSideNames);
        inputs.insert(inputs.end(), sys.begin(), sys.end());
        std::ranges::sort(inputs, {}, &model::PadIndex::value);
    }
    if (inputs.empty()) {
        inputs = NamedPads(board, chip, k_plainInputNames);
    }
    std::vector<model::PadIndex> grounds = NamedPads(board, chip, k_powerGroundNames);
    if (grounds.empty()) {
        grounds = NamedPads(board, chip, k_groundNames);
    }
    spec.input = NearestInFrame(board, inputs, node.chipPads);
    spec.ground = NearestInFrame(board, grounds, node.chipPads);
    if (!spec.input) {
        spec.reason +=
            std::format("; no input pin named PVIN, PVDD, PMID{} or VIN", isBuckBoost ? ", SYS" : "");
        return spec;
    }
    if (!spec.ground) {
        spec.reason += "; no ground pin named PGND, PVSS, GND or VSS";
        return spec;
    }
    const model::NetIndex inputNet = NetOf(board, spec.input.value());
    const model::NetIndex groundNet = NetOf(board, spec.ground.value());
    spec.reason +=
        std::format("; input {} on {} and ground {} on {}, each the nearest of its kind to the "
                    "switch pin in {}'s own frame",
                    PinText(design, spec.input.value()), design.netNames[inputNet.value],
                    PinText(design, spec.ground.value()), design.netNames[groundNet.value], chipName);
    spec.capacitors = CapacitorsBetween(board, caps, inputNet, groundNet);
    if (spec.capacitors.empty()) {
        spec.reason += "; no capacitor between those two nets, so the loop can't be closed";
    }
    return spec;
}

LoopPoints PointsOf(const model::Board& board, const LoopCapacitor& capacitor, const model::PadIndex icPin,
                    const model::PadIndex icGround)
{
    return {board.GetBoardPosition(capacitor.plus), board.GetBoardPosition(capacitor.minus),
            board.GetBoardPosition(icPin), board.GetBoardPosition(icGround)};
}

MeasuredLoop Measure(const model::Board& board, const LoopCapacitor& capacitor, const model::PadIndex icPin,
                     const model::PadIndex icGround)
{
    const LoopPoints points = PointsOf(board, capacitor, icPin, icGround);
    const LoopLength length = MeasureLoop(points);
    const core::Nm gapNm = model::RoundedDistance(points.capPlus, points.capMinus);
    const double areaNoPlaneMm2 =
        static_cast<double>(length.totalNm.GetValue()) / 2.0 * static_cast<double>(gapNm.GetValue()) / 1e12;
    return {capacitor, icPin, icGround, length, gapNm, areaNoPlaneMm2};
}

// The shortest straight line from the chip's switch pads to the inductors' pads (a spec has at least one of
// each).
core::Nm SwitchNodeNm(const model::Board& board, const HotLoopSpec& spec)
{
    PB_PRECONDITION(!spec.switchPads.empty() && !spec.inductorPads.empty(),
                    "SwitchNodeNm: an empty switch node");
    core::Nm best = model::RoundedDistance(board.GetBoardPosition(spec.switchPads.front()),
                                           board.GetBoardPosition(spec.inductorPads.front()));
    for (const model::PadIndex chipPad : spec.switchPads) {
        for (const model::PadIndex inductorPad : spec.inductorPads) {
            best = std::min(best, model::RoundedDistance(board.GetBoardPosition(chipPad),
                                                         board.GetBoardPosition(inductorPad)));
        }
    }
    return best;
}

// "5.012345 mm": a length in mm to the nm.
std::string MmText(const core::Nm length)
{
    return std::format("{:.6f} mm", static_cast<double>(length.GetValue()) / 1e6);
}

// One move of the property test; an exception if the loop got shorter.
void CheckOneMove(const model::Board& board, const LoopCapacitor& capacitor, const model::PadIndex icPin,
                  const model::PadIndex icGround, const std::string& loopName, MoveAwayCheck& check)
{
    const LoopPoints points = PointsOf(board, capacitor, icPin, icGround);
    const core::Nm before = MeasureLoop(points).totalNm;
    const core::Nm after = MeasureLoop(MovedAway(points, k_moveAwayNm)).totalNm;
    ++check.moves;
    if (after < before) {
        check.exceptions.push_back(std::format("{} on {}: {}, {} moved",
                                               board.GetDesignConst().partNames[capacitor.cap.value],
                                               loopName, MmText(before), MmText(after)));
    }
}

} // namespace

std::string_view SwitchKindName(const SwitchKind kind) noexcept
{
    switch (kind) {
    case SwitchKind::k_Buck:
        return "buck";
    case SwitchKind::k_BuckBoost:
        return "buck-boost";
    case SwitchKind::k_Boost:
        return "boost";
    case SwitchKind::k_Inverting:
        return "inverting";
    case SwitchKind::k_Controller:
        return "controller";
    }
    return "buck";
}

std::string PadText(const model::Board& board, const model::PadIndex pad)
{
    const model::Design& design = board.GetDesignConst();
    const std::string& number = design.padNumbers[pad.value];
    const std::string& name = design.padPinNames[pad.value];
    const bool isNamed = !name.empty() && name != number;
    return design.partNames[board.GetPart(pad).value] + "." + number + (isNamed ? " (" + name + ")" : "");
}

LoopLength MeasureLoop(const LoopPoints& points) noexcept
{
    const core::Nm toPin = model::RoundedDistance(points.capPlus, points.icPin);
    const core::Nm fromGround = model::RoundedDistance(points.icGround, points.capMinus);
    return {toPin, fromGround, toPin + fromGround};
}

LoopPoints MovedAway(const LoopPoints& points, const core::Nm distance) noexcept
{
    // Twice the vector from the pins' middle to the capacitor's middle (whole nm, so no rounding here).
    const std::int64_t dx =
        (points.capPlus.x + points.capMinus.x - points.icPin.x - points.icGround.x).GetValue();
    const std::int64_t dy =
        (points.capPlus.y + points.capMinus.y - points.icPin.y - points.icGround.y).GetValue();
    const std::int64_t norm =
        model::RoundedDistance({core::Nm(0), core::Nm(0)}, {core::Nm(dx), core::Nm(dy)}).GetValue();
    // distance x (dx, dy) / norm, rounded half away from zero (integers only: the same on every machine).
    const auto scaled = [norm, distance](const std::int64_t d) {
        const std::int64_t product = d * distance.GetValue();
        const std::int64_t half = norm / 2;
        return core::Nm(product >= 0 ? (product + half) / norm : -((-product + half) / norm));
    };
    const model::Point step =
        norm > 0 ? model::Point{scaled(dx), scaled(dy)} : model::Point{distance, core::Nm(0)};
    LoopPoints moved = points;
    moved.capPlus = {points.capPlus.x + step.x, points.capPlus.y + step.y};
    moved.capMinus = {points.capMinus.x + step.x, points.capMinus.y + step.y};
    return moved;
}

std::vector<HotLoopSpec> FindHotLoops(const model::Board& board)
{
    const std::vector<std::uint32_t> ordered = PartsInNaturalOrder(board);
    const std::vector<std::uint32_t> inductors = TwoPadParts(board, ordered, "L");
    const std::vector<std::uint32_t> caps = TwoPadParts(board, ordered, "C");
    std::vector<HotLoopSpec> specs;
    for (const std::uint32_t part : ordered) {
        if (board.GetPadCount({part}) < 3) {
            continue;
        }
        const std::vector<SwitchNode> nodes = SwitchNodesOf(board, {part}, inductors);
        const bool isBuckBoost = std::ranges::any_of(
            nodes, [](const SwitchNode& node) { return node.kind == SwitchKind::k_BuckBoost; });
        for (const SwitchNode& node : nodes) {
            specs.push_back(SpecOf(board, {part}, node, isBuckBoost, caps));
        }
    }
    return specs;
}

PowerLoopsResult MeasurePowerLoops(const model::Board& board, std::vector<HotLoopSpec> specs,
                                   const std::span<const DecouplingPair> pairs)
{
    PowerLoopsResult result;
    result.hotSpecs = std::move(specs);
    for (const HotLoopSpec& spec : result.hotSpecs) {
        std::optional<MeasuredLoop> shortest;
        if (spec.input.has_value() && spec.ground.has_value()) {
            const model::PadIndex input = spec.input.value();
            const model::PadIndex ground = spec.ground.value();
            for (const LoopCapacitor& capacitor : spec.capacitors) {
                const MeasuredLoop loop = Measure(board, capacitor, input, ground);
                if (!shortest || loop.length.totalNm < shortest->length.totalNm) {
                    shortest = loop;
                }
            }
        }
        if (shortest) {
            result.hotTotalNm += shortest->length.totalNm;
        }
        result.hot.push_back(shortest);
        result.switchNodeNm.push_back(SwitchNodeNm(board, spec));
        result.switchTotalNm += result.switchNodeNm.back();
    }
    for (const DecouplingPair& pair : pairs) {
        PB_PRECONDITION(pair.cap.value < board.PartCount(), "MeasurePowerLoops: a pair of another board");
        result.decoupling.push_back(
            Measure(board, {pair.cap, pair.capPower, pair.capGround}, pair.icPower, pair.icGround));
        result.decouplingTotalNm += result.decoupling.back().length.totalNm;
    }
    return result;
}

MoveAwayCheck CheckMoveAway(const model::Board& board, const PowerLoopsResult& loops)
{
    const model::Design& design = board.GetDesignConst();
    MoveAwayCheck check;
    for (const HotLoopSpec& spec : loops.hotSpecs) {
        if (!spec.input.has_value() || !spec.ground.has_value()) {
            continue;
        }
        const model::PadIndex input = spec.input.value();
        const model::PadIndex ground = spec.ground.value();
        const std::string loopName = std::format("{}'s hot loop on {}", design.partNames[spec.ic.value],
                                                 design.netNames[spec.switchNet.value]);
        for (const LoopCapacitor& capacitor : spec.capacitors) {
            CheckOneMove(board, capacitor, input, ground, loopName, check);
        }
    }
    for (const MeasuredLoop& loop : loops.decoupling) {
        const std::string loopName = std::format("its decoupling loop with {}", PadText(board, loop.icPin));
        CheckOneMove(board, loop.capacitor, loop.icPin, loop.icGround, loopName, check);
    }
    return check;
}

} // namespace perfboard::analysis
