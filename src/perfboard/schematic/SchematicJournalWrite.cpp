// The journal's writer (see SchematicJournal.hpp): every line in a fixed key order. Split from the reader by
// meaning (BACKLOG B864, M8b2-T7); what the two share is in JournalJsonDetail.hpp. nlohmann/json stays in
// these two files. The transaction inside an apply entry is TransactionJson.hpp's form: this file writes it,
// and ReadTransactionJson reads it, so there is one form of a transaction, not two.

#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/JournalJsonDetail.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"

#include <format>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::schematic {

namespace {

using journal_detail::Json;

std::string Dump(const Json& json)
{
    try {
        return json.dump();
    } catch (const Json::exception& error) {
        // Only text that is not UTF-8 fails: the API's strings are UTF-8, so this is a caller's bug.
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    std::string("a schematic journal line holds text that is not UTF-8: ") +
                                        error.what());
    }
}

Json TextMapJson(const std::map<std::string, std::string>& map)
{
    Json object = Json::object();
    for (const auto& [name, value] : map) {
        object[name] = value;
    }
    return object;
}

Json ShownJson(const std::map<std::string, bool>& shown)
{
    Json object = Json::object();
    for (const auto& [name, isShown] : shown) {
        object[name] = isShown;
    }
    return object;
}

Json PinJson(const PinRef& pin)
{
    return Json{{"ref", pin.refdes}, {"pin", pin.pin}};
}

Json PinsJson(const std::vector<PinRef>& pins)
{
    Json list = Json::array();
    for (const PinRef& pin : pins) {
        list.push_back(PinJson(pin));
    }
    return list;
}

// D3's "shown" is written only when the op has a mark, so a journal with none is the same bytes as before D3
// and today's older reader still reads it (the format's version does not move).
Json AddSymbolJson(const AddSymbol& op)
{
    Json body{{"refdes_prefix", op.refdesPrefix},
              {"symbol_text", op.symbolText},
              {"symbol_lib_id", op.symbolLibId},
              {"sheet", op.sheet},
              {"fields", TextMapJson(op.fields)}};
    if (!op.shown.empty()) {
        body["shown"] = ShownJson(op.shown);
    }
    return body;
}

Json SetFieldsJson(const SetFields& op)
{
    Json body{{"symbol", op.symbol}, {"fields", TextMapJson(op.fields)}};
    if (!op.shown.empty()) {
        body["shown"] = ShownJson(op.shown);
    }
    return body;
}

// One op kind as {key, body}, with TransactionJson.hpp's keys, every key written.
std::pair<std::string_view, Json> KindJson(const SchOpKind& kind)
{
    struct Visitor
    {
        std::pair<std::string_view, Json> operator()(const AddSheet& op) const
        {
            return {"add_sheet", Json{{"name", op.name}, {"parent", op.parent}}};
        }
        std::pair<std::string_view, Json> operator()(const AddSymbol& op) const
        {
            return {"add_symbol", AddSymbolJson(op)};
        }
        std::pair<std::string_view, Json> operator()(const SetFields& op) const
        {
            return {"set_fields", SetFieldsJson(op)};
        }
        std::pair<std::string_view, Json> operator()(const Connect& op) const
        {
            return {"connect", Json{{"net", op.net}, {"pins", PinsJson(op.pins)}}};
        }
        std::pair<std::string_view, Json> operator()(const Disconnect& op) const
        {
            return {"disconnect", Json{{"pins", PinsJson(op.pins)}}};
        }
        std::pair<std::string_view, Json> operator()(const NameNet& op) const
        {
            return {"name_net", Json{{"old_name", op.oldName}, {"new_name", op.newName}}};
        }
        std::pair<std::string_view, Json> operator()(const MarkNoConnect& op) const
        {
            return {"mark_no_connect", Json{{"pin", PinJson(op.pin)}}};
        }
        std::pair<std::string_view, Json> operator()(const RemoveSymbol& op) const
        {
            return {"remove_symbol", Json{{"symbol", op.symbol}}};
        }
        std::pair<std::string_view, Json> operator()(const AddBlock& op) const
        {
            return {"add_block", Json{{"instance_name", op.instanceName},
                                      {"sheet", op.sheet},
                                      {"block_id", op.blockId},
                                      {"kicad_sch_fragment", op.kicadSchFragment},
                                      {"params", TextMapJson(op.params)},
                                      {"port_nets", TextMapJson(op.portNets)}}};
        }
        std::pair<std::string_view, Json> operator()(const AddSchTestPoint& op) const
        {
            return {"add_sch_test_point", Json{{"net", op.net}, {"label", op.label}}};
        }
    };
    return std::visit(Visitor{}, kind);
}

Json ResultJson(const SchOpResult& result)
{
    Json error = nullptr;
    if (result.error) {
        error = Json{
            {"code", result.error->code}, {"message", result.error->message}, {"hint", result.error->hint}};
    }
    return Json{{"op_id", result.opId},          {"status", journal_detail::StatusWord(result.status)},
                {"reference", result.reference}, {"error", std::move(error)},
                {"notes", result.notes},         {"nets_left_short", result.netsLeftShort}};
}

Json FactsJson(const JournalFacts& facts)
{
    return Json{{"design_digest", std::format("{:016x}", facts.designDigest)},
                {"push_count", facts.pushCount},
                {"sheets_sha256", TextMapJson(facts.sheetsSha256)},
                {"layout", facts.layoutText}};
}

} // namespace

namespace journal_detail {

std::string_view StatusWord(const SchOpResult::Status status) noexcept
{
    switch (status) {
    case SchOpResult::Status::k_Ok:
        return "ok";
    case SchOpResult::Status::k_Rejected:
        return "rejected";
    case SchOpResult::Status::k_Skipped:
        return "skipped";
    }
    return "skipped";
}

std::string_view StartWord(const JournalStart::Kind kind) noexcept
{
    switch (kind) {
    case JournalStart::Kind::k_Empty:
        return "empty";
    case JournalStart::Kind::k_Opened:
        return "opened";
    }
    return "empty";
}

Json TransactionToJson(const SchematicTransaction& transaction)
{
    Json json{{"intent", transaction.intent}, {"branch", transaction.branchId}};
    if (transaction.expectRevision) {
        json["expect_revision"] = *transaction.expectRevision;
    }
    json["allow_partial"] = transaction.isPartialAllowed;
    Json ops = Json::array();
    for (const SchOp& op : transaction.ops) {
        Json sources = Json::array();
        for (const SchSource& source : op.sources) {
            sources.push_back(Json{{"kind", source.kind},
                                   {"title", source.title},
                                   {"locator", source.locator},
                                   {"quote", source.quote}});
        }
        Json one{{"op_id", op.opId}, {"rationale", op.rationale}, {"sources", std::move(sources)}};
        auto [key, body] = KindJson(op.kind);
        one[std::string(key)] = std::move(body);
        ops.push_back(std::move(one));
    }
    json["ops"] = std::move(ops);
    return json;
}

} // namespace journal_detail

std::string ToJournalLine(const SchematicJournalHeader& header)
{
    const Json start{{"kind", journal_detail::StartWord(header.start.kind)},
                     {"path", header.start.path},
                     {"files_sha256", TextMapJson(header.start.filesSha256)}};
    return Dump(Json{{"format", journal_detail::k_format},
                     {"version", header.formatVersion},
                     {"drawing_method", header.drawingMethod},
                     {"engine_commit", header.engineCommit},
                     {"kicad_pin", header.kicadPin},
                     {"start", start},
                     {"seed", header.seed}});
}

std::string ToJournalLine(const SchematicJournalEntry& entry)
{
    Json json{{"revision", entry.revision}};
    switch (entry.kind) {
    case SchematicJournalEntry::Kind::k_Apply: {
        json["kind"] = "apply";
        json["transaction"] = journal_detail::TransactionToJson(entry.transaction);
        Json results = Json::array();
        for (const SchOpResult& result : entry.results) {
            results.push_back(ResultJson(result));
        }
        json["results"] = std::move(results);
        Json flags = Json::array();
        for (const PwrFlagNote& flag : entry.pwrFlags) {
            flags.push_back(Json{{"net", flag.net},
                                 {"pin", PinJson(flag.pin)},
                                 {"reference", flag.reference},
                                 {"why", flag.why}});
        }
        json["pwr_flags"] = std::move(flags);
        break;
    }
    case SchematicJournalEntry::Kind::k_UndoTo:
        json["kind"] = "undo_to";
        json["undo_to"] = entry.undoTo;
        break;
    case SchematicJournalEntry::Kind::k_Layout:
        json["kind"] = "layout";
        json["sheets"] = entry.sheets;
        break;
    }
    json["after"] = FactsJson(entry.after);
    return Dump(json);
}

std::string ToJournalText(const SchematicJournal& journal)
{
    std::string text = ToJournalLine(journal.GetHeaderConst());
    text += '\n';
    for (const SchematicJournalEntry& entry : journal.GetEntriesConst()) {
        text += ToJournalLine(entry);
        text += '\n';
    }
    return text;
}

} // namespace perfboard::schematic
