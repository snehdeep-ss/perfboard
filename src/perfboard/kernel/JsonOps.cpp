#include "perfboard/kernel/JsonOps.hpp"

#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <array>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace perfboard::kernel {

namespace {

using Json = nlohmann::json;

// The op kinds of the proto's Op that M2 doesn't do: accepted by the codec, rejected by the planner
// (UNSUPPORTED_OP), so a caller learns "not yet" instead of "unknown field".
constexpr std::array<std::string_view, 23> k_unsupportedKinds{"define_region",
                                                              "assign_to_region",
                                                              "place_relative",
                                                              "place_on_edge",
                                                              "add_constraint",
                                                              "remove_constraint",
                                                              "set_net_class",
                                                              "add_keepout",
                                                              "set_outline",
                                                              "set_stackup",
                                                              "add_mounting_hole",
                                                              "route_connection",
                                                              "route_diff_pair",
                                                              "tune_length",
                                                              "add_via",
                                                              "delete_routing",
                                                              "add_zone",
                                                              "add_plane",
                                                              "add_stitching",
                                                              "add_test_point",
                                                              "add_fiducials",
                                                              "place_label",
                                                              "raw"};

constexpr std::array<std::string_view, 4> k_supportedKinds{"place_at", "rotate", "flip", "lock"};

Side ParseSide(const JsonReader& parent)
{
    const std::string side = parent.String("side", 32, "SIDE_UNSPECIFIED");
    if (side == "SIDE_UNSPECIFIED") {
        return Side::k_Unspecified;
    }
    if (side == "SIDE_TOP") {
        return Side::k_Top;
    }
    if (side == "SIDE_BOTTOM") {
        return Side::k_Bottom;
    }
    parent.Child("side").Fail(R"(expected "SIDE_UNSPECIFIED", "SIDE_TOP" or "SIDE_BOTTOM")");
}

std::string_view SideName(const Side side)
{
    switch (side) {
    case Side::k_Unspecified:
        return "SIDE_UNSPECIFIED";
    case Side::k_Top:
        return "SIDE_TOP";
    case Side::k_Bottom:
        return "SIDE_BOTTOM";
    }
    return "SIDE_UNSPECIFIED";
}

kicad::PointNm ParseVec2(const JsonReader& reader)
{
    reader.ExpectObject({"x_nm", "y_nm"});
    return {core::Nm(reader.Integer<std::int64_t>("x_nm", 0)),
            core::Nm(reader.Integer<std::int64_t>("y_nm", 0))};
}

Source ParseSource(const JsonReader& reader)
{
    reader.ExpectObject({"kind", "title", "locator", "quote"});
    return {reader.String("kind", k_maxLineBytes), reader.String("title", k_maxLineBytes),
            reader.String("locator", k_maxLineBytes), reader.String("quote", k_maxLineBytes)};
}

OpKind ParseKind(const JsonReader& op, const std::string& kind)
{
    const JsonReader body = op.Child(kind);
    if (kind == "place_at") {
        body.ExpectObject({"item", "position", "rotation_ddeg", "side"});
        const kicad::PointNm position =
            body.Has("position") ? ParseVec2(body.Child("position")) : kicad::PointNm{};
        return PlaceAt{ParseItemRef(body.Child("item")), position,
                       core::Ddeg(body.Integer<std::int32_t>("rotation_ddeg", 0)), ParseSide(body)};
    }
    if (kind == "rotate") {
        body.ExpectObject({"item", "rotation_ddeg"});
        return Rotate{ParseItemRef(body.Child("item")),
                      core::Ddeg(body.Integer<std::int32_t>("rotation_ddeg", 0))};
    }
    if (kind == "flip") {
        body.ExpectObject({"item"});
        return Flip{ParseItemRef(body.Child("item"))};
    }
    if (kind == "lock") {
        body.ExpectObject({"item", "locked"});
        return Lock{ParseItemRef(body.Child("item")), body.Bool("locked", false)};
    }
    return UnsupportedOp{kind}; // its body is not read: M2 doesn't model it
}

} // namespace

ItemRef ParseItemRef(const JsonReader& reader)
{
    reader.ExpectObject({"uuid", "refdes", "net", "group", "region"});
    const std::string key = reader.OnlyOneOf({"uuid", "refdes", "net", "group", "region"});
    ItemRef::Kind kind = ItemRef::Kind::k_Region;
    if (key == "uuid") {
        kind = ItemRef::Kind::k_Uuid;
    } else if (key == "refdes") {
        kind = ItemRef::Kind::k_Refdes;
    } else if (key == "net") {
        kind = ItemRef::Kind::k_Net;
    } else if (key == "group") {
        kind = ItemRef::Kind::k_Group;
    }
    return {kind, reader.String(key, k_maxLineBytes)}; // the planner checks the real limit
}

Json ItemRefToJson(const ItemRef& ref)
{
    switch (ref.kind) {
    case ItemRef::Kind::k_Uuid:
        return {{"uuid", ref.value}};
    case ItemRef::Kind::k_Refdes:
        return {{"refdes", ref.value}};
    case ItemRef::Kind::k_Net:
        return {{"net", ref.value}};
    case ItemRef::Kind::k_Group:
        return {{"group", ref.value}};
    case ItemRef::Kind::k_Region:
        return {{"region", ref.value}};
    }
    return Json::object();
}

std::string ParseBranchId(const JsonReader& request)
{
    if (!request.Has("branch")) {
        return {};
    }
    const JsonReader branch = request.Child("branch");
    branch.ExpectObject({"session_id", "branch_id"});
    return branch.String("branch_id", k_maxLineBytes);
}

Op ParseOp(const JsonReader& reader)
{
    // The op's own fields and every op kind of the proto.
    static const std::vector<std::string_view> allKinds = [] {
        std::vector<std::string_view> kinds(k_supportedKinds.begin(), k_supportedKinds.end());
        kinds.insert(kinds.end(), k_unsupportedKinds.begin(), k_unsupportedKinds.end());
        return kinds;
    }();
    static const std::vector<std::string_view> allFields = [] {
        std::vector<std::string_view> fields{"op_id", "rationale", "sources"};
        fields.insert(fields.end(), allKinds.begin(), allKinds.end());
        return fields;
    }();
    reader.ExpectObject(allFields);
    const std::string kind = reader.OnlyOneOf(allKinds);
    Op op;
    // Lengths and counts are only guarded by the line limit here: the planner checks the real limits
    // and answers with a precise error and a hint (TEXT_TOO_LONG, ...).
    op.opId = reader.String("op_id", k_maxLineBytes);
    op.rationale = reader.String("rationale", k_maxLineBytes);
    for (const JsonReader& source : reader.Array("sources", k_maxLineBytes)) {
        op.sources.push_back(ParseSource(source));
    }
    op.kind = ParseKind(reader, kind);
    return op;
}

Json OpToJson(const Op& op)
{
    Json sources = Json::array();
    for (const Source& source : op.sources) {
        sources.push_back({{"kind", source.kind},
                           {"title", source.title},
                           {"locator", source.locator},
                           {"quote", source.quote}});
    }
    Json json{{"op_id", op.opId}, {"rationale", op.rationale}, {"sources", sources}};
    std::visit(
        [&json]<typename TKind>(const TKind& kind) {
            if constexpr (std::is_same_v<TKind, PlaceAt>) {
                json["place_at"] = {
                    {"item", ItemRefToJson(kind.item)},
                    {"position",
                     {{"x_nm", kind.position.x.GetValue()}, {"y_nm", kind.position.y.GetValue()}}},
                    {"rotation_ddeg", kind.rotation.GetValue()},
                    {"side", SideName(kind.side)}};
            } else if constexpr (std::is_same_v<TKind, Rotate>) {
                json["rotate"] = {{"item", ItemRefToJson(kind.item)},
                                  {"rotation_ddeg", kind.rotation.GetValue()}};
            } else if constexpr (std::is_same_v<TKind, Flip>) {
                json["flip"] = {{"item", ItemRefToJson(kind.item)}};
            } else if constexpr (std::is_same_v<TKind, Lock>) {
                json["lock"] = {{"item", ItemRefToJson(kind.item)}, {"locked", kind.isLocked}};
            } else {
                static_assert(std::is_same_v<TKind, UnsupportedOp>, "every op kind must be written");
                json[kind.kind] = Json::object(); // never journaled (rejected); written for completeness
            }
        },
        op.kind);
    return json;
}

CheckPolicy ParseChecks(const JsonReader& reader)
{
    if (!reader.Has("checks")) {
        return {};
    }
    const JsonReader checks = reader.Child("checks");
    checks.ExpectObject({"ratsnest", "scoped_drc", "refill_zones", "render_thumbnail"});
    // The ratsnest is always updated: "ratsnest" is read only for strictness (a wrong type fails) and stays
    // true, as in api::ProtoMapping, where an unset proto bool can't be told from false.
    static_cast<void>(checks.Bool("ratsnest", true));
    return {true, checks.Bool("scoped_drc", false), checks.Bool("refill_zones", false),
            checks.Bool("render_thumbnail", false)};
}

} // namespace perfboard::kernel
