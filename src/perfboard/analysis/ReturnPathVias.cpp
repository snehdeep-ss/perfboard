#include "perfboard/analysis/ReturnPathVias.hpp"

#include "perfboard/analysis/Decoupling.hpp"
#include "perfboard/model/Wirelength.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace perfboard::analysis {

namespace {

// A track's end: where a via may join it.
struct TrackEnd
{
    std::uint32_t net = 0;
    std::int32_t layer = 0;
    model::Point at;
};

// A plane next to a layer at the via: its layer and the net of the nearest fill there.
struct NearPlane
{
    std::int32_t layer = 0;
    model::NetIndex net;
};

// A capacitor (refdes C, 2 pads, both on a net) that can carry the return from one plane net to another.
struct BridgeCapacitor
{
    model::NetIndex first;
    model::NetIndex second;
    model::Point firstAt;
    model::Point secondAt;
};

std::vector<TrackEnd> TrackEnds(const model::Copper& copper)
{
    std::vector<TrackEnd> ends;
    for (const model::CopperSegment& segment : copper.GetSegments()) {
        if (segment.net) {
            ends.push_back({segment.net->value, segment.layer, segment.start});
            ends.push_back({segment.net->value, segment.layer, segment.end});
        }
    }
    for (const model::CopperArc& arc : copper.GetArcs()) {
        if (arc.net) {
            ends.push_back({arc.net->value, arc.layer, arc.start});
            ends.push_back({arc.net->value, arc.layer, arc.end});
        }
    }
    std::ranges::sort(ends, {}, [](const TrackEnd& end) {
        return std::tuple(end.net, end.layer, model::PointOrder(end.at));
    });
    return ends;
}

std::vector<BridgeCapacitor> Capacitors(const model::Board& board)
{
    std::vector<BridgeCapacitor> capacitors;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        if (board.GetPadCount({p}) != 2 || !HasRefdesLetters(board.GetDesignConst().partRefdes[p], "C")) {
            continue;
        }
        const model::PadIndex first = board.GetFirstPad({p});
        const model::PadIndex second{first.value + 1};
        const std::optional<model::NetIndex> firstNet = board.GetNet(first);
        const std::optional<model::NetIndex> secondNet = board.GetNet(second);
        if (firstNet && secondNet) {
            capacitors.push_back(
                {*firstNet, *secondNet, board.GetBoardPosition(first), board.GetBoardPosition(second)});
        }
    }
    return capacitors;
}

// The layers (stack order) whose tracks of the via's net end within its radius of its centre.
std::vector<std::int32_t> UsedLayers(const model::Stackup& stackup, const std::vector<TrackEnd>& ends,
                                     const model::CopperVia& via, const std::uint32_t net)
{
    const auto first = std::ranges::lower_bound(ends, net, {}, &TrackEnd::net);
    const core::Nm radius(std::max<std::int64_t>(1, via.diameter.GetValue() / 2));
    std::vector<std::size_t> layers;
    for (auto end = first; end != ends.end() && end->net == net; ++end) {
        const std::optional<std::size_t> index = model::StackIndexOf(stackup, end->layer);
        if (index && model::RoundedDistance(end->at, via.at) <= radius) {
            layers.push_back(*index);
        }
    }
    std::ranges::sort(layers);
    const auto [from, to] = std::ranges::unique(layers);
    layers.erase(from, to);
    std::vector<std::int32_t> numbers;
    numbers.reserve(layers.size());
    for (const std::size_t index : layers) {
        numbers.push_back(stackup.layers[index].number);
    }
    return numbers;
}

std::vector<NearPlane> PlanesNear(const model::Stackup& stackup, const PlaneFills& fills,
                                  const std::int32_t layer, const model::Point at)
{
    std::vector<NearPlane> planes;
    for (const std::int32_t reference : ReferenceLayers(stackup, fills, layer)) {
        if (const std::optional<NearFill> near = fills.NearestFill(reference, at, k_returnReachNm)) {
            planes.push_back({reference, near->net});
        }
    }
    return planes;
}

// By pad index, 1 for a pad with a plated hole (a through-hole pin, or a via made a footprint): its hole's
// box (copper and hole, in the part's own frame) holds the pad's own place. It is on every copper layer.
std::vector<std::uint8_t> PlatedPads(const model::Board& board)
{
    std::vector<std::uint8_t> plated(board.PadCount(), 0);
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const model::HoleIndex firstHole = board.GetFirstHole({p});
        const model::PadIndex firstPad = board.GetFirstPad({p});
        for (std::uint32_t k = 0; k < board.GetPadCount({p}); ++k) {
            const model::Point at = board.GetLibPosition({firstPad.value + k});
            for (std::uint32_t h = 0; h < board.GetHoleCount({p}); ++h) {
                const model::HoleIndex hole{firstHole.value + h};
                const model::Box box = board.GetHoleLibBox(hole);
                if (board.IsHolePlated(hole) && box.min.x <= at.x && at.x <= box.max.x && box.min.y <= at.y &&
                    at.y <= box.max.y) {
                    plated[firstPad.value + k] = 1;
                }
            }
        }
    }
    return plated;
}

// What the returns are looked for among.
struct Returns
{
    const model::Board* board = nullptr;
    const model::Copper* copper = nullptr;
    const std::vector<BridgeCapacitor>* capacitors = nullptr;
    const std::vector<std::uint8_t>* platedPads = nullptr;
    // By via: the stack indices of its top and bottom layer (the layers it is on: every one between), built
    // once; nothing for a via on a layer the stackup hasn't.
    const std::vector<std::optional<std::pair<std::size_t, std::size_t>>>* viaSpans = nullptr;
};

std::vector<std::optional<std::pair<std::size_t, std::size_t>>> ViaSpans(const model::Copper& copper)
{
    std::vector<std::optional<std::pair<std::size_t, std::size_t>>> spans;
    spans.reserve(copper.GetVias().size());
    for (const model::CopperVia& via : copper.GetVias()) {
        const std::optional<std::size_t> top = model::StackIndexOf(copper.GetStackupConst(), via.topLayer);
        const std::optional<std::size_t> bottom =
            model::StackIndexOf(copper.GetStackupConst(), via.bottomLayer);
        spans.push_back(top && bottom
                            ? std::optional(std::pair(std::min(*top, *bottom), std::max(*top, *bottom)))
                            : std::nullopt);
    }
    return spans;
}

// The nearest return for one pair of planes: a via of their net on both layers or a plated through pad of
// it (on every layer), or a capacitor between their two nets (its nearer pad). Nothing: none on the board.
std::optional<core::Nm> NearestReturn(const Returns& returns, const model::Point at, const NearPlane& from,
                                      const NearPlane& to)
{
    std::optional<core::Nm> nearest;
    const auto keep = [&](const core::Nm distance) {
        nearest = nearest ? std::min(*nearest, distance) : distance;
    };
    if (from.net == to.net) {
        // The vias are sorted by net (Copper.hpp): only this net's are read.
        const std::span<const model::CopperVia> vias = returns.copper->GetVias();
        const std::int64_t order = model::NetOrder(from.net);
        const auto first = std::ranges::lower_bound(
            vias, order, {}, [](const model::CopperVia& via) { return model::NetOrder(via.net); });
        const model::Stackup& stackup = returns.copper->GetStackupConst();
        const std::optional<std::size_t> fromIndex = model::StackIndexOf(stackup, from.layer);
        const std::optional<std::size_t> toIndex = model::StackIndexOf(stackup, to.layer);
        for (auto via = first; via != vias.end() && model::NetOrder(via->net) == order; ++via) {
            const auto& span = (*returns.viaSpans)[static_cast<std::size_t>(via - vias.begin())];
            const auto isOn = [&](const std::optional<std::size_t>& index) {
                return span && index && span->first <= *index && *index <= span->second;
            };
            if (isOn(fromIndex) && isOn(toIndex)) {
                keep(model::RoundedDistance(via->at, at));
            }
        }
        for (const std::uint32_t pad : returns.board->GetNetPads(from.net)) {
            if ((*returns.platedPads)[pad] != 0) {
                keep(model::RoundedDistance(returns.board->GetBoardPosition({pad}), at));
            }
        }
        return nearest;
    }
    for (const BridgeCapacitor& capacitor : *returns.capacitors) {
        if ((capacitor.first == from.net && capacitor.second == to.net) ||
            (capacitor.first == to.net && capacitor.second == from.net)) {
            keep(std::min(model::RoundedDistance(capacitor.firstAt, at),
                          model::RoundedDistance(capacitor.secondAt, at)));
        }
    }
    return nearest;
}

double Mm(const core::Nm length)
{
    return static_cast<double>(length.GetValue()) / 1e6;
}

// The net's name split into words at anything but letters, digits, + and - (KiCad's "/MCU/USB_D+": MCU, USB,
// D+), in capitals.
std::vector<std::string> Words(const std::string_view name)
{
    std::vector<std::string> words(1);
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '+' || c == '-') {
            words.back().push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        } else if (!words.back().empty()) {
            words.emplace_back();
        }
    }
    if (words.back().empty()) {
        words.pop_back();
    }
    return words;
}

} // namespace

std::optional<std::string> LikelyFastReason(const model::Board& board, const model::NetIndex net)
{
    // Not TX or RX: a UART's lines are slow (M5-T16's review).
    static constexpr std::array<std::string_view, 26> k_fastWords{
        "USB", "D+",   "D-",   "DP",   "DM",   "DN",   "ETH",  "RMII", "RGMII",
        "MDI", "SDIO", "QSPI", "SPI",  "MOSI", "MISO", "HDMI", "MIPI", "CSI",
        "DSI", "PCIE", "LVDS", "XTAL", "XIN",  "XOUT", "OSC",  "SDRAM"};
    const model::Design& design = board.GetDesignConst();
    const std::string& name = design.netNames[net.value];
    for (const std::string& word : Words(name)) {
        if (word.find("CLK") != std::string::npos || word == "SCK" ||
            std::ranges::find(k_fastWords, word) != k_fastWords.end()) {
            return std::format("heuristic: its name {} has the word {}", name, word);
        }
    }
    if (net.value >= design.netClassOfNet.size()) {
        return std::nullopt; // the board names no net classes
    }
    const std::string& netClass = design.netClasses[design.netClassOfNet[net.value]].name;
    for (const std::string& word : Words(netClass)) {
        if (word == "USB" || word == "HS" || word == "FAST" || word == "DIFF" || word == "CLK" ||
            word.find("SPEED") != std::string::npos) {
            return std::format("heuristic: its class {} has the word {}", netClass, word);
        }
    }
    return std::nullopt;
}

std::vector<std::int32_t> ReferenceLayers(const model::Stackup& stackup, const PlaneFills& fills,
                                          const std::int32_t layer)
{
    const std::optional<std::size_t> index = model::StackIndexOf(stackup, layer);
    std::vector<std::int32_t> references;
    if (!index) {
        return references;
    }
    if (*index > 0 && fills.IsPlaneLayer(stackup.layers[*index - 1].number)) {
        references.push_back(stackup.layers[*index - 1].number);
    }
    if (*index + 1 < stackup.layers.size() && fills.IsPlaneLayer(stackup.layers[*index + 1].number)) {
        const std::int32_t below = stackup.layers[*index + 1].number;
        const bool isNearer = !references.empty() && model::LayerDistance(stackup, layer, below) <
                                                         model::LayerDistance(stackup, layer, references[0]);
        references.insert(isNearer ? references.begin() : references.end(), below);
    }
    return references;
}

namespace {

// What every via's check reads (non-owning pointers, never null).
struct ViaContext
{
    const model::Board* board = nullptr;
    const model::Copper* copper = nullptr;
    const PlaneFills* fills = nullptr;
    Returns returns;
};

std::string ChangeReason(const model::Board& board, const model::Stackup& stackup, const LayerChange& change)
{
    const std::vector<std::string>& names = board.GetDesignConst().netNames;
    const auto layerName = [&](const std::int32_t layer) {
        const std::optional<std::size_t> index = model::StackIndexOf(stackup, layer);
        return index ? stackup.layers[*index].name : std::to_string(layer);
    };
    const bool isSameNet = change.fromPlaneNet == change.toPlaneNet;
    return std::format(
        "{} goes from {} to {} at ({:.3f}, {:.3f}) mm; its planes {} ({}) and {} ({}) share "
        "no layer, and no {} "
        "within {:.2f} mm (TI SPRAAR7J p. 8: 200 mils{}); the nearest: {}",
        names[change.net.value], layerName(change.fromLayer), layerName(change.toLayer), Mm(change.at.x),
        Mm(change.at.y), layerName(change.fromReference), names[change.fromPlaneNet.value],
        layerName(change.toReference), names[change.toPlaneNet.value],
        isSameNet ? std::format("{} via or plated pad joins them", names[change.fromPlaneNet.value])
                  : "capacitor between the two nets has a pad",
        Mm(k_returnReachNm), isSameNet ? "" : ", said for vias; for a capacitor heuristic",
        change.nearestReturnNm ? std::format("{:.3f} mm", Mm(*change.nearestReturnNm))
                               : std::string("none on the board"));
}

// One change of the via, from layer `from` to the next used layer `to`: a finding, or nothing (fine). Sets
// `isNoPlaneNear` when either layer has no plane near the via (not checked).
std::optional<LayerChange> CheckChange(const ViaContext& context, const model::CopperVia& via,
                                       const model::NetIndex net, const std::int32_t from,
                                       const std::int32_t to, bool& isNoPlaneNear)
{
    const model::Stackup& stackup = context.copper->GetStackupConst();
    const std::vector<NearPlane> upper = PlanesNear(stackup, *context.fills, from, via.at);
    const std::vector<NearPlane> lower = PlanesNear(stackup, *context.fills, to, via.at);
    if (upper.empty() || lower.empty()) {
        isNoPlaneNear = true;
        return std::nullopt;
    }
    const bool isShared = std::ranges::any_of(upper, [&](const NearPlane& plane) {
        return std::ranges::find(lower, plane.layer, &NearPlane::layer) != lower.end();
    });
    if (isShared) {
        return std::nullopt; // a plane between them: the return passes round the via's own hole
    }
    std::optional<core::Nm> nearest;
    for (const NearPlane& above : upper) {
        for (const NearPlane& below : lower) {
            const std::optional<core::Nm> found = NearestReturn(context.returns, via.at, above, below);
            if (found && (!nearest || *found < *nearest)) {
                nearest = found;
            }
        }
    }
    if (nearest && *nearest <= k_returnReachNm) {
        return std::nullopt;
    }
    LayerChange change{net,
                       via.at,
                       from,
                       to,
                       upper[0].layer,
                       lower[0].layer,
                       upper[0].net,
                       lower[0].net,
                       nearest,
                       LikelyFastReason(*context.board, net),
                       ""};
    change.reason = ChangeReason(*context.board, stackup, change);
    return change;
}

} // namespace

std::vector<LayerChange> FindLayerChanges(const model::Board& board, const model::Copper& copper,
                                          const PlaneFills& fills, const std::span<const NetRoleInfo> roles,
                                          ReturnPathResult& counts)
{
    const std::vector<TrackEnd> ends = TrackEnds(copper);
    const std::vector<BridgeCapacitor> capacitors = Capacitors(board);
    const std::vector<std::uint8_t> platedPads = PlatedPads(board);
    const std::vector<std::optional<std::pair<std::size_t, std::size_t>>> viaSpans = ViaSpans(copper);
    const ViaContext context{&board, &copper, &fills, {&board, &copper, &capacitors, &platedPads, &viaSpans}};
    std::vector<LayerChange> changes;
    for (const model::CopperVia& via : copper.GetVias()) {
        if (!via.net || roles[via.net->value].role != NetRole::k_Signal) {
            continue;
        }
        const model::NetIndex net = *via.net;
        const std::vector<std::int32_t> used = UsedLayers(copper.GetStackupConst(), ends, via, net.value);
        if (used.size() < 2) {
            continue;
        }
        ++counts.signalViasChanging;
        bool isNoPlaneNear = false;
        for (std::size_t k = 0; k + 1 < used.size(); ++k) {
            if (std::optional<LayerChange> change =
                    CheckChange(context, via, net, used[k], used[k + 1], isNoPlaneNear)) {
                changes.push_back(std::move(*change));
            }
        }
        counts.viasWithNoPlaneNear += isNoPlaneNear ? 1 : 0;
    }
    std::ranges::sort(changes, {}, [](const LayerChange& change) {
        return std::tuple(change.nearestReturnNm.has_value(),
                          change.nearestReturnNm ? -change.nearestReturnNm->GetValue() : 0, change.net.value,
                          model::PointOrder(change.at), change.fromLayer);
    });
    return changes;
}

} // namespace perfboard::analysis
