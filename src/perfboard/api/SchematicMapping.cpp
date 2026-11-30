// The proto's schematic messages into the schematic worker's JSON forms (see the header): the transaction and
// the methods' params. The worker's answers out are read in SchematicAnswerMapping.cpp (split by meaning,
// BACKLOG B864, B871 and B899, M8b2-T8). nlohmann/json stays in these two files.

#include "perfboard/api/SchematicMapping.hpp"

#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/core/Base64.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/SchematicWorker.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;
using Json = nlohmann::json;

constexpr std::size_t k_maxNameLength = 64;

// Text a caller sent may be any bytes; the worker reads UTF-8, so a bad byte is replaced, never thrown on.
std::string Dump(const Json& json)
{
    return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

// A schematic part by its one name: "R3", or "@<op_id>" for a part an earlier op added.
std::variant<std::string, kernel::ErrorInfo> PartName(const pb::ItemRef& ref, const std::string& where)
{
    if (ref.ref_case() == pb::ItemRef::kRefdes) {
        return ref.refdes();
    }
    if (ref.ref_case() == pb::ItemRef::REF_NOT_SET) {
        return MakeErrorInfo(error_code::k_emptyRef, where + " names no part",
                             R"(set its refdes ("R3", or "@<op_id>"))");
    }
    return MakeErrorInfo(
        kernel::error_code::k_refKindNotAllowed, where + " names a part by something other than refdes",
        "a schematic part is named by its refdes: \"R3\", or \"@<op_id>\" for a part an earlier op "
        "of the transaction added");
}

Json Pins(const google::protobuf::RepeatedPtrField<pb::PinRef>& pins)
{
    Json out = Json::array();
    for (const pb::PinRef& pin : pins) {
        out.push_back(Json{{"ref", pin.refdes()}, {"pin", pin.pin()}});
    }
    return out;
}

Json TextMap(const google::protobuf::Map<std::string, std::string>& map)
{
    Json out = Json::object();
    for (const auto& [key, value] : map) {
        out[key] = value;
    }
    return out;
}

// D3's marks, put into an op's body only when it has some (an op with none is the same line as before D3).
void AddShown(const google::protobuf::Map<std::string, bool>& shown, Json& body)
{
    if (shown.empty()) {
        return;
    }
    Json out = Json::object();
    for (const auto& [key, isShown] : shown) {
        out[key] = isShown;
    }
    body["shown"] = std::move(out);
}

Json AddSymbolBody(const pb::AddSymbol& symbol)
{
    Json body{{"refdes_prefix", symbol.refdes_prefix()},
              {"symbol_lib_id", symbol.symbol_lib_id()},
              {"symbol_text", symbol.symbol_text()},
              {"sheet", symbol.sheet()},
              {"fields", TextMap(symbol.fields())}};
    AddShown(symbol.shown(), body);
    return body;
}

Json SetFieldsBody(const std::string& symbol, const pb::SetFields& fields)
{
    Json body{{"symbol", symbol}, {"fields", TextMap(fields.fields())}};
    AddShown(fields.shown(), body);
    return body;
}

// One op's kind as the worker's key and body, or why it can't be one.
std::variant<std::pair<std::string, Json>, kernel::ErrorInfo> OpKind(const pb::SchOp& op,
                                                                     const std::string& where)
{
    switch (op.kind_case()) {
    case pb::SchOp::kAddSheet:
        return std::pair{std::string("add_sheet"),
                         Json{{"name", op.add_sheet().name()}, {"parent", op.add_sheet().parent()}}};
    case pb::SchOp::kAddBlock: {
        const pb::AddBlock& block = op.add_block();
        return std::pair{std::string("add_block"), Json{{"instance_name", block.instance_name()},
                                                        {"sheet", block.sheet()},
                                                        {"block_id", block.block_id()},
                                                        {"kicad_sch_fragment", block.kicad_sch_fragment()},
                                                        {"params", TextMap(block.params())},
                                                        {"port_nets", TextMap(block.port_nets())}}};
    }
    case pb::SchOp::kAddSymbol:
        return std::pair{std::string("add_symbol"), AddSymbolBody(op.add_symbol())};
    case pb::SchOp::kSetFields: {
        auto part = PartName(op.set_fields().symbol(), where);
        if (auto* error = std::get_if<kernel::ErrorInfo>(&part)) {
            return *error;
        }
        return std::pair{std::string("set_fields"),
                         SetFieldsBody(std::get<std::string>(part), op.set_fields())};
    }
    case pb::SchOp::kConnect:
        return std::pair{std::string("connect"),
                         Json{{"net", op.connect().net()}, {"pins", Pins(op.connect().pins())}}};
    case pb::SchOp::kDisconnect:
        return std::pair{std::string("disconnect"), Json{{"pins", Pins(op.disconnect().pins())}}};
    case pb::SchOp::kNameNet:
        return std::pair{std::string("name_net"), Json{{"old_name", op.name_net().old_name()},
                                                       {"new_name", op.name_net().new_name()}}};
    case pb::SchOp::kMarkNoConnect: {
        const pb::PinRef& pin = op.mark_no_connect().pin();
        return std::pair{std::string("mark_no_connect"),
                         Json{{"pin", Json{{"ref", pin.refdes()}, {"pin", pin.pin()}}}}};
    }
    case pb::SchOp::kAddTestPoint:
        return std::pair{std::string("add_sch_test_point"),
                         Json{{"net", op.add_test_point().net()}, {"label", op.add_test_point().label()}}};
    case pb::SchOp::kRemoveSymbol: {
        auto part = PartName(op.remove_symbol().symbol(), where);
        if (auto* error = std::get_if<kernel::ErrorInfo>(&part)) {
            return *error;
        }
        return std::pair{std::string("remove_symbol"), Json{{"symbol", std::get<std::string>(part)}}};
    }
    case pb::SchOp::KIND_NOT_SET:
        break;
    }
    return MakeErrorInfo(error_code::k_emptyOpKind, where + " has no kind",
                         "set one of add_sheet, add_symbol, set_fields, connect, disconnect, name_net, "
                         "mark_no_connect, remove_symbol");
}

bool IsSafeNameCharacter(const char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '_' || c == '.';
}

} // namespace

std::variant<std::string, kernel::ErrorInfo> ToWorkerTransaction(const pb::SchematicTransaction& transaction)
{
    if (transaction.dry_run()) {
        return MakeErrorInfo(error_code::k_unsupportedField, "dry_run is not supported for a schematic yet",
                             "leave it unset; a refused transaction changes nothing anyway");
    }
    if (transaction.run_erc()) {
        return MakeErrorInfo(error_code::k_unsupportedField, "run_erc is not supported yet",
                             "leave it unset and call RunErc after the transaction");
    }
    Json out{{"intent", transaction.intent()},
             {"allow_partial", transaction.allow_partial()},
             {"ops", Json::array()}};
    if (!transaction.branch().branch_id().empty()) {
        out["branch"] = transaction.branch().branch_id();
    }
    if (transaction.has_expect_revision()) {
        out["expect_revision"] = transaction.expect_revision();
    }
    for (int i = 0; i < transaction.ops_size(); ++i) {
        const pb::SchOp& op = transaction.ops(i);
        const std::string where = std::format("op {} ({})", i + 1, op.op_id());
        auto kind = OpKind(op, where);
        if (auto* error = std::get_if<kernel::ErrorInfo>(&kind)) {
            return *error;
        }
        Json body{{"op_id", op.op_id()}};
        if (!op.rationale().empty()) {
            body["rationale"] = op.rationale();
        }
        if (op.sources_size() > 0) {
            Json sources = Json::array();
            for (const pb::Source& source : op.sources()) {
                sources.push_back(Json{{"kind", source.kind()},
                                       {"title", source.title()},
                                       {"locator", source.locator()},
                                       {"quote", source.quote()}});
            }
            body["sources"] = std::move(sources);
        }
        auto& [key, value] = std::get<std::pair<std::string, Json>>(kind);
        body[key] = std::move(value);
        out["ops"].push_back(std::move(body));
    }
    return Dump(out);
}

std::string OpenNewParams()
{
    return R"({"new":true})";
}

std::string OpenProjectParams(const std::string_view projectPath)
{
    return Dump(Json{{"project", projectPath}});
}

std::string ApplyParams(const std::string_view transactionJson)
{
    return std::format(R"({{"transaction":{}}})", transactionJson);
}

std::string UndoParams(const std::uint64_t revision)
{
    return Dump(Json{{"revision", revision}});
}

std::string SheetParams(const std::string_view sheet, const std::size_t maxItems)
{
    return Dump(Json{{"sheet", sheet}, {"max_items", maxItems}});
}

std::string RenderParams(const std::string_view sheet, const bool isSvg, const std::int32_t widthPx)
{
    return Dump(Json{{"sheet", sheet}, {"format", isSvg ? "svg" : "png"}, {"width_px", widthPx}});
}

std::string SaveCopyParams(const std::string_view kicadTarget, const bool shouldAcceptLoss)
{
    if (kicadTarget.empty()) {
        return "{}";
    }
    return Dump(Json{{"kicad_target", kicadTarget}, {"accept_loss", shouldAcceptLoss}});
}

std::string LayoutParams(const google::protobuf::RepeatedPtrField<std::string>& sheets)
{
    Json names = Json::array();
    for (const std::string& sheet : sheets) {
        names.push_back(sheet);
    }
    return Dump(Json{{"sheets", std::move(names)}});
}

std::optional<kernel::ErrorInfo> CheckSchematicName(const std::string_view name)
{
    if (name.size() > k_maxNameLength || (!name.empty() && name.front() == '.') ||
        !std::ranges::all_of(name, IsSafeNameCharacter)) {
        return MakeErrorInfo(
            error_code::k_badSchematicName, std::format("the name \"{}\" can't be a file name here", name),
            std::format("use letters, digits, '-', '_' and '.', at most {}, not starting with "
                        "'.'; or leave it empty (\"{}\")",
                        k_maxNameLength, k_defaultSchematicName));
    }
    return std::nullopt;
}

} // namespace perfboard::api
