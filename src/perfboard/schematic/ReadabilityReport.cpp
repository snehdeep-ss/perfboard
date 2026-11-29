#include "perfboard/schematic/ReadabilityReport.hpp"

#include "perfboard/core/EngineException.hpp"

#include <cmath>
#include <format>
#include <nlohmann/json.hpp>
#include <sstream>

namespace perfboard::schematic {

namespace {

using Json = nlohmann::ordered_json; // keys in the order written: a fixed order

[[noreturn]] void ThrowBadLine(const std::size_t number, const std::string& line, const std::string_view why)
{
    throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                std::format("line {} ({}): {}", number, line, why));
}

std::vector<std::string> Words(const std::string& line)
{
    std::istringstream in(line);
    std::vector<std::string> words;
    for (std::string word; in >> word;) {
        words.push_back(word);
    }
    return words;
}

// Calls `onLine(number, line, words)` for every line that is not empty and not a '#' note.
template <typename TOnLine> void ForEachLine(const std::string_view text, const TOnLine& onLine)
{
    std::istringstream in{std::string(text)};
    std::size_t number = 0;
    for (std::string line; std::getline(in, line);) {
        ++number;
        const std::vector<std::string> words = Words(line);
        if (!words.empty() && !words.front().starts_with('#')) {
            onLine(number, line, words);
        }
    }
}

constexpr std::array<const char*, k_scoreCount> k_scoreNames{"R1", "R2", "R3", "R4", "R5"};

Json Rounded(const std::optional<double> value)
{
    if (!value) {
        return nullptr;
    }
    constexpr double k_thousand = 1000.0;
    return std::round(*value * k_thousand) / k_thousand;
}

std::string PinText(const std::optional<PinRef>& pin)
{
    return pin ? pin->ToText() : std::string();
}

Json RolesJson(const SheetRoles& roles)
{
    Json small = Json::array();
    for (const SmallPart& part : roles.small) {
        small.push_back(Json{{"ref", part.refdes},
                             {"group", part.group},
                             {"rule", std::string(ToString(part.rule))},
                             {"mate", part.mate},
                             {"home", part.home},
                             {"role", std::string(ToString(part.role))},
                             {"attach", PinText(part.attachPin)},
                             {"up", PinText(part.upPin)}});
    }
    return Json{{"anchors", roles.anchors}, {"small", small}};
}

Json PairsJson(const std::vector<OverlapPair>& overlaps)
{
    Json pairs = Json::array();
    for (const OverlapPair& pair : overlaps) {
        pairs.push_back(Json::array({pair.first, pair.second}));
    }
    return pairs;
}

} // namespace

std::set<PinRef> ReadSignalNetPins(const std::string_view text)
{
    std::set<PinRef> pins;
    ForEachLine(
        text, [&](const std::size_t number, const std::string& line, const std::vector<std::string>& words) {
            if (words.size() != 2) {
                ThrowBadLine(number, line, "a signal-net pin is \"<refdes> <pin>\"");
            }
            pins.insert(PinRef{words[0], words[1]});
        });
    return pins;
}

std::string ReadabilityJson(const std::string_view sheet, const ReadabilityResult& result,
                            const SheetRoles* roles, const SheetOverlaps* overlaps)
{
    const ReadabilityCounts& c = result.counts;
    const ReadabilityShown& s = result.shown;
    Json out;
    out["sheet"] = std::string(sheet);
    out["counts"] = Json{{"labels", c.labels},
                         {"signal_nets", c.signalNets},
                         {"crossings", c.crossings},
                         {"piece_wire_units", c.pieceWire},
                         {"half_perimeter_units", c.halfPerimeter},
                         {"small_with_group", c.smallWithGroup},
                         {"small_in_group", c.smallInGroup},
                         {"small_no_group", c.smallNoGroup},
                         {"signal_pins", c.signalPins},
                         {"wired_signal_pins", c.wiredSignalPins},
                         {"has_groups", c.hasGroups},
                         {"has_net_to_wire", c.hasNetToWire}};
    const std::array<Verdict, k_scoreCount> verdicts = JudgeBar(c, std::nullopt);
    Json verdictJson = Json::object();
    for (std::size_t index = 0; index < k_scoreCount; ++index) {
        out[k_scoreNames.at(index)] = Rounded(ScoreValue(c, index));
        verdictJson[k_scoreNames.at(index)] = std::string(ToString(verdicts.at(index)));
    }
    out["verdicts"] = verdictJson;
    out["shown"] = Json{{"wires", s.wires},
                        {"wire_length_units", s.wireLength},
                        {"junctions", s.junctions},
                        {"crossings_with_junction", s.crossingsWithJunction},
                        {"wired_pieces", s.wiredPieces},
                        {"zero_box_pieces", s.zeroBoxPieces},
                        {"zero_box_piece_wire_units", s.zeroBoxPieceWire},
                        {"bends", s.bends},
                        {"power_symbols", s.powerSymbols},
                        {"pwr_flags", s.pwrFlags},
                        {"power_pins", s.powerPins},
                        {"mixed_net_pieces", s.mixedNetPieces},
                        {"kicad_split_pieces", s.kicadSplitPieces},
                        {"area_width_nm", s.areaWidthNm},
                        {"area_height_nm", s.areaHeightNm},
                        {"parts", s.parts},
                        {"anchors", s.anchors},
                        {"group_not_nearest", s.groupNotNearest},
                        {"group_too_far", s.groupTooFar}};
    if (roles != nullptr) {
        out["roles"] = RolesJson(*roles);
    }
    if (overlaps != nullptr) {
        out["overlaps"] = PairsJson(overlaps->pairs);
        out["overlaps_whole_power"] = PairsJson(overlaps->wholePower);
    }
    return out.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace perfboard::schematic
