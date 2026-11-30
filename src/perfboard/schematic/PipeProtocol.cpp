// The worker's pipe lines (see the header). nlohmann/json stays in this file.

#include "perfboard/schematic/PipeProtocol.hpp"

#include "perfboard/core/Base64.hpp"

#include <algorithm>
#include <format>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace perfboard::schematic {

namespace {

using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json; // answers: keys in the order written

constexpr std::string_view k_requestHint =
    R"(send one JSON object a line: {"id": n, "method": ..., "params": {...}})";

// A reason the line is no request; caught below and answered.
class BadRequest : public std::runtime_error
{
public:
    BadRequest(std::string_view code, const std::string& message) : std::runtime_error(message), m_code(code)
    {
    }
    [[nodiscard]] std::string_view GetCode() const noexcept { return m_code; }

private:
    std::string_view m_code;
};

void OnlyKeys(const Json& object, const std::string& where,
              const std::initializer_list<std::string_view> known)
{
    for (const auto& [key, value] : object.items()) {
        if (std::ranges::find(known, std::string_view(key)) == known.end()) {
            throw BadRequest(pipe_error_code::k_badRequest,
                             std::format(R"({} has an unknown key "{}")", where, key));
        }
    }
}

std::string Text(const Json& object, const char* key, const std::string& where)
{
    const auto found = object.find(key);
    if (found == object.end()) {
        return {};
    }
    if (!found->is_string()) {
        throw BadRequest(pipe_error_code::k_badRequest,
                         std::format(R"({}'s "{}" is not a string)", where, key));
    }
    return found->get<std::string>();
}

std::uint64_t Whole(const Json& object, const char* key, const std::string& where)
{
    const auto found = object.find(key);
    if (found == object.end()) {
        return 0;
    }
    if (!found->is_number_unsigned()) {
        throw BadRequest(pipe_error_code::k_badRequest,
                         std::format(R"({}'s "{}" is not a whole number of 0 or more)", where, key));
    }
    return found->get<std::uint64_t>();
}

bool Flag(const Json& object, const char* key, const std::string& where)
{
    const auto found = object.find(key);
    if (found == object.end()) {
        return false;
    }
    if (!found->is_boolean()) {
        throw BadRequest(pipe_error_code::k_badRequest,
                         std::format(R"({}'s "{}" is not true or false)", where, key));
    }
    return found->get<bool>();
}

OpenParams ReadOpen(const Json& params)
{
    OnlyKeys(params, "open's params", {"new", "project"});
    OpenParams open;
    if (const auto isNew = params.find("new"); isNew != params.end()) {
        if (!isNew->is_boolean() || !isNew->get<bool>()) {
            throw BadRequest(pipe_error_code::k_badRequest, R"(open's "new" must be true)");
        }
        open.isNew = true;
    }
    open.projectPath = Text(params, "project", "open's params");
    if (open.isNew == !open.projectPath.empty()) {
        throw BadRequest(pipe_error_code::k_badRequest, R"(open takes exactly one of "new" and "project")");
    }
    return open;
}

ApplyParams ReadApply(const Json& params)
{
    OnlyKeys(params, "apply's params", {"transaction"});
    const auto transaction = params.find("transaction");
    if (transaction == params.end()) {
        throw BadRequest(pipe_error_code::k_badRequest, R"(apply's params have no "transaction")");
    }
    auto read = ReadTransactionJson(transaction->dump());
    if (auto* reason = std::get_if<std::string>(&read)) {
        throw BadRequest(pipe_error_code::k_badRequest, "apply's transaction: " + *reason);
    }
    return ApplyParams{std::get<SchematicTransaction>(std::move(read))};
}

// M8b2-T8: layout's params are a run file's layout request's body, read by the same reader (one rule).
LayoutParams ReadLayout(const Json& params)
{
    auto read = ReadRequestJson(Json{{"layout", params}}.dump());
    if (auto* reason = std::get_if<std::string>(&read)) {
        throw BadRequest(pipe_error_code::k_badRequest, "layout's params: " + *reason);
    }
    return LayoutParams{std::get<LayoutRequest>(std::get<SchematicRequest>(std::move(read))).sheets};
}

RenderParams ReadRender(const Json& params)
{
    OnlyKeys(params, "render's params", {"sheet", "format", "width_px"});
    RenderParams render;
    render.sheet = Text(params, "sheet", "render's params");
    const std::string format = Text(params, "format", "render's params");
    if (format != "png" && format != "svg" && !format.empty()) {
        throw BadRequest(pipe_error_code::k_badRequest, R"(render's "format" is not "png" or "svg")");
    }
    render.isSvg = format == "svg";
    const std::uint64_t width = Whole(params, "width_px", "render's params");
    if (width > static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
        throw BadRequest(pipe_error_code::k_badRequest, R"(render's "width_px" is too large)");
    }
    render.widthPx = static_cast<std::int32_t>(width);
    return render;
}

PipeParams ReadParams(const std::string& method, const Json& params)
{
    if (method == "open") {
        return ReadOpen(params);
    }
    if (method == "apply") {
        return ReadApply(params);
    }
    if (method == "undo_to") {
        OnlyKeys(params, "undo_to's params", {"revision"});
        if (!params.contains("revision")) {
            throw BadRequest(pipe_error_code::k_badRequest, R"(undo_to's params have no "revision")");
        }
        return UndoParams{Whole(params, "revision", "undo_to's params")};
    }
    if (method == "sheet") {
        OnlyKeys(params, "sheet's params", {"sheet", "max_items"});
        if (Whole(params, "max_items", "sheet's params") == 0) {
            // The engine always sends its views' cap (the API's default when the caller gave none).
            throw BadRequest(pipe_error_code::k_badRequest, R"(sheet's "max_items" must be 1 or more)");
        }
        return SheetParams{Text(params, "sheet", "sheet's params"),
                           static_cast<std::size_t>(Whole(params, "max_items", "sheet's params"))};
    }
    if (method == "render") {
        return ReadRender(params);
    }
    if (method == "layout") {
        return ReadLayout(params);
    }
    if (method == "save_copy") {
        OnlyKeys(params, "save_copy's params", {"kicad_target", "accept_loss"});
        SaveCopyParams save{Text(params, "kicad_target", "save_copy's params"),
                            Flag(params, "accept_loss", "save_copy's params")};
        if (save.shouldAcceptLoss && save.kicadTarget.empty()) {
            throw BadRequest(pipe_error_code::k_badRequest,
                             R"(save_copy's "accept_loss" needs a "kicad_target")");
        }
        return save;
    }
    if (method == "erc" || method == "journal" || method == "quit") {
        OnlyKeys(params, method + "'s params", {});
        return NoParams{};
    }
    throw BadRequest(pipe_error_code::k_unknownMethod, std::format(R"(no method "{}")", method));
}

OrderedJson ErrorJson(const SchErrorInfo& error)
{
    return OrderedJson{{"code", error.code}, {"message", error.message}, {"hint", error.hint}};
}

std::string Dump(const OrderedJson& json)
{
    return json.dump(-1, ' ', false, OrderedJson::error_handler_t::replace);
}

OrderedJson EncodedFiles(const std::map<std::string, std::string>& files)
{
    OrderedJson encoded = OrderedJson::object();
    for (const auto& [name, bytes] : files) {
        encoded[name] = core::EncodeBase64(bytes);
    }
    return encoded;
}

std::string_view OutcomeWord(const SchDowngradeOutcome outcome)
{
    switch (outcome) {
    case SchDowngradeOutcome::k_Written:
        return "written";
    case SchDowngradeOutcome::k_RefusedLoss:
        return "refused_loss";
    case SchDowngradeOutcome::k_RefusedBlocked:
        return "refused_blocked";
    case SchDowngradeOutcome::k_RefusedNoRule:
        return "refused_no_rule";
    }
    return "refused_blocked"; // not reached: every outcome is handled above
}

std::string_view KindWord(const SchDowngradeKind kind)
{
    switch (kind) {
    case SchDowngradeKind::k_Approximate:
        return "approximate";
    case SchDowngradeKind::k_LeaveOut:
        return "leave_out";
    case SchDowngradeKind::k_Block:
        return "block";
    }
    return "block"; // not reached: every kind is handled above
}

OrderedJson DowngradeJson(const SchDowngrade& downgrade)
{
    OrderedJson changes = OrderedJson::array();
    for (const SchDowngradeChange& change : downgrade.changes) {
        changes.push_back(OrderedJson{{"kind", KindWord(change.kind)},
                                      {"feature", change.feature},
                                      {"detail", change.detail},
                                      {"count", change.count}});
    }
    return OrderedJson{{"target", downgrade.target},
                       {"file_version", downgrade.fileVersion},
                       {"outcome", OutcomeWord(downgrade.outcome)},
                       {"files", EncodedFiles(downgrade.files)},
                       {"changes", std::move(changes)},
                       {"reason", downgrade.reason}};
}

} // namespace

std::variant<PipeRequest, PipeRefusal> ReadPipeRequest(const std::string_view line)
{
    PipeRefusal refusal;
    try {
        if (line.size() > k_maxPipeRequestBytes) {
            throw BadRequest(
                pipe_error_code::k_requestTooBig,
                std::format("the request line is {} bytes; at most {}", line.size(), k_maxPipeRequestBytes));
        }
        const Json value = Json::parse(line);
        if (!value.is_object()) {
            throw BadRequest(pipe_error_code::k_badRequest, "the line is not a JSON object");
        }
        if (const auto id = value.find("id"); id != value.end() && id->is_number_unsigned()) {
            refusal.id = id->get<std::uint64_t>();
        }
        if (const auto method = value.find("method"); method != value.end() && method->is_string()) {
            refusal.method = method->get<std::string>();
        }
        OnlyKeys(value, "the request", {"id", "method", "params"});
        if (!refusal.id || refusal.method.empty()) {
            throw BadRequest(pipe_error_code::k_badRequest,
                             R"(the request needs "id" (a whole number) and "method" (a name))");
        }
        const auto params = value.find("params");
        if (params != value.end() && !params->is_object()) {
            throw BadRequest(pipe_error_code::k_badRequest, R"(the request's "params" is not a JSON object)");
        }
        return PipeRequest{*refusal.id, refusal.method,
                           ReadParams(refusal.method, params == value.end() ? Json::object() : *params)};
    } catch (const BadRequest& error) {
        refusal.error = SchErrorInfo{std::string(error.GetCode()), error.what(), std::string(k_requestHint)};
    } catch (const Json::exception& error) {
        refusal.error = SchErrorInfo{std::string(pipe_error_code::k_badRequest),
                                     "not JSON: " + std::string(error.what()), std::string(k_requestHint)};
    }
    return refusal;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the method, then its result, as the line has them
std::string ToPipeResult(const std::uint64_t id, const std::string_view method,
                         const std::string_view resultJson)
{
    // The result is spliced in as it is: it is already one JSON object on one line.
    std::string line = Dump(OrderedJson{{"id", id}, {"method", method}, {"ok", true}});
    line.pop_back(); // the closing brace
    line += R"(,"result":)";
    line += resultJson;
    line += '}';
    return line;
}

std::string ToPipeError(const std::optional<std::uint64_t> id, const std::string_view method,
                        const SchErrorInfo& error)
{
    return Dump(OrderedJson{{"id", id ? OrderedJson(*id) : OrderedJson(nullptr)},
                            {"method", method},
                            {"ok", false},
                            {"error", ErrorJson(error)}});
}

std::string ToOpenResultJson(const std::uint64_t revision, const bool isReadOnly,
                             const std::string_view rootSheet)
{
    return Dump(OrderedJson{{"revision", revision}, {"read_only", isReadOnly}, {"root_sheet", rootSheet}});
}

std::string ToRenderResultJson(const RenderedSheet& rendered)
{
    return Dump(OrderedJson{{"sheet", rendered.sheetPath},
                            {"format", rendered.isSvg ? "svg" : "png"},
                            {"width_px", rendered.widthPx},
                            {"height_px", rendered.heightPx},
                            {"dpi", rendered.dpi},
                            {"page_width_nm", rendered.pageWidthNm},
                            {"page_height_nm", rendered.pageHeightNm},
                            {"bytes_base64", core::EncodeBase64(rendered.bytes)}});
}

std::string ToSavedFilesJson(const std::map<std::string, std::string>& files,
                             const std::vector<std::string>& notes,
                             const std::optional<SchDowngrade>& downgrade)
{
    OrderedJson result{{"files", EncodedFiles(files)}, {"notes", notes}};
    if (downgrade) {
        result["downgrade"] = DowngradeJson(*downgrade);
    }
    return Dump(result);
}

std::string ToJournalResultJson(const std::string_view text, const std::size_t entries)
{
    return Dump(OrderedJson{{"text", text}, {"entries", entries}});
}

} // namespace perfboard::schematic
