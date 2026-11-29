// The journal line of JsonCodec.hpp: the journal to JSON and back, exactly (doubles included: nlohmann
// writes the shortest form that reads back to the same double), and the replay result line.

#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/JsonOps.hpp"
#include "perfboard/kernel/JsonReader.hpp"
#include "perfboard/kernel/JsonRoute.hpp"

#include <format>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kernel {

namespace {

using Json = nlohmann::json;

constexpr std::size_t k_maxItems = k_maxLineBytes; // counts are bounded by the 1 MB line anyway

Json PointToJson(const kicad::PointNm& point)
{
    return {{"x_nm", point.x.GetValue()}, {"y_nm", point.y.GetValue()}};
}

kicad::PointNm ParsePoint(const JsonReader& reader)
{
    reader.ExpectObject({"x_nm", "y_nm"});
    return {core::Nm(reader.Integer<std::int64_t>("x_nm")), core::Nm(reader.Integer<std::int64_t>("y_nm"))};
}

Json FingerprintToJson(const kicad::BoardFingerprint& fingerprint)
{
    return {{"hash", std::format("{:016x}", fingerprint.hash)}, {"text_bytes", fingerprint.textBytes}};
}

kicad::BoardFingerprint ParseFingerprint(const JsonReader& reader)
{
    reader.ExpectObject({"hash", "text_bytes"});
    kicad::BoardFingerprint fingerprint;
    fingerprint.hash = reader.Hex64("hash");
    fingerprint.textBytes = reader.Integer<std::int64_t>("text_bytes");
    return fingerprint;
}

Json SnapshotToJson(const kicad::FootprintSnapshot& snapshot)
{
    Json texts = Json::array();
    for (const kicad::TextSnapshot& text : snapshot.texts) {
        texts.push_back({{"id", text.id},
                         {"angle_degrees", text.angleDegrees},
                         {"horizontal_align", text.horizontalAlign},
                         {"vertical_align", text.verticalAlign},
                         {"is_mirrored", text.isMirrored}});
    }
    return {{"id", snapshot.id},
            {"anchor", PointToJson(snapshot.anchor)},
            {"angle_degrees", snapshot.angleDegrees},
            {"is_on_bottom", snapshot.isOnBottom},
            {"is_locked", snapshot.isLocked},
            {"texts", texts}};
}

kicad::FootprintSnapshot ParseSnapshot(const JsonReader& reader)
{
    reader.ExpectObject({"id", "anchor", "angle_degrees", "is_on_bottom", "is_locked", "texts"});
    kicad::FootprintSnapshot snapshot{reader.String("id", k_maxLineBytes), ParsePoint(reader.Child("anchor")),
                                      reader.Double("angle_degrees"),      reader.Bool("is_on_bottom", false),
                                      reader.Bool("is_locked", false),     {}};
    for (const JsonReader& text : reader.Array("texts", k_maxItems)) {
        text.ExpectObject({"id", "angle_degrees", "horizontal_align", "vertical_align", "is_mirrored"});
        snapshot.texts.push_back({text.String("id", k_maxLineBytes), text.Double("angle_degrees"),
                                  text.Integer<std::int8_t>("horizontal_align"),
                                  text.Integer<std::int8_t>("vertical_align"),
                                  text.Bool("is_mirrored", false)});
    }
    return snapshot;
}

Json SnapshotsToJson(const std::vector<kicad::FootprintSnapshot>& snapshots)
{
    Json list = Json::array();
    for (const kicad::FootprintSnapshot& snapshot : snapshots) {
        list.push_back(SnapshotToJson(snapshot));
    }
    return list;
}

std::vector<kicad::FootprintSnapshot> ParseSnapshots(const JsonReader& parent, const std::string_view key)
{
    std::vector<kicad::FootprintSnapshot> snapshots;
    for (const JsonReader& snapshot : parent.Array(key, k_maxItems)) {
        snapshots.push_back(ParseSnapshot(snapshot));
    }
    return snapshots;
}

Json UndoToJson(const kicad::UndoRecord& undo)
{
    Json nets = Json::array();
    for (const kicad::NetChange& change : undo.netChanges) {
        nets.push_back({{"item_id", change.itemId}, {"old_net_code", change.oldNetCode}});
    }
    return {{"footprints", SnapshotsToJson(undo.footprints)}, {"net_changes", nets}};
}

kicad::UndoRecord ParseUndo(const JsonReader& reader)
{
    reader.ExpectObject({"footprints", "net_changes"});
    kicad::UndoRecord undo{ParseSnapshots(reader, "footprints"), {}};
    for (const JsonReader& change : reader.Array("net_changes", k_maxItems)) {
        change.ExpectObject({"item_id", "old_net_code"});
        undo.netChanges.push_back(
            {change.String("item_id", k_maxLineBytes), change.Integer<std::int32_t>("old_net_code")});
    }
    return undo;
}

// An entry's undo steps. One placement record, the only shape before D1-T13, keeps its old key ("undo"), so
// journals without routing stay byte for byte as they were; anything else is "undo_steps", each step
// {"placement": ...} or {"routing": ...}.
void StepsToJson(const std::vector<UndoStep>& steps, Json& json)
{
    if (steps.size() == 1 && std::holds_alternative<kicad::UndoRecord>(steps.front())) {
        json["undo"] = UndoToJson(std::get<kicad::UndoRecord>(steps.front()));
        return;
    }
    Json list = Json::array();
    for (const UndoStep& step : steps) {
        if (const auto* record = std::get_if<kicad::UndoRecord>(&step)) {
            list.push_back({{"placement", UndoToJson(*record)}});
        } else {
            list.push_back({{"routing", RoutingToJson(std::get<RoutingStep>(step).summary)}});
        }
    }
    json["undo_steps"] = list;
}

std::vector<UndoStep> ParseSteps(const JsonReader& entry)
{
    if (entry.OnlyOneOf({"undo", "undo_steps"}) == "undo") {
        return {ParseUndo(entry.Child("undo"))};
    }
    std::vector<UndoStep> steps;
    for (const JsonReader& step : entry.Array("undo_steps", k_maxItems)) {
        step.ExpectObject({"placement", "routing"});
        if (step.OnlyOneOf({"placement", "routing"}) == "placement") {
            steps.emplace_back(ParseUndo(step.Child("placement")));
        } else {
            steps.emplace_back(RoutingStep{ParseRouting(step.Child("routing")), std::nullopt});
        }
    }
    return steps;
}

std::string_view KindName(const JournalEntry::Kind kind)
{
    switch (kind) {
    case JournalEntry::Kind::k_Apply:
        return "APPLY";
    case JournalEntry::Kind::k_Undo:
        return "UNDO";
    case JournalEntry::Kind::k_Route:
        return "ROUTE";
    case JournalEntry::Kind::k_Refill:
        return "REFILL";
    }
    return "APPLY"; // not reached: every kind is listed above
}

JournalEntry::Kind ParseKind(const JsonReader& reader)
{
    const std::string kind = reader.String("kind", 8);
    for (const JournalEntry::Kind known : {JournalEntry::Kind::k_Apply, JournalEntry::Kind::k_Undo,
                                           JournalEntry::Kind::k_Route, JournalEntry::Kind::k_Refill}) {
        if (kind == KindName(known)) {
            return known;
        }
    }
    reader.Child("kind").Fail(R"(expected "APPLY", "UNDO", "ROUTE" or "REFILL")");
}

// M5-T10: a REFILL entry changes the pours only: no ops, no footprint after it, and one routing step with no
// items (the fills after it).
bool IsRefillShape(const JournalEntry& entry)
{
    if (!entry.ops.empty() || !entry.after.empty() || entry.undo.size() != 1) {
        return false;
    }
    const auto* step = std::get_if<RoutingStep>(&entry.undo.front());
    return step != nullptr && step->summary.createdIds.empty() && step->summary.removedIds.empty();
}

Json EntryToJson(const JournalEntry& entry)
{
    Json ops = Json::array();
    for (const JournalOp& applied : entry.ops) {
        ops.push_back({{"op", OpToJson(applied.op)}, {"footprint_id", applied.footprintId}});
    }
    Json json{{"revision", entry.revision},
              {"kind", KindName(entry.kind)},
              {"intent", entry.intent},
              {"undone_to_revision", entry.undoneToRevision},
              {"ops", ops},
              {"after", SnapshotsToJson(entry.after)}};
    StepsToJson(entry.undo, json);
    if (entry.expectRevision) {
        json["expect_revision"] = *entry.expectRevision;
    }
    if (entry.fingerprint) {
        json["fingerprint"] = FingerprintToJson(*entry.fingerprint);
    }
    if (entry.kind == JournalEntry::Kind::k_Route) {
        json["router"] = RouterToJson(entry.router);
        if (entry.router.router == k_loomName) {
            json["tracks"] = TracksToJson(entry.tracks); // Loom keeps its tracks (M7-T5), not a session
        } else {
            json["session"] = entry.session;
        }
    }
    return json;
}

// Reads an entry that must get revision `revision` (entries are numbered 1, 2, ... in order).
JournalEntry ParseEntry(const JsonReader& reader, const std::uint64_t revision)
{
    reader.ExpectObject({"revision", "kind", "intent", "expect_revision", "undone_to_revision", "ops", "undo",
                         "undo_steps", "after", "fingerprint", "router", "session", "tracks"});
    JournalEntry entry;
    if (reader.Integer<std::uint64_t>("revision") != revision) {
        reader.Child("revision")
            .Fail("expected " + std::to_string(revision) + " (entries are numbered in order)");
    }
    entry.kind = ParseKind(reader);
    entry.intent = reader.String("intent", k_maxLineBytes);
    if (reader.Has("expect_revision")) {
        entry.expectRevision = reader.Integer<std::uint64_t>("expect_revision");
    }
    entry.undoneToRevision = reader.Integer<std::uint64_t>("undone_to_revision", 0);
    if (entry.kind == JournalEntry::Kind::k_Undo && entry.undoneToRevision >= revision) {
        reader.Child("undone_to_revision").Fail("an undo must bring back an earlier revision");
    }
    for (const JsonReader& applied : reader.Array("ops", k_maxItems)) {
        applied.ExpectObject({"op", "footprint_id"});
        entry.ops.push_back({ParseOp(applied.Child("op")), applied.String("footprint_id", k_maxLineBytes)});
    }
    entry.undo = ParseSteps(reader);
    entry.after = ParseSnapshots(reader, "after");
    if (reader.Has("fingerprint")) {
        entry.fingerprint = ParseFingerprint(reader.Child("fingerprint"));
    }
    if (entry.kind == JournalEntry::Kind::k_Refill && !IsRefillShape(entry)) {
        reader.Fail("a REFILL entry has no ops, no footprints after it and one routing step with no items");
    }
    const bool isRoute = entry.kind == JournalEntry::Kind::k_Route;
    if (reader.Has("router") != isRoute) {
        reader.Fail(isRoute ? "a ROUTE entry needs 'router'" : "only a ROUTE entry has 'router'");
    }
    if (!isRoute) {
        if (reader.Has("session") || reader.Has("tracks")) {
            reader.Fail("only a ROUTE entry has 'session' or 'tracks'");
        }
        return entry;
    }
    entry.router = ParseRouter(reader.Child("router"));
    // Freerouting's entry keeps its session text, Loom's its track list (M7-T5): exactly that one.
    const bool isLoom = entry.router.router == k_loomName;
    const std::string_view kept = isLoom ? "tracks" : "session";
    const std::string_view other = isLoom ? "session" : "tracks";
    if (!reader.Has(kept) || reader.Has(other)) {
        reader.Fail("a " + entry.router.router + " ROUTE entry has '" + std::string(kept) + "' and no '" +
                    std::string(other) + "'");
    }
    if (isLoom) {
        entry.tracks = ParseTracks(reader, "tracks");
    } else {
        entry.session = reader.String("session", k_maxJournalLineBytes);
    }
    return entry;
}

Json HeaderToJson(const JournalHeader& header)
{
    return {{"engine_commit", header.engineCommit},
            {"kicad_commit", header.kicadCommit},
            {"board_path", header.boardPath},
            {"load_fingerprint", FingerprintToJson(header.loadFingerprint)},
            {"item_id_seed", header.itemIdSeed}};
}

JournalHeader ParseHeader(const JsonReader& reader)
{
    reader.ExpectObject({"engine_commit", "kicad_commit", "board_path", "load_fingerprint", "item_id_seed"});
    return {reader.String("engine_commit", k_maxLineBytes), reader.String("kicad_commit", k_maxLineBytes),
            reader.String("board_path", k_maxLineBytes), ParseFingerprint(reader.Child("load_fingerprint")),
            reader.Integer<std::uint32_t>("item_id_seed")};
}

// `{"journal"`, with any spaces around the brace.
bool StartsLikeAJournal(std::string_view line)
{
    const auto skipSpaces = [&line] {
        const std::size_t start = line.find_first_not_of(" \t\r");
        line = (start == std::string_view::npos) ? std::string_view() : line.substr(start);
    };
    skipSpaces();
    if (!line.starts_with('{')) {
        return false;
    }
    line.remove_prefix(1);
    skipSpaces();
    return line.starts_with(R"("journal")");
}

} // namespace

std::string JournalLine(const JournalHeader& header, const Journal& journal,
                        const kicad::BoardFingerprint& atHead)
{
    Json entries = Json::array();
    for (const JournalEntry& entry : journal.GetEntriesConst()) {
        entries.push_back(EntryToJson(entry));
    }
    const Json line{{"journal",
                     {{"header", HeaderToJson(header)},
                      {"entries", entries},
                      {"head_fingerprint", FingerprintToJson(atHead)}}}};
    return DumpLine(line);
}

ParsedJournal ParseJournalLine(const std::string_view line)
{
    ParsedJournal parsed;
    // Decided from the start of the line first, so a broken or too long journal is still reported.
    parsed.isJournalLine = StartsLikeAJournal(line);
    if (line.size() > k_maxJournalLineBytes) {
        parsed.error = "the line is longer than 256 MB";
        return parsed;
    }
    const std::optional<Json> json = ParseStrictJson(line, parsed.error);
    if (!json) {
        return parsed;
    }
    parsed.isJournalLine = json->is_object() && json->contains("journal");
    if (!parsed.isJournalLine) {
        parsed.error = "not a journal line";
        return parsed;
    }
    try {
        const JsonReader top(*json, "");
        top.ExpectObject({"journal"});
        const JsonReader body = top.Child("journal");
        body.ExpectObject({"header", "entries", "head_fingerprint"});
        JournalHeader header = ParseHeader(body.Child("header"));
        Journal journal;
        for (const JsonReader& entry : body.Array("entries", k_maxItems)) {
            journal.Append(ParseEntry(entry, journal.GetHeadRevision() + 1));
        }
        parsed.loaded = LoadedJournal{std::move(header), std::move(journal),
                                      ParseFingerprint(body.Child("head_fingerprint"))};
    } catch (const core::EngineException& error) {
        parsed.error = error.what();
    }
    return parsed;
}

bool IsReplayMatch(const ReplayResult& replay, const kicad::BoardFingerprint& expected)
{
    return !replay.error && replay.fingerprint.has_value() && *replay.fingerprint == expected;
}

std::string ReplayLine(const ReplayResult& replay, const kicad::BoardFingerprint& expected)
{
    Json body{{"fingerprint_match", IsReplayMatch(replay, expected)},
              {"entries_replayed", replay.entriesReplayed},
              {"expected_fingerprint", FingerprintToJson(expected)},
              {"fingerprint", replay.fingerprint ? FingerprintToJson(*replay.fingerprint) : Json(nullptr)}};
    if (replay.error) {
        body["error"] = {
            {"code", replay.error->code}, {"message", replay.error->message}, {"hint", replay.error->hint}};
    }
    const Json line{{"replay", body}};
    return DumpLine(line);
}

} // namespace perfboard::kernel
