// Schematic transactions and requests read from JSON lines (see the header); the reports' lines are written
// in TransactionReportJson.cpp (split by meaning, BACKLOG B899, M8b2-T8).

#include "perfboard/schematic/TransactionJson.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace perfboard::schematic {

namespace {

using Json = nlohmann::json;

// The op kinds' keys, the proto's names.
constexpr std::array<std::string_view, 10> k_opKinds{
    "add_sheet", "add_symbol",      "set_fields",    "connect",   "disconnect",
    "name_net",  "mark_no_connect", "remove_symbol", "add_block", "add_sch_test_point"};

// A reason the line is not a transaction; caught at the top and returned as text.
class BadJson : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

const Json& Object(const Json& value, const std::string_view where)
{
    if (!value.is_object()) {
        throw BadJson(std::format("{} is not a JSON object", where));
    }
    return value;
}

// Refuses a key that is not one of `known`.
void OnlyKeys(const Json& object, const std::string_view where,
              const std::initializer_list<std::string_view> known)
{
    for (const auto& [key, value] : object.items()) {
        if (std::ranges::find(known, std::string_view(key)) == known.end()) {
            throw BadJson(std::format(R"({} has an unknown key "{}")", where, key));
        }
    }
}

std::string Text(const Json& object, const std::string_view key, const std::string_view where,
                 const bool isRequired = false)
{
    const auto found = object.find(key);
    if (found == object.end()) {
        if (isRequired) {
            throw BadJson(std::format(R"({} has no "{}")", where, key));
        }
        return {};
    }
    if (!found->is_string()) {
        throw BadJson(std::format(R"({}'s "{}" is not a string)", where, key));
    }
    return found->get<std::string>();
}

std::map<std::string, std::string> Fields(const Json& object, const std::string_view where)
{
    std::map<std::string, std::string> fields;
    const auto found = object.find("fields");
    if (found == object.end()) {
        return fields;
    }
    for (const auto& [name, value] : Object(*found, std::string(where) + "'s fields").items()) {
        if (!value.is_string()) {
            throw BadJson(std::format(R"({}'s field "{}" is not a string)", where, name));
        }
        fields.emplace(name, value.get<std::string>());
    }
    return fields;
}

// D3: the op's "shown" marks, by field name; none when the key is left out (the default marks).
std::map<std::string, bool> Shown(const Json& object, const std::string_view where)
{
    std::map<std::string, bool> shown;
    const auto found = object.find("shown");
    if (found == object.end()) {
        return shown;
    }
    for (const auto& [name, value] : Object(*found, std::string(where) + "'s shown").items()) {
        if (!value.is_boolean()) {
            throw BadJson(std::format(R"({}'s shown "{}" is not true or false)", where, name));
        }
        shown.emplace(name, value.get<bool>());
    }
    return shown;
}

PinRef ReadPin(const Json& value, const std::string_view where)
{
    OnlyKeys(Object(value, where), where, {"ref", "pin"});
    return PinRef{Text(value, "ref", where, true), Text(value, "pin", where, true)};
}

std::vector<PinRef> ReadPins(const Json& object, const std::string_view where)
{
    const auto found = object.find("pins");
    if (found == object.end() || !found->is_array()) {
        throw BadJson(std::format(R"({} has no "pins" list)", where));
    }
    std::vector<PinRef> pins;
    for (const Json& pin : *found) {
        pins.push_back(ReadPin(pin, std::string(where) + "'s pin"));
    }
    return pins;
}

std::map<std::string, std::string> TextMap(const Json& object, const std::string_view key,
                                           const std::string& where)
{
    std::map<std::string, std::string> map;
    const auto found = object.find(key);
    if (found != object.end()) {
        for (const auto& [name, value] : Object(*found, where).items()) {
            if (!value.is_string()) {
                throw BadJson(std::format(R"({}'s {} "{}" is not a string)", where, key, name));
            }
            map.emplace(name, value.get<std::string>());
        }
    }
    return map;
}

SchOpKind ReadKind(const std::string& key, const Json& body, const std::string& where)
{
    Object(body, where);
    if (key == "add_sheet") {
        OnlyKeys(body, where, {"name", "parent"});
        return AddSheet{Text(body, "name", where, true), Text(body, "parent", where)};
    }
    if (key == "add_symbol") {
        OnlyKeys(body, where, {"refdes_prefix", "symbol_text", "symbol_lib_id", "sheet", "fields", "shown"});
        return AddSymbol{Text(body, "refdes_prefix", where, true),
                         Text(body, "symbol_lib_id", where),
                         Text(body, "symbol_text", where),
                         Text(body, "sheet", where),
                         Fields(body, where),
                         Shown(body, where)};
    }
    if (key == "set_fields") {
        OnlyKeys(body, where, {"symbol", "fields", "shown"});
        return SetFields{Text(body, "symbol", where, true), Fields(body, where), Shown(body, where)};
    }
    if (key == "connect") {
        OnlyKeys(body, where, {"net", "pins"});
        return Connect{ReadPins(body, where), Text(body, "net", where, true)};
    }
    if (key == "disconnect") {
        OnlyKeys(body, where, {"pins"});
        return Disconnect{ReadPins(body, where)};
    }
    if (key == "name_net") {
        OnlyKeys(body, where, {"old_name", "new_name"});
        return NameNet{Text(body, "old_name", where, true), Text(body, "new_name", where, true)};
    }
    if (key == "mark_no_connect") {
        OnlyKeys(body, where, {"pin"});
        if (!body.contains("pin")) {
            throw BadJson(where + R"( has no "pin")");
        }
        return MarkNoConnect{ReadPin(body.at("pin"), where + "'s pin")};
    }
    if (key == "remove_symbol") {
        OnlyKeys(body, where, {"symbol"});
        return RemoveSymbol{Text(body, "symbol", where, true)};
    }
    if (key == "add_block") {
        OnlyKeys(body, where,
                 {"instance_name", "sheet", "block_id", "kicad_sch_fragment", "params", "port_nets"});
        return AddBlock{Text(body, "instance_name", where), Text(body, "sheet", where),
                        Text(body, "block_id", where),      Text(body, "kicad_sch_fragment", where),
                        TextMap(body, "params", where),     TextMap(body, "port_nets", where)};
    }
    OnlyKeys(body, where, {"net", "label"});
    return AddSchTestPoint{Text(body, "net", where), Text(body, "label", where)};
}

SchOp ReadOp(const Json& value, const std::size_t index)
{
    const std::string where = std::format("op {}", index + 1);
    Object(value, where);
    SchOp op;
    std::string kind;
    for (const auto& [key, body] : value.items()) {
        if (key == "op_id" || key == "rationale" || key == "sources") {
            continue;
        }
        if (std::ranges::find(k_opKinds, std::string_view(key)) == k_opKinds.end()) {
            throw BadJson(std::format(R"({} has an unknown key "{}")", where, key));
        }
        if (!kind.empty()) {
            throw BadJson(std::format(R"({} has two kinds, "{}" and "{}")", where, kind, key));
        }
        kind = key;
    }
    if (kind.empty()) {
        throw BadJson(where + " has no op kind (add_symbol, connect, ...)");
    }
    op.opId = Text(value, "op_id", where, true);
    op.rationale = Text(value, "rationale", where);
    if (const auto sources = value.find("sources"); sources != value.end()) {
        if (!sources->is_array()) {
            throw BadJson(where + R"('s "sources" is not a list)");
        }
        for (const Json& source : *sources) {
            const std::string sourceWhere = where + "'s source";
            OnlyKeys(Object(source, sourceWhere), sourceWhere, {"kind", "title", "locator", "quote"});
            op.sources.push_back(
                SchSource{Text(source, "kind", sourceWhere), Text(source, "title", sourceWhere),
                          Text(source, "locator", sourceWhere), Text(source, "quote", sourceWhere)});
        }
    }
    op.kind = ReadKind(kind, value.at(kind), std::format("{} ({})", where, kind));
    return op;
}

SchematicTransaction ReadTransaction(const Json& value)
{
    OnlyKeys(Object(value, "the transaction"), "the transaction",
             {"intent", "branch", "expect_revision", "allow_partial", "ops"});
    SchematicTransaction transaction;
    transaction.intent = Text(value, "intent", "the transaction");
    transaction.branchId = Text(value, "branch", "the transaction");
    if (const auto revision = value.find("expect_revision"); revision != value.end()) {
        if (!revision->is_number_unsigned()) {
            throw BadJson(R"(the transaction's "expect_revision" is not a whole number of 0 or more)");
        }
        transaction.expectRevision = revision->get<std::uint64_t>();
    }
    if (const auto partial = value.find("allow_partial"); partial != value.end()) {
        if (!partial->is_boolean()) {
            throw BadJson(R"(the transaction's "allow_partial" is not true or false)");
        }
        transaction.isPartialAllowed = partial->get<bool>();
    }
    const auto ops = value.find("ops");
    if (ops == value.end() || !ops->is_array()) {
        throw BadJson(R"(the transaction has no "ops" list)");
    }
    for (std::size_t index = 0; index < ops->size(); ++index) {
        transaction.ops.push_back(ReadOp(ops->at(index), index));
    }
    return transaction;
}

// M8b2-T8: {"layout": {"sheets": [...]}} ("sheets" may be left out: every page).
LayoutRequest ReadLayoutRequest(const Json& value)
{
    OnlyKeys(value, "the layout request", {"layout"});
    const Json& body = Object(value.at("layout"), "the layout request's \"layout\"");
    OnlyKeys(body, "the layout request's \"layout\"", {"sheets"});
    LayoutRequest request;
    if (!body.contains("sheets")) {
        return request;
    }
    const Json& sheets = body.at("sheets");
    if (!sheets.is_array() ||
        !std::ranges::all_of(sheets, [](const Json& sheet) { return sheet.is_string(); })) {
        throw BadJson(R"(the layout request's "sheets" is not a list of sheet names)");
    }
    for (const Json& sheet : sheets) {
        request.sheets.push_back(sheet.get<std::string>());
    }
    return request;
}

// The line as JSON, refusing a key given twice in one object (nlohmann/json would keep the last one
// silently): the first repeated key, by the parser's own events.
Json ParseWithoutRepeatedKeys(const std::string_view line)
{
    std::vector<std::set<std::string>> keysOfOpenObjects;
    std::string repeated;
    const Json::parser_callback_t check = [&](int /*depth*/, const Json::parse_event_t event, Json& parsed) {
        if (event == Json::parse_event_t::object_start) {
            keysOfOpenObjects.emplace_back();
        } else if (event == Json::parse_event_t::object_end && !keysOfOpenObjects.empty()) {
            keysOfOpenObjects.pop_back();
        } else if (event == Json::parse_event_t::key && !keysOfOpenObjects.empty() &&
                   !keysOfOpenObjects.back().insert(parsed.get<std::string>()).second && repeated.empty()) {
            repeated = parsed.get<std::string>();
        }
        return true;
    };
    Json value = Json::parse(line, check);
    if (!repeated.empty()) {
        throw BadJson(std::format(R"(the key "{}" is given twice in one object)", repeated));
    }
    return value;
}

} // namespace

std::variant<SchematicTransaction, std::string> ReadTransactionJson(const std::string_view line)
{
    try {
        return ReadTransaction(ParseWithoutRepeatedKeys(line));
    } catch (const BadJson& error) {
        return std::string(error.what());
    } catch (const Json::exception& error) {
        return "not JSON: " + std::string(error.what());
    }
}

std::variant<SchematicRequest, std::string> ReadRequestJson(const std::string_view line)
{
    try {
        const Json value = ParseWithoutRepeatedKeys(line);
        if (value.is_object() && value.contains("layout")) {
            return SchematicRequest(ReadLayoutRequest(value));
        }
        if (!value.is_object() || !value.contains("undo_to")) {
            return SchematicRequest(ReadTransaction(value));
        }
        OnlyKeys(value, "the undo request", {"undo_to"});
        const Json& revision = value.at("undo_to");
        if (!revision.is_number_unsigned()) {
            throw BadJson(R"(the undo request's "undo_to" is not a whole number of 0 or more)");
        }
        return SchematicRequest(UndoToRequest{revision.get<std::uint64_t>()});
    } catch (const BadJson& error) {
        return std::string(error.what());
    } catch (const Json::exception& error) {
        return "not JSON: " + std::string(error.what());
    }
}

} // namespace perfboard::schematic
