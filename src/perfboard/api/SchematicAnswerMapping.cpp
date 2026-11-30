// The schematic worker's JSON answers out into the proto's messages (see SchematicMapping.hpp). Split from
// SchematicMapping.cpp by meaning (BACKLOG B864, B871 and B899, M8b2-T8): that file maps into the worker,
// this one out of it.

#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/api/SchematicMapping.hpp"
#include "perfboard/core/Base64.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/SchematicWorker.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <array>
#include <format>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;
using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json; // what goes on to the caller keeps the worker's key order

constexpr std::int32_t k_noLayer = -1; // UNDEFINED_LAYER: a schematic finding is on no board layer

[[noreturn]] void BadForm(const std::string& what)
{
    throw core::EngineException(core::ErrorCode::k_Internal, "the schematic worker's answer: " + what);
}

Json Parse(const std::string_view text)
{
    try {
        Json value = Json::parse(text);
        if (!value.is_object()) {
            BadForm("not a JSON object");
        }
        return value;
    } catch (const Json::exception& error) {
        BadForm(std::string("not JSON: ") + error.what());
    }
}

// A member of an object the worker wrote; a missing or mistyped one is a bug of ours (k_Internal).
template <typename T> T Get(const Json& object, const char* key)
{
    const auto found = object.find(key);
    if (found == object.end()) {
        BadForm(std::format(R"(no "{}")", key));
    }
    try {
        return found->get<T>();
    } catch (const Json::exception&) {
        BadForm(std::format(R"("{}" has the wrong type)", key));
    }
}

std::string TextOr(const Json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
}

pb::ErrorInfo ErrorOf(const Json& error)
{
    pb::ErrorInfo out;
    out.set_code(TextOr(error, "code"));
    out.set_message(TextOr(error, "message"));
    out.set_hint(TextOr(error, "hint"));
    return out;
}

pb::OpResult::Status StatusOf(const std::string& word)
{
    if (word == "ok") {
        return pb::OpResult::STATUS_OK;
    }
    if (word == "rejected") {
        return pb::OpResult::STATUS_REJECTED;
    }
    if (word == "skipped") {
        return pb::OpResult::STATUS_SKIPPED;
    }
    BadForm("an op's status \"" + word + "\"");
}

pb::BranchRef Branch(const std::string& sessionId)
{
    pb::BranchRef branch;
    branch.set_session_id(sessionId);
    branch.set_branch_id("main");
    return branch;
}

pb::Finding::Severity SeverityOf(const std::string& word)
{
    if (word == "error") {
        return pb::Finding::SEVERITY_ERROR;
    }
    if (word == "warning") {
        return pb::Finding::SEVERITY_WARNING;
    }
    BadForm("an ERC severity \"" + word + "\"");
}

pb::Finding ErcFinding(const Json& in, std::string id)
{
    pb::Finding out;
    out.set_id(std::move(id));
    out.set_checker("erc");
    out.set_type(Get<std::string>(in, "type"));
    out.set_severity(SeverityOf(Get<std::string>(in, "severity")));
    out.set_message(Get<std::string>(in, "message"));
    out.set_sheet_path(Get<std::string>(in, "sheet"));
    out.mutable_location()->set_x_nm(Get<std::int64_t>(in, "x_nm"));
    out.mutable_location()->set_y_nm(Get<std::int64_t>(in, "y_nm"));
    out.set_layer(k_noLayer);
    out.set_exclusion_comment(TextOr(in, "exclusion_comment"));
    for (const Json& item : Get<Json>(in, "items")) {
        pb::SchItem& sch = *out.add_sch_items();
        sch.set_kind(Get<std::string>(item, "kind"));
        sch.set_ref(Get<std::string>(item, "ref"));
        sch.set_pin(Get<std::string>(item, "pin"));
        sch.set_text(Get<std::string>(item, "text"));
        sch.set_sheet_name(Get<std::string>(item, "sheet_name"));
        sch.mutable_location()->set_x_nm(Get<std::int64_t>(item, "x_nm"));
        sch.mutable_location()->set_y_nm(Get<std::int64_t>(item, "y_nm"));
        sch.set_description(Get<std::string>(item, "description"));
        sch.set_uuid(Get<std::string>(item, "uuid"));
        pb::ItemRef& ref = *out.add_items();
        if (!sch.ref().empty()) {
            ref.set_refdes(sch.ref());
        } else {
            ref.set_uuid(sch.uuid());
        }
    }
    return out;
}

void AddCounts(const Json& counts, google::protobuf::RepeatedPtrField<pb::FindingCount>& out)
{
    for (const Json& count : counts) {
        pb::FindingCount& added = *out.Add();
        added.set_type(Get<std::string>(count, "type"));
        added.set_errors(static_cast<std::int32_t>(Get<std::int64_t>(count, "errors")));
        added.set_warnings(static_cast<std::int32_t>(Get<std::int64_t>(count, "warnings")));
    }
}

// The worker's key for why it skipped a check; a key this engine doesn't know is an answer it can't read.
pb::NotCheckedReason ReasonOf(const std::string& key)
{
    if (key == "needs_footprints") {
        return pb::NOT_CHECKED_REASON_NEEDS_FOOTPRINTS;
    }
    BadForm("an engine-skipped rule's reason key \"" + key + "\"");
}

// A page note's finding type, from the kind the worker names (B904), never from its sentence's words; a kind
// this engine does not know is an answer it can't read.
std::string PageFindingType(const std::string& kind)
{
    if (kind == "grown") {
        return "page_grown";
    }
    if (kind == "shrunk") {
        return "page_shrunk"; // M8b2-T8: the re-layout, the one place a page shrinks (B873 item 2)
    }
    if (kind == "labels_redrawn") {
        // M8b2-T8c: T2.11 rule 5c drew a part's side's labels again; M8b2-T8f: rule 5e teed a label off its
        // lane.
        return "labels_redrawn";
    }
    BadForm("a page note's kind \"" + kind + "\"");
}

// Q103 a: each page note (a page bigger than A3, or one that grew or shrank; since M8b2-T8c a part's side
// whose labels the step drew again) as a finding of severity INFO (no proto field added).
void AddPageNotes(const Json& report, pb::ApplyResult& out)
{
    int number = 0;
    for (const Json& note : report.value("page_notes", Json::array())) {
        pb::Finding& page = *out.add_new_findings();
        page.set_id(std::format("page-{}", ++number));
        page.set_checker("schematic_layout");
        page.set_type(PageFindingType(Get<std::string>(note, "kind")));
        page.set_severity(pb::Finding::SEVERITY_INFO);
        page.set_message(Get<std::string>(note, "text"));
        page.set_layer(k_noLayer);
    }
}

} // namespace

OpenedSchematic ToOpenedSchematic(const std::string_view resultJson)
{
    const Json result = Parse(resultJson);
    return OpenedSchematic{Get<std::uint64_t>(result, "revision"), Get<bool>(result, "read_only")};
}

pb::ApplyResult ToApplyResult(const std::string_view reportJson, const std::string& sessionId)
{
    const Json report = Parse(reportJson);
    pb::ApplyResult out;
    *out.mutable_branch() = Branch(sessionId);
    out.set_new_revision(Get<std::uint64_t>(report, "revision"));
    out.set_committed(Get<bool>(report, "accepted"));
    for (const Json& op : Get<Json>(report, "ops")) {
        pb::OpResult& result = *out.add_results();
        result.set_op_id(Get<std::string>(op, "op_id"));
        result.set_status(StatusOf(Get<std::string>(op, "status")));
        if (const auto error = op.find("error"); error != op.end()) {
            *result.mutable_error() = ErrorOf(*error);
        }
        result.set_reference(TextOr(op, "reference"));
        for (const Json& note : op.value("notes", Json::array())) {
            result.add_notes(note.get<std::string>());
        }
        for (const Json& net : op.value("nets_left_short", Json::array())) {
            result.add_nets_left_short(net.get<std::string>());
        }
    }
    if (const auto refusal = report.find("refusal"); refusal != report.end()) {
        *out.mutable_transaction_error() = ErrorOf(*refusal);
    }
    int findingNumber = 0;
    for (const Json& finding : report.value("findings", Json::array())) {
        pb::Finding& proof = *out.add_new_findings();
        proof.set_id(std::format("proof-{}", ++findingNumber));
        proof.set_checker("netlist_proof");
        proof.set_type(Get<std::string>(finding, "kind"));
        proof.set_severity(pb::Finding::SEVERITY_ERROR);
        proof.set_message(Get<std::string>(finding, "text"));
        proof.set_layer(k_noLayer);
    }
    for (const Json& flag : report.value("pwr_flags", Json::array())) {
        pb::PwrFlagNote& note = *out.add_pwr_flags();
        note.set_net(Get<std::string>(flag, "net"));
        const auto pin = Get<std::string>(flag, "pin"); // "J1.1"
        const std::size_t dot = pin.find('.');
        note.mutable_pin()->set_refdes(pin.substr(0, dot));
        note.mutable_pin()->set_pin(dot == std::string::npos ? std::string() : pin.substr(dot + 1));
        note.set_reference(Get<std::string>(flag, "reference"));
        note.set_why(Get<std::string>(flag, "why"));
    }
    AddPageNotes(report, out);
    return out;
}

pb::ApplyResult ToUndoResult(const std::string_view undoJson, const std::string& sessionId)
{
    const Json undo = Parse(undoJson);
    pb::ApplyResult out;
    *out.mutable_branch() = Branch(sessionId);
    out.set_new_revision(Get<std::uint64_t>(undo, "revision"));
    out.set_committed(Get<bool>(undo, "done"));
    if (const auto refusal = undo.find("refusal"); refusal != undo.end()) {
        *out.mutable_transaction_error() = ErrorOf(*refusal);
    }
    return out;
}

pb::CheckReport ToCheckReport(const std::string_view ercJson)
{
    const Json erc = Parse(ercJson);
    pb::CheckReport out;
    int number = 0;
    for (const Json& finding : Get<Json>(erc, "findings")) {
        *out.add_findings() = ErcFinding(finding, std::format("erc-{}", ++number));
    }
    number = 0;
    for (const Json& finding : Get<Json>(erc, "excluded_findings")) {
        *out.add_excluded_findings() = ErcFinding(finding, std::format("erc-excluded-{}", ++number));
    }
    out.set_errors(static_cast<std::int32_t>(Get<std::int64_t>(erc, "errors")));
    out.set_warnings(static_cast<std::int32_t>(Get<std::int64_t>(erc, "warnings")));
    AddCounts(Get<Json>(erc, "counts"), *out.mutable_counts());
    AddCounts(Get<Json>(erc, "excluded_counts"), *out.mutable_excluded_counts());
    std::set<std::string> disabled; // both lists, sorted, as DRC's disabled_rules
    for (const Json& rule : Get<Json>(erc, "disabled_rules")) {
        out.add_board_disabled_rules(rule.get<std::string>());
        disabled.insert(rule.get<std::string>());
    }
    for (const Json& skipped : Get<Json>(erc, "engine_skipped_rules")) {
        const auto type = Get<std::string>(skipped, "type");
        out.add_engine_skipped_rules(type);
        pb::TypeNotChecked& notChecked = *out.add_types_not_checked();
        notChecked.set_type(type);
        notChecked.set_reason(ReasonOf(Get<std::string>(skipped, "reason_key")));
        notChecked.set_why(Get<std::string>(skipped, "reason"));
        disabled.insert(type);
    }
    for (const std::string& rule : disabled) {
        out.add_disabled_rules(rule);
    }
    return out;
}

SheetAnswer ToSheetAnswer(const std::string_view resultJson)
{
    try {
        const OrderedJson result = OrderedJson::parse(resultJson);
        return SheetAnswer{result.at("view").dump(-1, ' ', false, OrderedJson::error_handler_t::replace),
                           result.at("summary").get<std::string>()};
    } catch (const OrderedJson::exception& error) {
        BadForm(std::string("a sheet view: ") + error.what());
    }
}

pb::RenderResponse ToRenderResponse(const std::string_view resultJson)
{
    const Json result = Parse(resultJson);
    std::optional<std::string> image = core::DecodeBase64(Get<std::string>(result, "bytes_base64"));
    if (!image) {
        BadForm("a picture that is not Base64");
    }
    pb::RenderResponse out;
    out.set_image(std::move(*image));
    const bool isSvg = Get<std::string>(result, "format") == "svg";
    out.set_width_px(Get<std::int32_t>(result, "width_px"));
    out.set_height_px(Get<std::int32_t>(result, "height_px"));
    out.set_dpi(Get<std::int32_t>(result, "dpi"));
    out.mutable_region()->mutable_min();
    out.mutable_region()->mutable_max()->set_x_nm(Get<std::int64_t>(result, "page_width_nm"));
    out.mutable_region()->mutable_max()->set_y_nm(Get<std::int64_t>(result, "page_height_nm"));
    const auto sheet = Get<std::string>(result, "sheet");
    out.set_summary(isSvg ? std::format("SVG, schematic sheet {}, the whole page", sheet)
                          : std::format("PNG {} x {} px, {} dpi, schematic sheet {}, the whole page",
                                        out.width_px(), out.height_px(), out.dpi(), sheet));
    return out;
}

namespace {

// Each file of a save_copy answer's "files" form (Base64 by name).
std::map<std::string, std::string> DecodedFiles(const Json& encoded)
{
    std::map<std::string, std::string> files;
    for (const auto& [file, text] : encoded.items()) {
        std::optional<std::string> bytes = core::DecodeBase64(text.get<std::string>());
        if (!bytes) {
            BadForm("a file that is not Base64: " + file);
        }
        files.emplace(file, std::move(*bytes));
    }
    return files;
}

// The project file of a new schematic whose files are renamed from `stem` to `name`: its own name
// ("meta.filename") and its root sheet's file ("schematic.top_level_sheets[].filename") follow, so a KiCad
// that reads the project file finds the root sheet (a released KiCad does not mend a root sheet it can't
// find, as ours does). Keys stay in their order and the text keeps KiCad's form (two spaces, a newline at the
// end), so the same files give the same bytes. A project file that is not JSON is a bug of ours (k_Internal).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the old name, then the new one
std::string RenamedInProject(const std::string& text, const std::string_view stem,
                             const std::string_view name)
{
    OrderedJson project;
    try {
        project = OrderedJson::parse(text);
    } catch (const OrderedJson::exception& error) {
        BadForm(std::string("a project file that is not JSON: ") + error.what());
    }
    const std::string oldSheet = std::string(stem) + ".kicad_sch";
    if (const auto meta = project.find("meta"); meta != project.end() && meta->is_object()) {
        if (const auto file = meta->find("filename");
            file != meta->end() && *file == std::string(stem) + ".kicad_pro") {
            *file = std::string(name) + ".kicad_pro";
        }
    }
    if (const auto schematic = project.find("schematic");
        schematic != project.end() && schematic->is_object()) {
        if (const auto roots = schematic->find("top_level_sheets");
            roots != schematic->end() && roots->is_array()) {
            for (OrderedJson& root : *roots) {
                if (const auto file = root.find("filename"); file != root.end() && *file == oldSheet) {
                    *file = std::string(name) + ".kicad_sch";
                }
            }
        }
    }
    std::string renamed = project.dump(2, ' ', false, OrderedJson::error_handler_t::replace);
    if (text.ends_with('\n')) {
        renamed += '\n';
    }
    return renamed;
}

// A new schematic's two root files renamed after `name` (see ToExportFiles), its project file's names too;
// the warning when a sheet has that name already, and they keep theirs.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the files, then the name they get
std::optional<std::string> RenameNewFiles(std::map<std::string, std::string>& files,
                                          const std::string_view name, const bool isNewSchematic)
{
    if (!isNewSchematic || name.empty() || name == k_defaultSchematicName) {
        return std::nullopt;
    }
    const std::string stem(k_defaultSchematicName);
    const std::array<std::string, 2> extensions{".kicad_sch", ".kicad_pro"};
    for (const std::string& extension : extensions) {
        if (files.contains(std::string(name) + extension)) {
            return std::format("the files keep the name \"{}\": a sheet of the schematic has the file name "
                               "\"{}{}\" already",
                               stem, name, extension);
        }
    }
    for (const std::string& extension : extensions) {
        if (auto node = files.extract(stem + extension)) {
            node.key() = std::string(name) + extension;
            files.insert(std::move(node));
        }
    }
    if (const auto project = files.find(std::string(name) + ".kicad_pro"); project != files.end()) {
        project->second = RenamedInProject(project->second, stem, name);
    }
    return std::nullopt;
}

pb::KicadDowngrade::Outcome DowngradeOutcomeOf(const std::string& word)
{
    if (word == "written") {
        return pb::KicadDowngrade::OUTCOME_WRITTEN;
    }
    if (word == "refused_loss") {
        return pb::KicadDowngrade::OUTCOME_REFUSED_LOSS;
    }
    if (word == "refused_blocked") {
        return pb::KicadDowngrade::OUTCOME_REFUSED_BLOCKED;
    }
    if (word == "refused_no_rule") {
        return pb::KicadDowngrade::OUTCOME_REFUSED_NO_RULE;
    }
    BadForm("an unknown downgrade outcome: " + word);
}

pb::DowngradeChange::Kind DowngradeKindOf(const std::string& word)
{
    if (word == "approximate") {
        return pb::DowngradeChange::KIND_APPROXIMATE;
    }
    if (word == "leave_out") {
        return pb::DowngradeChange::KIND_LEAVE_OUT;
    }
    if (word == "block") {
        return pb::DowngradeChange::KIND_BLOCK;
    }
    BadForm("an unknown downgrade change: " + word);
}

} // namespace

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the answer, then the name its files get
std::map<std::string, std::string> ToExportFiles(const std::string_view resultJson,
                                                 const std::string_view name, const bool isNewSchematic,
                                                 std::vector<std::string>& warnings)
{
    const Json result = Parse(resultJson);
    std::map<std::string, std::string> files = DecodedFiles(Get<Json>(result, "files"));
    for (const Json& note : Get<Json>(result, "notes")) {
        warnings.push_back(note.get<std::string>());
    }
    if (std::optional<std::string> kept = RenameNewFiles(files, name, isNewSchematic)) {
        warnings.push_back(*std::move(kept));
    }
    return files;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the answer, then the name its files get
std::optional<pb::KicadDowngrade> ToKicadDowngrade(const std::string_view resultJson,
                                                   const std::string_view name, const bool isNewSchematic)
{
    const Json result = Parse(resultJson);
    const auto found = result.find("downgrade");
    if (found == result.end()) {
        return std::nullopt;
    }
    const Json& downgrade = *found;
    pb::KicadDowngrade out;
    out.set_target(Get<std::string>(downgrade, "target"));
    out.set_file_version(Get<std::int32_t>(downgrade, "file_version"));
    out.set_outcome(DowngradeOutcomeOf(Get<std::string>(downgrade, "outcome")));
    std::map<std::string, std::string> files = DecodedFiles(Get<Json>(downgrade, "files"));
    static_cast<void>(RenameNewFiles(files, name, isNewSchematic)); // its warning is ToExportFiles' already
    for (auto& [file, bytes] : files) {
        (*out.mutable_files())[file] = std::move(bytes);
    }
    for (const Json& change : Get<Json>(downgrade, "changes")) {
        pb::DowngradeChange& made = *out.add_changes();
        made.set_kind(DowngradeKindOf(Get<std::string>(change, "kind")));
        made.set_feature(Get<std::string>(change, "feature"));
        made.set_detail(Get<std::string>(change, "detail"));
        made.set_count(Get<std::int32_t>(change, "count"));
    }
    out.set_reason(Get<std::string>(downgrade, "reason"));
    return out;
}

std::string ToJournalText(const std::string_view resultJson)
{
    return Get<std::string>(Parse(resultJson), "text");
}

grpc::StatusCode StatusOfWorkerError(const std::string_view code)
{
    if (code == kernel::error_code::k_workerDied) {
        return grpc::StatusCode::FAILED_PRECONDITION; // the session is over: close it and open again
    }
    if (code == kernel::error_code::k_workerTimeout) {
        return grpc::StatusCode::DEADLINE_EXCEEDED;
    }
    if (code == kernel::error_code::k_requestTooBig) {
        return grpc::StatusCode::RESOURCE_EXHAUSTED;
    }
    if (code == error_code::k_unknownSheet) {
        return grpc::StatusCode::NOT_FOUND;
    }
    if (code == kernel::error_code::k_workerBadAnswer || code == "INTERNAL") {
        return grpc::StatusCode::INTERNAL;
    }
    return grpc::StatusCode::INVALID_ARGUMENT; // the request's own problem (BAD_RENDER, BAD_REQUEST, ...)
}

} // namespace perfboard::api
