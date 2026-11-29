#include "perfboard/api/AiViews.hpp"

#include "perfboard/api/ClosestNames.hpp"
#include "perfboard/api/ViewJson.hpp"
#include "perfboard/core/NaturalOrder.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

bool Overlaps(const kicad::FootprintView& footprint, const pb::Box2& region)
{
    return footprint.boxMin.x.GetValue() <= region.max().x_nm() &&
           footprint.boxMax.x.GetValue() >= region.min().x_nm() &&
           footprint.boxMin.y.GetValue() <= region.max().y_nm() &&
           footprint.boxMax.y.GetValue() >= region.min().y_nm();
}

// `name`: the part's unique name, shown (with `id`) when the refdes alone can't name it.
Json ToJson(const kicad::FootprintView& footprint, const bool needsId, const std::string& name)
{
    Json item;
    item["ref"] = footprint.refdes;
    if (needsId) {
        if (name != footprint.refdes) {
            item["name"] = name; // what the net and unrouted views call it
        }
        item["id"] = footprint.id;
    }
    item["val"] = footprint.value;
    item["fp"] = footprint.library;
    item["at"] = {ToMm(footprint.placement.anchor.x), ToMm(footprint.placement.anchor.y)};
    if (footprint.placement.angle.GetValue() != 0) {
        item["rot"] = ToDegrees(footprint.placement.angle);
    }
    if (footprint.placement.isOnBottom) {
        item["bot"] = true;
    }
    if (footprint.isLockedByGroup) {
        item["lock"] = "group"; // unlocking the part alone is refused (LOCKED_BY_GROUP)
    } else if (footprint.placement.isLocked) {
        item["lock"] = true;
    }
    item["box"] = {ToMm(footprint.boxMin.x), ToMm(footprint.boxMin.y), ToMm(footprint.boxMax.x),
                   ToMm(footprint.boxMax.y)};
    item["pads"] = footprint.padCount;
    return item;
}

bool RefdesLess(const kicad::FootprintView* a, const kicad::FootprintView* b)
{
    if (a->refdes != b->refdes) {
        return core::NaturalLess(a->refdes, b->refdes);
    }
    return a->id < b->id;
}

// Whether a part on this side is covered by a rule area on these copper layers.
bool IsOnLayers(const std::vector<std::string>& layers, const bool isBottom)
{
    return std::ranges::find(layers, isBottom ? "B.Cu" : "F.Cu") != layers.end();
}

std::vector<std::uint32_t> NetParts(const model::Board& board, const std::uint32_t net)
{
    std::vector<std::uint32_t> parts;
    for (const std::uint32_t pad : board.GetNetPads({net})) {
        parts.push_back(board.GetPart({pad}).value);
    }
    return parts;
}

// A placement area holds its parts (as KiCad assigns them); any other rule area the parts on its side whose
// courtyard box touches its outline.
std::vector<std::uint32_t> AreaParts(const model::Board& board, const model::RuleArea& area)
{
    if (area.isPlacementArea) {
        return area.parts;
    }
    std::vector<std::uint32_t> parts;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        if (IsOnLayers(area.layers, board.IsBottom({p})) &&
            model::Touches(area, model::CourtyardBox(board, {p}))) {
            parts.push_back(p);
        }
    }
    return parts;
}

// The IDs of the parts a net, group or region holds in the model, sorted and once each; nothing if the board
// has nothing with that name. A group or region may also be named by its ID (when two share a name).
std::optional<std::vector<std::string>> PartsNamed(const model::Board& board, const pb::ItemRef& ref)
{
    const model::Design& design = board.GetDesignConst();
    std::vector<std::uint32_t> parts;
    bool isFound = false;
    if (ref.ref_case() == pb::ItemRef::kNet) {
        const auto net = std::ranges::find(design.netNames, BoardNetName(design.netNames, ref.net())); // B837
        isFound = net != design.netNames.end();
        if (isFound) {
            parts = NetParts(board, static_cast<std::uint32_t>(net - design.netNames.begin()));
        }
    } else if (ref.ref_case() == pb::ItemRef::kGroup) {
        for (const model::Group& group : design.groups) {
            if (group.name == ref.group() || group.id == ref.group()) {
                isFound = true;
                parts.insert(parts.end(), group.parts.begin(), group.parts.end());
            }
        }
    } else {
        for (const model::RuleArea& area : design.ruleAreas) {
            if (area.name == ref.region() || area.id == ref.region()) {
                isFound = true;
                const std::vector<std::uint32_t> inArea = AreaParts(board, area);
                parts.insert(parts.end(), inArea.begin(), inArea.end());
            }
        }
    }
    if (!isFound) {
        return std::nullopt;
    }
    std::vector<std::string> ids;
    ids.reserve(parts.size());
    for (const std::uint32_t part : parts) {
        ids.push_back(design.partIds[part]);
    }
    std::ranges::sort(ids);
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end()); // a part with two pads on the net, say
    return ids;
}

// Whether `footprint` is what `ref` names (`ids`: the parts a net, group or region holds).
bool IsMatch(const kicad::FootprintView& footprint, const pb::ItemRef& ref,
             const std::optional<std::vector<std::string>>& ids)
{
    switch (ref.ref_case()) {
    case pb::ItemRef::kUuid:
        return footprint.id == ref.uuid();
    case pb::ItemRef::kRefdes:
        return footprint.refdes == ref.refdes();
    default:
        return ids && std::ranges::binary_search(*ids, footprint.id);
    }
}

// How a name the query asked for is reported when nothing has it: refdes and uuid as given; a net, group or
// region with its kind in front ("net:VCC"), as the same text can name more than one kind.
std::string UnknownName(const pb::ItemRef& ref)
{
    switch (ref.ref_case()) {
    case pb::ItemRef::kUuid:
        return ref.uuid();
    case pb::ItemRef::kRefdes:
        return ref.refdes();
    case pb::ItemRef::kNet:
        return "net:" + ref.net();
    case pb::ItemRef::kGroup:
        return "group:" + ref.group();
    case pb::ItemRef::kRegion:
        return "region:" + ref.region();
    case pb::ItemRef::REF_NOT_SET:
        break;
    }
    return "";
}

// A refdes no part has that is a part's unique name (Design::partNames, e.g. "POLY@03d6bcdb" when several
// parts share "POLY"), as that part's id (D1-T17d); any other ref as it is.
pb::ItemRef ByUniqueName(const model::Board& board, const pb::ItemRef& ref)
{
    if (ref.ref_case() != pb::ItemRef::kRefdes || !board.FindPartsByRefdes(ref.refdes()).empty()) {
        return ref;
    }
    const std::optional<model::PartIndex> part = board.FindPartByName(ref.refdes());
    if (!part) {
        return ref;
    }
    pb::ItemRef byId;
    byId.set_uuid(board.GetDesignConst().partIds[part->value]);
    return byId;
}

// The footprints an `items` query names (once each), and the names it can't find (once each, in natural
// order).
std::vector<const kicad::FootprintView*> SelectItems(const std::vector<kicad::FootprintView>& footprints,
                                                     const model::Board& board, const pb::ItemSet& items,
                                                     std::vector<std::string>& unknown)
{
    std::vector<const kicad::FootprintView*> selected;
    for (const pb::ItemRef& asked : items.items()) {
        const pb::ItemRef ref = ByUniqueName(board, asked);
        const bool isFootprint =
            ref.ref_case() == pb::ItemRef::kUuid || ref.ref_case() == pb::ItemRef::kRefdes;
        std::optional<std::vector<std::string>> ids;
        if (!isFootprint) {
            ids = PartsNamed(board, ref);
            if (!ids) {
                unknown.push_back(UnknownName(ref));
                continue;
            }
        }
        bool found = false;
        for (const kicad::FootprintView& footprint : footprints) {
            if (IsMatch(footprint, ref, ids)) {
                selected.push_back(&footprint);
                found = true;
            }
        }
        if (isFootprint && !found) {
            unknown.push_back(UnknownName(ref));
        }
    }
    std::ranges::sort(selected, RefdesLess);
    selected.erase(std::unique(selected.begin(), selected.end()), selected.end()); // same footprint twice
    std::ranges::sort(unknown,
                      [](const std::string& x, const std::string& y) { return core::NaturalLess(x, y); });
    unknown.erase(std::unique(unknown.begin(), unknown.end()), unknown.end());
    return selected;
}

// A part's unique name from the model; nothing if the model doesn't know the ID.
std::optional<std::string> PartName(const model::Board& board, const std::string& id)
{
    const std::optional<model::PartIndex> part = board.FindPart(id);
    return part ? std::optional(board.GetDesignConst().partNames[part->value]) : std::nullopt;
}

// "pins": each pad's [number, net] in the part's pad order, at most k_pinsPerPart; pads with no net, and a
// pair already listed (a thermal pad split into pads of one number), left out; "pins_more": how many more.
void AddPinNets(Json& item, const model::Board& board, const std::string& id)
{
    const std::optional<model::PartIndex> part = board.FindPart(id);
    if (!part) {
        return;
    }
    const model::Design& design = board.GetDesignConst();
    std::set<std::pair<std::string, std::string>> listed;
    std::vector<std::pair<std::string, std::string>> pins;
    const std::uint32_t first = board.GetFirstPad(*part).value;
    for (std::uint32_t pad = first; pad < first + board.GetPadCount(*part); ++pad) {
        if (const std::optional<model::NetIndex> net = board.GetNet(model::PadIndex{pad})) {
            std::pair<std::string, std::string> pin{design.padNumbers[pad], design.netNames[net->value]};
            if (listed.insert(pin).second) {
                pins.push_back(std::move(pin));
            }
        }
    }
    Json& list = item["pins"] = Json::array();
    for (std::size_t k = 0; k < std::min(pins.size(), k_pinsPerPart); ++k) {
        list.push_back({pins[k].first, pins[k].second});
    }
    if (pins.size() > k_pinsPerPart) {
        item["pins_more"] = pins.size() - k_pinsPerPart;
    }
}

// A pad's name: "<part name>.<number>" with the part's unique name from the model ("U3.4", or
// "STITCH1@1a2b3c4d.1" for a refdes the board repeats); the refdes if the model doesn't know the part.
std::string PadName(const model::Board& board, const kicad::PadRef& pad)
{
    return PartName(board, pad.footprintId).value_or(pad.refdes) + "." + pad.number;
}

// An end's name: a pad's name, else its kind and place, e.g. "via@12.5,30.1".
std::string EndName(const model::Board& board, const kicad::ConnectionEnd& end)
{
    if (!end.pad.footprintId.empty()) {
        return PadName(board, end.pad);
    }
    return end.kind + "@" + ToMm(end.at.x).dump() + "," + ToMm(end.at.y).dump();
}

// One connection with its two ends named, the smaller name (natural order) first.
struct NamedConnection
{
    const kicad::UnroutedConnection* connection;
    std::string a;
    std::string b;
};

// Longest first, then by net, then by end names; the whole sorted list (callers cap it).
std::vector<NamedConnection> SortConnections(const std::vector<kicad::UnroutedConnection>& connections,
                                             const model::Board& board)
{
    std::vector<NamedConnection> named;
    named.reserve(connections.size());
    for (const kicad::UnroutedConnection& connection : connections) {
        std::string a = EndName(board, connection.a);
        std::string b = EndName(board, connection.b);
        if (core::NaturalLess(b, a)) {
            std::swap(a, b);
        }
        named.push_back({&connection, std::move(a), std::move(b)});
    }
    std::ranges::sort(named, [](const NamedConnection& x, const NamedConnection& y) {
        if (x.connection->length != y.connection->length) {
            return x.connection->length > y.connection->length;
        }
        if (x.connection->net != y.connection->net) {
            return core::NaturalLess(x.connection->net, y.connection->net);
        }
        if (x.a != y.a) {
            return core::NaturalLess(x.a, y.a);
        }
        return core::NaturalLess(x.b, y.b);
    });
    return named;
}

core::Nm TotalLength(const std::vector<kicad::UnroutedConnection>& connections)
{
    core::Nm total(0);
    for (const kicad::UnroutedConnection& connection : connections) {
        total += connection.length;
    }
    return total;
}

Json ConnectionsJson(const std::vector<NamedConnection>& named, const std::size_t shown, const bool withNet)
{
    Json list = Json::array();
    for (std::size_t k = 0; k < shown; ++k) {
        Json item;
        item["a"] = named[k].a;
        item["b"] = named[k].b;
        item["len_mm"] = ToMm(named[k].connection->length);
        if (withNet) {
            item["net"] = named[k].connection->net;
        }
        list.push_back(std::move(item));
    }
    return list;
}

} // namespace

ViewAnswer ViewFootprints(const std::vector<kicad::FootprintView>& footprints, const model::Board& board,
                          const pb::QueryRequest& request)
{
    std::vector<std::string> unknown;
    std::vector<const kicad::FootprintView*> matched;
    if (request.q_case() == pb::QueryRequest::kItems) {
        matched = SelectItems(footprints, board, request.items(), unknown);
    } else {
        for (const kicad::FootprintView& footprint : footprints) {
            if (Overlaps(footprint, request.region())) {
                matched.push_back(&footprint);
            }
        }
    }
    std::ranges::sort(matched, RefdesLess);
    // A few parts asked for by name also get each pin's net (D1-T16b): what a move would pull on.
    const bool withPins = request.q_case() == pb::QueryRequest::kItems && matched.size() <= k_pinNetsUpTo;

    std::map<std::string, int> refdesCount; // on the whole board: a repeated refdes needs its uuid
    for (const kicad::FootprintView& footprint : footprints) {
        ++refdesCount[footprint.refdes];
    }
    const std::size_t cap = CapOf(request.max_items());
    const std::size_t shown = std::min(cap, matched.size());

    Json view;
    Json& list = view["footprints"] = Json::array();
    for (std::size_t k = 0; k < shown; ++k) {
        const kicad::FootprintView& footprint = *matched[k];
        const std::string name = PartName(board, footprint.id).value_or(footprint.refdes);
        // The ID when a refdes is not enough: it repeats, or the model named the part apart from it (an empty
        // refdes, say).
        list.push_back(
            ToJson(footprint, refdesCount[footprint.refdes] > 1 || name != footprint.refdes, name));
        if (withPins) {
            AddPinNets(list.back(), board, footprint.id);
        }
    }
    if (shown < matched.size()) {
        view["more"] = matched.size() - shown;
    }
    if (!unknown.empty()) {
        view["unknown"] = unknown;
    }

    std::string summary = std::format("{} footprint{}{}", matched.size(), matched.size() == 1 ? "" : "s",
                                      request.q_case() == pb::QueryRequest::kRegion ? " in the region" : "");
    if (shown < matched.size()) {
        summary += std::format(", first {} shown (by refdes)", shown);
    }
    if (!unknown.empty()) {
        summary += std::format("; {} not found", unknown.size());
    }
    return {Dump(view), summary};
}

namespace {

std::string_view SourceKey(const model::PlacementSource source)
{
    switch (source) {
    case model::PlacementSource::k_Sheet:
        return "sheet";
    case model::PlacementSource::k_ComponentClass:
        return "class";
    case model::PlacementSource::k_Group:
        return "group";
    case model::PlacementSource::k_DesignBlock:
        break;
    }
    return "block";
}

Json BoxJson(const model::Box& box)
{
    return {ToMm(box.min.x), ToMm(box.min.y), ToMm(box.max.x), ToMm(box.max.y)};
}

Json RegionJson(const model::Board& board, const model::RuleArea& area, const bool needsId)
{
    Json item;
    item["name"] = area.name;
    if (!area.isNamed) {
        item["auto"] = true; // the engine named it: KiCad's area has no name
    }
    if (needsId) {
        item["id"] = area.id;
    }
    item["layers"] = area.layers;
    item["box"] = BoxJson(area.box);
    std::vector<std::string> forbidden;
    for (const auto& [isForbidden, what] :
         {std::pair{area.noFootprints, "footprints"}, std::pair{area.noPads, "pads"},
          std::pair{area.noTracks, "tracks"}, std::pair{area.noVias, "vias"},
          std::pair{area.noZoneFills, "zones"}}) {
        if (isForbidden) {
            forbidden.emplace_back(what);
        }
    }
    if (!forbidden.empty()) {
        item["no"] = forbidden;
    }
    if (area.isPlacementArea && !area.arePartsKnown) {
        item["place"] = {{SourceKey(area.source), area.sourceName}};
        item["parts_known"] = false; // a design block, or a rule KiCad couldn't compile
    } else if (area.isPlacementArea) {
        item["place"] = {{SourceKey(area.source), area.sourceName}};
        item["parts"] = area.parts.size();
        const auto outside = std::ranges::count_if(area.parts, [&](const std::uint32_t part) {
            return !model::IsBoxInside(area, model::CourtyardBox(board, {part}));
        });
        if (outside > 0) {
            item["outside"] = outside;
        }
    }
    return item;
}

template <typename TItems> std::map<std::string, int> NameCounts(const TItems& items)
{
    std::map<std::string, int> counts;
    for (const auto& item : items) {
        ++counts[item.name];
    }
    return counts;
}

} // namespace

ViewAnswer ViewRegions(const model::Board& board, const std::int32_t maxItems)
{
    const model::Design& design = board.GetDesignConst();
    const std::size_t cap = CapOf(maxItems);
    std::map<std::string, int> areaNames = NameCounts(design.ruleAreas);
    std::map<std::string, int> groupNames = NameCounts(design.groups);
    std::map<std::string, std::size_t> sheetParts;
    for (const std::string& sheet : design.partSheets) {
        ++sheetParts[sheet];
    }
    std::vector<std::pair<std::string, std::size_t>> sheets(sheetParts.begin(), sheetParts.end());
    std::ranges::sort(sheets,
                      [](const auto& a, const auto& b) { return core::NaturalLess(a.first, b.first); });

    Json view;
    AddCapped(view, "regions", design.ruleAreas, cap,
              [&](const model::RuleArea& area) { return RegionJson(board, area, areaNames[area.name] > 1); });
    AddCapped(view, "groups", design.groups, cap, [&](const model::Group& group) {
        Json item;
        item["name"] = group.name;
        if (!group.isNamed) {
            item["auto"] = true;
        }
        if (groupNames[group.name] > 1) {
            item["id"] = group.id;
        }
        item["parts"] = group.parts.size();
        if (group.isLocked) {
            item["lock"] = true;
        }
        return item;
    });
    AddCapped(view, "sheets", sheets, cap, [](const std::pair<std::string, std::size_t>& sheet) {
        return Json{{"name", sheet.first}, {"parts", sheet.second}};
    });
    const auto placement = std::ranges::count_if(design.ruleAreas, &model::RuleArea::isPlacementArea);
    std::string summary =
        std::format("{} ({} placement), {}, {}", Plural(design.ruleAreas.size(), "rule area"), placement,
                    Plural(design.groups.size(), "group"), Plural(sheets.size(), "sheet"));
    if (design.ruleAreas.size() > cap || design.groups.size() > cap || sheets.size() > cap) {
        summary += std::format("; lists capped at {}", cap);
    }
    return {Dump(view), summary};
}

ViewAnswer ViewNet(const kicad::NetView& net, const model::Board& board, const std::int32_t maxItems)
{
    const std::size_t cap = CapOf(maxItems);
    std::vector<std::string> pads;
    pads.reserve(net.pads.size());
    for (const kicad::PadRef& pad : net.pads) {
        pads.push_back(PadName(board, pad));
    }
    std::ranges::sort(pads,
                      [](const std::string& x, const std::string& y) { return core::NaturalLess(x, y); });
    const std::vector<NamedConnection> named = SortConnections(net.unrouted, board);
    const std::size_t padsShown = std::min(cap, pads.size());
    const std::size_t unroutedShown = std::min(cap, named.size());
    const Json total = ToMm(TotalLength(net.unrouted));

    Json view;
    view["net"] = net.name;
    view["pads"] =
        std::vector<std::string>(pads.begin(), pads.begin() + static_cast<std::ptrdiff_t>(padsShown));
    if (padsShown < pads.size()) {
        view["more_pads"] = pads.size() - padsShown;
    }
    view["unrouted_count"] = named.size();
    view["unrouted_mm"] = total;
    if (!named.empty()) {
        view["unrouted"] = ConnectionsJson(named, unroutedShown, /* withNet */ false);
        if (unroutedShown < named.size()) {
            view["more_unrouted"] = named.size() - unroutedShown;
        }
    }
    std::string summary = std::format("net {}: {}, {}", net.name, Plural(pads.size(), "pad"),
                                      named.empty() ? std::string("all routed")
                                                    : Plural(named.size(), "unrouted connection") + " (" +
                                                          total.dump() + " mm)");
    if (padsShown < pads.size() || unroutedShown < named.size()) {
        summary += std::format("; lists capped at {}", cap);
    }
    return {Dump(view), summary};
}

ViewAnswer ViewUnrouted(const std::vector<kicad::UnroutedConnection>& connections, const model::Board& board,
                        const std::int32_t maxItems)
{
    const std::vector<NamedConnection> named = SortConnections(connections, board);
    const std::size_t shown = std::min(CapOf(maxItems), named.size());
    const Json total = ToMm(TotalLength(connections));

    Json view;
    view["unrouted"] = ConnectionsJson(named, shown, /* withNet */ true);
    if (shown < named.size()) {
        view["more"] = named.size() - shown;
    }
    view["count"] = named.size();
    view["total_mm"] = total;

    std::string summary =
        named.empty()
            ? std::string("0 unrouted connections: all routed")
            : std::format("{}, {} mm in all", Plural(named.size(), "unrouted connection"), total.dump());
    if (shown < named.size()) {
        summary += std::format(", longest {} shown", shown);
    }
    return {Dump(view), summary};
}

} // namespace perfboard::api
