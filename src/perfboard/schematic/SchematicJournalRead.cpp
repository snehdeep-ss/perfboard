// The journal's strict reader (see SchematicJournal.hpp): the header, the entries, the lines. Split from the
// writer by meaning (BACKLOG B864, M8b2-T7); its plain JSON value readers are in
// SchematicJournalReadValues.cpp (B899, M8b2-T8). M8b2-T7 (T2.11 T7 rule 7): the header's "format" and
// "version" are looked at first, before its other keys, so a journal of another form version or drawing
// method is refused as OLD_DRAWING_METHOD and is never read as a plain line error.

#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/JournalJsonDetail.hpp"
#include "perfboard/schematic/JournalReadDetail.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::schematic {

namespace {

using journal_detail::Json;
using journal_detail::k_format;
using journal_read::Array;
using journal_read::ExactObject;
using journal_read::IsLowerHex;
using journal_read::LineError;
using journal_read::Member;
using journal_read::Sha256Map;
using journal_read::String;
using journal_read::Strings;
using journal_read::Unsigned;

constexpr std::size_t k_digestHexDigits = 16;

// Part 1's journals (the plain drawing) have form version 1; they name no drawing method.
constexpr std::uint64_t k_plainMethodVersion = 1;

// T2.11 T7 rule 7: the journal was made by another drawing method; caught and given back as
// OLD_DRAWING_METHOD.
class OldMethodError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

// T2.11 T7 rule 7: "format" and "version" first, then "drawing_method", before the header's other keys. A
// version 1 journal (part 1's plain drawing) or a version 2 one of another drawing method is OldMethodError;
// any other fault is a line error.
void CheckFormAndMethod(const Json& json)
{
    const std::string_view where = "the header";
    if (!json.is_object()) {
        throw LineError("the header is not a JSON object");
    }
    if (!json.contains("format") || String(json, "format", where) != k_format) {
        throw LineError(
            std::format(R"(the header's "format" is not "{}": not a schematic journal)", k_format));
    }
    if (!json.contains("version")) {
        throw LineError(R"(the header has no "version")");
    }
    const std::uint64_t version = Unsigned(json, "version", where);
    if (version == k_plainMethodVersion) {
        throw OldMethodError(
            std::format("the journal's form version is 1, made by the plain drawing (drawing "
                        "method 1); this engine draws by method {}",
                        k_schematicDrawingMethod));
    }
    if (version != k_schematicJournalVersion) {
        throw LineError(std::format("the journal's format version is {}; this engine reads version {}",
                                    version, k_schematicJournalVersion));
    }
    if (!json.contains("drawing_method")) {
        throw LineError(R"(the header has no "drawing_method")");
    }
    const std::uint64_t method = Unsigned(json, "drawing_method", where);
    if (method != k_schematicDrawingMethod) {
        throw OldMethodError(std::format("the journal was drawn by drawing method {}; this engine draws by "
                                         "method {}",
                                         method, k_schematicDrawingMethod));
    }
}

SchematicJournalHeader ReadHeader(const Json& json)
{
    const std::string_view where = "the header";
    CheckFormAndMethod(json);
    ExactObject(json, where,
                {"format", "version", "drawing_method", "engine_commit", "kicad_pin", "start", "seed"});
    SchematicJournalHeader header;
    header.engineCommit = String(json, "engine_commit", where);
    header.kicadPin = String(json, "kicad_pin", where);
    header.seed = Unsigned(json, "seed", where);
    const std::string_view startWhere = "the header's start";
    const Json& start = ExactObject(Member(json, "start"), startWhere, {"kind", "path", "files_sha256"});
    const std::string kind = String(start, "kind", startWhere);
    header.start.path = String(start, "path", startWhere);
    header.start.filesSha256 = Sha256Map(start, "files_sha256", startWhere);
    if (kind == "opened") {
        header.start.kind = JournalStart::Kind::k_Opened;
    } else if (kind == "empty") {
        if (!header.start.path.empty() || !header.start.filesSha256.empty()) {
            throw LineError("the header's start is empty but names a path or files");
        }
    } else {
        throw LineError(std::format(R"(the header's start kind is "{}", not "empty" or "opened")", kind));
    }
    return header;
}

SchOpResult::Status ReadStatus(const std::string& word, const std::string_view where)
{
    for (const SchOpResult::Status status :
         {SchOpResult::Status::k_Ok, SchOpResult::Status::k_Rejected, SchOpResult::Status::k_Skipped}) {
        if (word == journal_detail::StatusWord(status)) {
            return status;
        }
    }
    throw LineError(std::format(R"({}'s status is "{}", not "ok", "rejected" or "skipped")", where, word));
}

SchOpResult ReadResult(const Json& json, const std::string& where)
{
    ExactObject(json, where, {"op_id", "status", "reference", "error", "notes", "nets_left_short"});
    SchOpResult result;
    result.opId = String(json, "op_id", where);
    result.status = ReadStatus(String(json, "status", where), where);
    result.reference = String(json, "reference", where);
    const Json& error = Member(json, "error");
    if (!error.is_null()) {
        const std::string errorWhere = where + "'s error";
        ExactObject(error, errorWhere, {"code", "message", "hint"});
        result.error = SchErrorInfo{String(error, "code", errorWhere), String(error, "message", errorWhere),
                                    String(error, "hint", errorWhere)};
    }
    if ((result.status == SchOpResult::Status::k_Rejected) != result.error.has_value()) {
        throw LineError(std::format(R"({}: a "rejected" op has an error and no other has one)", where));
    }
    result.notes = Strings(json, "notes", where);
    result.netsLeftShort = Strings(json, "nets_left_short", where);
    return result;
}

PwrFlagNote ReadPwrFlag(const Json& json, const std::string& where)
{
    ExactObject(json, where, {"net", "pin", "reference", "why"});
    const std::string pinWhere = where + "'s pin";
    const Json& pin = ExactObject(Member(json, "pin"), pinWhere, {"ref", "pin"});
    return PwrFlagNote{String(json, "net", where),
                       PinRef{String(pin, "ref", pinWhere), String(pin, "pin", pinWhere)},
                       String(json, "reference", where), String(json, "why", where)};
}

JournalFacts ReadFacts(const Json& json)
{
    const std::string_view where = "the entry's after";
    ExactObject(json, where, {"design_digest", "push_count", "sheets_sha256", "layout"});
    JournalFacts facts;
    const std::string digest = String(json, "design_digest", where);
    if (!IsLowerHex(digest, k_digestHexDigits)) {
        throw LineError(R"(the entry's after: "design_digest" is not 16 lowercase hex digits)");
    }
    facts.designDigest = std::stoull(digest, nullptr, 16);
    facts.pushCount = Unsigned(json, "push_count", where);
    facts.sheetsSha256 = Sha256Map(json, "sheets_sha256", where);
    facts.layoutText = String(json, "layout", where);
    if (const auto layout = ReadLayoutText(facts.layoutText); std::holds_alternative<std::string>(layout)) {
        throw LineError("the entry's layout does not read: " + std::get<std::string>(layout));
    }
    return facts;
}

void ReadApply(const Json& json, SchematicJournalEntry& entry)
{
    const std::string_view where = "the apply entry";
    ExactObject(json, where, {"revision", "kind", "transaction", "results", "pwr_flags", "after"});
    auto transaction = ReadTransactionJson(Member(json, "transaction").dump());
    if (const auto* reason = std::get_if<std::string>(&transaction)) {
        throw LineError("the entry's transaction does not read: " + *reason);
    }
    entry.transaction = std::get<SchematicTransaction>(std::move(transaction));
    for (const Json& result : Array(json, "results", where)) {
        entry.results.push_back(ReadResult(result, std::format("result {}", entry.results.size() + 1)));
    }
    if (entry.results.size() != entry.transaction.ops.size()) {
        throw LineError(std::format("the entry has {} results for {} ops: one per op expected",
                                    entry.results.size(), entry.transaction.ops.size()));
    }
    for (const Json& flag : Array(json, "pwr_flags", where)) {
        entry.pwrFlags.push_back(ReadPwrFlag(flag, std::format("PWR_FLAG {}", entry.pwrFlags.size() + 1)));
    }
}

// M8b2-T8: a re-layout's entry (T2.11 T8 rule 3): its sheets as the request named them, each once.
void ReadLayout(const Json& json, SchematicJournalEntry& entry)
{
    const std::string_view where = "the layout entry";
    entry.kind = SchematicJournalEntry::Kind::k_Layout;
    ExactObject(json, where, {"revision", "kind", "sheets", "after"});
    entry.sheets = Strings(json, "sheets", where);
    for (auto sheet = entry.sheets.begin(); sheet != entry.sheets.end(); ++sheet) {
        if (std::ranges::find(entry.sheets.begin(), sheet, *sheet) != sheet) {
            throw LineError(std::format(R"(the layout entry names the sheet "{}" twice)", *sheet));
        }
    }
}

SchematicJournalEntry ReadEntry(const Json& json, const SchematicJournal& journal)
{
    if (!json.is_object()) {
        throw LineError("the entry is not a JSON object");
    }
    if (!json.contains("revision") || !json.contains("kind")) {
        throw LineError(R"(the entry has no "revision" or no "kind")");
    }
    SchematicJournalEntry entry;
    entry.revision = Unsigned(json, "revision", "the entry");
    const std::uint64_t expected = journal.GetHeadRevision() + 1;
    if (entry.revision != expected) {
        throw LineError(std::format("the entry has revision {}; revision {} expected (each entry one more)",
                                    entry.revision, expected));
    }
    const std::string kind = String(json, "kind", "the entry");
    if (kind == "apply") {
        ReadApply(json, entry);
    } else if (kind == "undo_to") {
        entry.kind = SchematicJournalEntry::Kind::k_UndoTo;
        ExactObject(json, "the undo_to entry", {"revision", "kind", "undo_to", "after"});
        entry.undoTo = Unsigned(json, "undo_to", "the undo_to entry");
        if (entry.undoTo >= entry.revision) {
            throw LineError(
                std::format("revision {} undoes to {}: an undo_to must name a revision below its own",
                            entry.revision, entry.undoTo));
        }
    } else if (kind == "layout") {
        ReadLayout(json, entry);
    } else {
        throw LineError(std::format(R"(the entry's kind is "{}", not "apply", "undo_to" or "layout")", kind));
    }
    entry.after = ReadFacts(Member(json, "after"));
    if (const JournalFacts* target = journal.FindFactsPtrConst(entry.undoTo);
        entry.kind == SchematicJournalEntry::Kind::k_UndoTo && target != nullptr) {
        if (const auto difference = FindFactsDifference(*target, entry.after, SheetCheck::k_Compare)) {
            throw LineError(std::format("revision {} undoes to {}, but its facts are not revision {}'s ({})",
                                        entry.revision, entry.undoTo, entry.undoTo, *difference));
        }
    }
    return entry;
}

Json ParseLine(const std::string_view line)
{
    if (line.size() > k_maxSchematicJournalLineBytes) {
        throw LineError(std::format("the line is over {} bytes", k_maxSchematicJournalLineBytes));
    }
    try {
        return Json::parse(line);
    } catch (const Json::exception& error) {
        throw LineError(std::string("not JSON: ") + error.what());
    }
}

// Refuses a line the writer would not give byte for byte (key order, spacing, number form), so read then
// write gives the same bytes.
void ExpectOwnForm(const std::string_view line, const std::string& written)
{
    if (line != written) {
        throw LineError("not in the journal's own form (its keys' order, spacing or number form differs from "
                        "what the engine writes)");
    }
}

} // namespace

JournalRead ReadJournalText(const std::string_view text)
{
    if (text.empty()) {
        return std::string("line 1: the journal is empty: a header line expected");
    }
    if (text.back() != '\n') {
        return std::string("the journal does not end with a newline: it may have been cut short");
    }
    std::optional<SchematicJournal> journal;
    std::size_t lineNumber = 0;
    for (std::size_t start = 0; start < text.size();) {
        const std::size_t end = text.find('\n', start);
        const std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNumber;
        try {
            if (line.empty()) {
                throw LineError("a blank line: one JSON object a line expected");
            }
            const Json json = ParseLine(line);
            if (!journal) {
                SchematicJournalHeader header = ReadHeader(json);
                ExpectOwnForm(line, ToJournalLine(header));
                journal.emplace(std::move(header));
                continue;
            }
            SchematicJournalEntry entry = ReadEntry(json, *journal);
            ExpectOwnForm(line, ToJournalLine(entry));
            journal->Append(std::move(entry));
        } catch (const OldMethodError& error) {
            return SchErrorInfo{std::string(sch_error_code::k_oldDrawingMethod),
                                std::format("line {}: {}", lineNumber, error.what()),
                                std::string(k_oldDrawingMethodHint)};
        } catch (const LineError& error) {
            return std::format("line {}: {}", lineNumber, error.what());
        } catch (const core::EngineException& error) {
            return std::format("line {}: {}", lineNumber, error.what());
        }
    }
    if (!journal) {
        return std::string("line 1: the journal has no header line");
    }
    return std::move(*journal);
}

} // namespace perfboard::schematic
