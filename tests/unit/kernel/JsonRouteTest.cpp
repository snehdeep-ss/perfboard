// Tests for the route step's JSON (D1-T13, D1-T14; perfboard/kernel/JsonRoute.hpp through JsonCodec.hpp): the
// route job request, its result line, and ROUTE entries (with what the run did with the board's own tracks)
// and undo steps in the journal line.

#include "perfboard/kernel/JsonCodec.hpp"

#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::kernel;

Request RequestOf(const std::string& line)
{
    const ParsedRequest parsed = ParseRequestLine(line);
    EXPECT_TRUE(parsed.request.has_value()) << parsed.error;
    return parsed.request.value_or(Request{});
}

std::string ErrorOf(const std::string& line)
{
    const ParsedRequest parsed = ParseRequestLine(line);
    EXPECT_FALSE(parsed.request.has_value()) << line;
    return parsed.error;
}

// D1-T13: a ROUTE entry keeps its router run, its session text and its routing step's summary; an undo across
// it keeps its steps in order. The record (texts, fills) is never written, so it comes back empty.
TEST(JsonRouteTest, ARouteJournalRoundTripsExactly)
{
    const JournalHeader header{"abc1234", "365e21af", "board.kicad_pcb", {0x1234567890ABCDEFULL, 999}, 1};
    const std::string sha(64, 'e');
    Journal journal;
    JournalEntry route;
    route.kind = JournalEntry::Kind::k_Route;
    route.intent = "route it";
    route.router.router = "freerouting";
    route.router.version = "2.5.0";
    route.router.binarySha256 = sha;
    route.router.arguments = {"-de", "board.dsn"};
    route.router.dsnEdits = {"3 widths raised"};
    route.router.dsnSha256 = sha;
    route.router.outputSha256 = sha;
    route.router.existing = perfboard::kicad::ExistingTracks::k_RipUp;
    route.session = "(session \"board.ses\" (routes))\n";
    const perfboard::kicad::RoutingSummary summary{
        {"id-new"}, {"id-old"}, sha, {{"zone-1", 0, 0xABCULL, 0xFFFFFFFFFFFFFFFFULL}}};
    perfboard::kicad::RoutingRecord record;
    record.created = {{"id-new", "(segment)"}};
    route.undo.emplace_back(RoutingStep{summary, record});
    journal.Append(route);
    JournalEntry undo;
    undo.kind = JournalEntry::Kind::k_Undo;
    undo.undoneToRevision = 0;
    undo.undo.emplace_back(RoutingStep{{{"id-old"}, {"id-new"}, sha, {}}, std::nullopt});
    undo.undo.emplace_back(perfboard::kicad::UndoRecord{});
    journal.Append(undo);

    const std::string line = JournalLine(header, journal, {0xFFULL, 1});
    EXPECT_EQ(line.find("(segment)"), std::string::npos) << "item texts stay out of the file";
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    const std::vector<JournalEntry>& back = loaded.journal.GetEntriesConst();
    ASSERT_EQ(back.size(), 2U);
    EXPECT_EQ(back[0].kind, JournalEntry::Kind::k_Route);
    EXPECT_EQ(back[0].router, route.router);
    EXPECT_EQ(back[0].session, route.session);
    ASSERT_EQ(back[0].undo.size(), 1U);
    const auto& step = std::get<RoutingStep>(back[0].undo[0]);
    EXPECT_EQ(step.summary, summary);
    EXPECT_FALSE(step.record.has_value());
    EXPECT_EQ(back[1].undo, undo.undo); // the routing step, then the placement step
    EXPECT_EQ(JournalLine(loaded.header, loaded.journal, loaded.atHead), line);
}

// D1-T14: an entry written before the field existed (D1-T13) replaced every unlocked track, so it reads back
// as a rip-up; a name that isn't one of the three is refused.
TEST(JsonRouteTest, WhatARunDidWithTheBoardsTracksIsReadBack)
{
    const JournalHeader header{"abc1234", "365e21af", "board.kicad_pcb", {1, 1}, 1};
    const std::string sha(64, 'e');
    Journal journal;
    JournalEntry route;
    route.kind = JournalEntry::Kind::k_Route;
    route.router.router = "freerouting";
    route.router.version = "2.5.0";
    route.router.binarySha256 = sha;
    route.router.dsnSha256 = sha;
    route.router.outputSha256 = sha;
    route.router.existing = perfboard::kicad::ExistingTracks::k_Keep;
    route.undo.emplace_back(RoutingStep{{{}, {}, sha, {}}, std::nullopt});
    journal.Append(route);
    const std::string line = JournalLine(header, journal, {1, 1});
    const std::string field = R"("existing":"keep",)";
    const std::size_t at = line.find(field);
    ASSERT_NE(at, std::string::npos) << line;

    const ParsedJournal kept = ParseJournalLine(line);
    ASSERT_TRUE(kept.loaded.has_value()) << kept.error;
    EXPECT_EQ(kept.loaded.value_or(LoadedJournal{}).journal.GetEntriesConst().at(0).router.existing,
              perfboard::kicad::ExistingTracks::k_Keep);

    const ParsedJournal old = ParseJournalLine(std::string(line).erase(at, field.size()));
    ASSERT_TRUE(old.loaded.has_value()) << old.error;
    EXPECT_EQ(old.loaded.value_or(LoadedJournal{}).journal.GetEntriesConst().at(0).router.existing,
              perfboard::kicad::ExistingTracks::k_RipUp);

    const ParsedJournal bad =
        ParseJournalLine(std::string(line).replace(at, field.size(), R"("existing":"sideways",)"));
    EXPECT_FALSE(bad.loaded.has_value());
    EXPECT_NE(bad.error.find("expected keep, rip_up or clear"), std::string::npos) << bad.error;
}

TEST(JsonRouteTest, ReadsARouteJob)
{
    const auto route = std::get<RouteRequest>(RequestOf(
        R"({"route": {"branch": {"branch_id": "main"}, "expect_revision": 3, "intent": "route all",
            "max_passes": 20, "time_budget_ms": 60000}})"));
    RouteRequest expected;
    expected.branchId = "main";
    expected.expectRevision = 3;
    expected.intent = "route all";
    expected.maxPasses = 20;
    expected.timeBudgetMs = 60'000;
    EXPECT_EQ(route, expected);
    EXPECT_EQ(std::get<RouteRequest>(RequestOf(R"({"route": {}})")), RouteRequest{});
    EXPECT_EQ(std::get<RouteRequest>(RequestOf(R"({"route": {"router": "freerouting"}})")).router,
              k_freeroutingName);
    // D1-T14: the board's own tracks are kept unless the job says otherwise; clearing wins over rip-up.
    const auto cleared =
        std::get<RouteRequest>(RequestOf(R"({"route": {"clear_existing": true, "allow_rip_up": true}})"));
    EXPECT_TRUE(cleared.clearExisting);
    EXPECT_TRUE(cleared.allowRipUp);
    EXPECT_EQ(ExistingTracksOf(cleared), perfboard::kicad::ExistingTracks::k_Clear);
    EXPECT_EQ(ExistingTracksOf(std::get<RouteRequest>(RequestOf(R"({"route": {"allow_rip_up": true}})"))),
              perfboard::kicad::ExistingTracks::k_RipUp);
    EXPECT_EQ(ExistingTracksOf(RouteRequest{}), perfboard::kicad::ExistingTracks::k_Keep);
    EXPECT_EQ(ErrorOf(R"({"route": {"nets": ["GND"]}})"), "route: unknown field 'nets'");
    EXPECT_EQ(ErrorOf(R"({"route": {"max_passes": 1.5}})"),
              "route.max_passes: expected a whole number from -2147483648 to 2147483647");
}

TEST(JsonRouteTest, ARouteResultLineKeepsTheTimesApart)
{
    RouteResult result;
    result.apply.isCommitted = true;
    result.apply.newRevision = 1;
    RouteReport report;
    report.run.router = "freerouting";
    report.run.version = "2.5.0";
    report.createdItems = 40;
    report.removedItems = 12;
    report.connections = 200;
    report.unroutedBefore = 148;
    report.unroutedAfter = 1;
    report.routedLength = perfboard::core::Nm(3'000'000);
    report.vias = 9;
    report.stackedVias = 2;
    result.report = report;
    result.timing = {5.0, 2000.0, 300.0};
    const std::string line = RouteResultLine(result);
    EXPECT_TRUE(line.starts_with(R"({"route":{)")) << line;
    EXPECT_NE(line.find(R"("created_items":40)"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("removed_items":12)"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("completion":0.995)"), std::string::npos) << line; // 199 of 200 routed
    EXPECT_NE(line.find(R"("existing":"keep")"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("via_count":9)"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("stacked_vias":2)"), std::string::npos) << line;
    const std::size_t timing = line.find(R"("timing":)");
    ASSERT_NE(timing, std::string::npos);
    EXPECT_GT(line.find("router_ms"), timing) << line;
    EXPECT_EQ(RouteResultLine({}).find("report"), std::string::npos); // refused before a session came back
}

TEST(JsonRouteTest, BadRouteEntriesAreRejected)
{
    const std::string head =
        R"({"journal": {"header": {"engine_commit": "", "kicad_commit": "", "board_path": "",
        "load_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "item_id_seed": 1},
        "head_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "entries": )";
    // A router only on a ROUTE entry, which needs one; one undo shape, not both.
    const std::string apply =
        R"({"revision": 1, "kind": "APPLY", "intent": "", "ops": [], "after": [], "session": "",
        "undo": {"footprints": [], "net_changes": []}})";
    EXPECT_EQ(ParseJournalLine(head + "[" + apply + "]}}").error,
              "journal.entries[0]: only a ROUTE entry has 'session' or 'tracks'");
    const std::string route =
        R"({"revision": 1, "kind": "ROUTE", "intent": "", "ops": [], "after": [], "undo_steps": []})";
    EXPECT_EQ(ParseJournalLine(head + "[" + route + "]}}").error,
              "journal.entries[0]: a ROUTE entry needs 'router'");
    const std::string both =
        R"({"revision": 1, "kind": "APPLY", "intent": "", "ops": [], "after": [], "undo_steps": [],
        "undo": {"footprints": [], "net_changes": []}})";
    EXPECT_EQ(ParseJournalLine(head + "[" + both + "]}}").error,
              "journal.entries[0]: 'undo' and 'undo_steps' can't both be set");
}

// M5-T10: a REFILL entry keeps its routing step's summary with no items (the fills after it: what a replay
// compares), never the saved fills; its expected revision too.
TEST(JsonRouteTest, ARefillJournalRoundTripsExactly)
{
    const JournalHeader header{"abc1234", "365e21af", "board.kicad_pcb", {0x1234567890ABCDEFULL, 999}, 1};
    const std::string noTexts(64, 'f'); // stands for the hash of no items
    Journal journal;
    JournalEntry refill;
    refill.kind = JournalEntry::Kind::k_Refill;
    refill.intent = "refill every pour";
    refill.expectRevision = 0;
    const perfboard::kicad::RoutingSummary summary{
        {}, {}, noTexts, {{"zone-1", 4, 0xABCULL, 0x1ULL}, {"zone-2", 6, 0x2ULL, 0xFFFFFFFFFFFFFFFFULL}}};
    refill.undo.emplace_back(RoutingStep{summary, perfboard::kicad::RoutingRecord{}});
    journal.Append(refill);

    const std::string line = JournalLine(header, journal, {0xFFULL, 1});
    EXPECT_NE(line.find(R"("kind":"REFILL")"), std::string::npos) << line;
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    const std::vector<JournalEntry>& back = loaded.journal.GetEntriesConst();
    ASSERT_EQ(back.size(), 1U);
    EXPECT_EQ(back[0].kind, JournalEntry::Kind::k_Refill);
    EXPECT_EQ(back[0].intent, refill.intent);
    EXPECT_EQ(back[0].expectRevision, std::optional<std::uint64_t>(0));
    ASSERT_EQ(back[0].undo.size(), 1U);
    const auto& step = std::get<RoutingStep>(back[0].undo[0]);
    EXPECT_EQ(step.summary, summary);
    EXPECT_FALSE(step.record.has_value());
    EXPECT_EQ(JournalLine(loaded.header, loaded.journal, loaded.atHead), line);
    const std::vector<Decision> decisions = loaded.journal.ToDecisions();
    ASSERT_EQ(decisions.size(), 1U);
    EXPECT_EQ(decisions[0].rationale, "refilled every copper pour (2 zone layers with copper after)");
}

// M5-T10: a REFILL entry changes the pours only: no ops, no footprint after it, one routing step with no
// items.
TEST(JsonRouteTest, BadRefillEntriesAreRejected)
{
    const std::string head =
        R"({"journal": {"header": {"engine_commit": "", "kicad_commit": "", "board_path": "",
        "load_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "item_id_seed": 1},
        "head_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "entries": )";
    const std::string sha(64, 'e');
    const std::string step = R"({"routing": {"created_ids": [], "removed_ids": [], "texts_sha256": ")" + sha +
                             R"(", "fills_after": []}})";
    const std::string good =
        R"({"revision": 1, "kind": "REFILL", "intent": "", "ops": [], "after": [], "undo_steps": [)" + step +
        "]}";
    EXPECT_TRUE(ParseJournalLine(head + "[" + good + "]}}").loaded.has_value());
    const std::string error = "journal.entries[0]: a REFILL entry has no ops, no footprints after it and one "
                              "routing step with no items";
    const std::string none = R"({"revision": 1, "kind": "REFILL", "intent": "", "ops": [], "after": [],
        "undo_steps": []})";
    EXPECT_EQ(ParseJournalLine(head + "[" + none + "]}}").error, error);
    const std::string placement = R"({"revision": 1, "kind": "REFILL", "intent": "", "ops": [], "after": [],
        "undo": {"footprints": [], "net_changes": []}})";
    EXPECT_EQ(ParseJournalLine(head + "[" + placement + "]}}").error, error);
    const std::string withItem =
        R"({"revision": 1, "kind": "REFILL", "intent": "", "ops": [], "after": [], "undo_steps": [)"
        R"({"routing": {"created_ids": ["id-1"], "removed_ids": [], "texts_sha256": ")" +
        sha + R"(", "fills_after": []}}]})";
    EXPECT_EQ(ParseJournalLine(head + "[" + withItem + "]}}").error, error);
    const std::string routed =
        R"({"revision": 1, "kind": "REFILL", "intent": "", "ops": [], "after": [], "router": {}, "undo_steps": [)" +
        step + "]}";
    EXPECT_EQ(ParseJournalLine(head + "[" + routed + "]}}").error,
              "journal.entries[0]: only a ROUTE entry has 'router'");
}

// M7-T5: Loom's request fields; which routers there are is the Session's check, not the reader's.
TEST(JsonRouteTest, ReadsALoomRouteJob)
{
    const auto route = std::get<RouteRequest>(
        RequestOf(R"({"route": {"router": "loom", "clear_existing": true, "allowed_layers": [0, 2]}})"));
    EXPECT_EQ(route.router, "loom");
    EXPECT_EQ(route.allowedLayers, (std::vector<std::int32_t>{0, 2}));
    EXPECT_EQ(RouteRequest{}.router, "loom"); // M7b-T16: the default
    EXPECT_TRUE(RouteRequest{}.allowedLayers.empty());
    EXPECT_EQ(std::get<RouteRequest>(RequestOf(R"({"route": {"router": "sideways"}})")).router, "sideways");
    EXPECT_EQ(ErrorOf(R"({"route": {"allowed_layers": ["F.Cu"]}})"),
              "route.allowed_layers[0]: expected a whole number from -2147483648 to 2147483647");
    EXPECT_EQ(ErrorOf(R"({"route": {"allowed_layers": 0}})"), "route.allowed_layers: expected a list");
    // M7b-T8: the fallback's switch, left out (the engine's default), off or on; a yes/no only.
    EXPECT_FALSE(route.loomFallback.has_value());
    EXPECT_EQ(std::get<RouteRequest>(RequestOf(R"({"route": {"loom_fallback": false}})")).loomFallback,
              std::optional<bool>(false));
    EXPECT_EQ(std::get<RouteRequest>(RequestOf(R"({"route": {"loom_fallback": true}})")).loomFallback,
              std::optional<bool>(true));
    EXPECT_EQ(IsLoomFallbackOn(RouteRequest{}), k_isLoomFallbackOnByDefault);
    EXPECT_NE(ErrorOf(R"({"route": {"loom_fallback": 0}})"), "");
}

// One of each kind, as Loom's track list keeps them.
std::vector<perfboard::kicad::TrackData> SomeTracks()
{
    using perfboard::core::Nm;
    using perfboard::kicad::TrackKind;
    perfboard::kicad::TrackData segment;
    segment.net = "GND";
    segment.start = {Nm{1'000'000}, Nm{2'000'000}};
    segment.end = {Nm{3'000'000}, Nm{2'000'000}};
    segment.width = Nm{250'000};
    perfboard::kicad::TrackData arc = segment;
    arc.kind = TrackKind::k_Arc;
    arc.layer = arc.endLayer = 4; // In1.Cu
    arc.mid = {Nm{2'000'000}, Nm{1'000'000}};
    perfboard::kicad::TrackData via;
    via.kind = TrackKind::k_Via;
    via.net = "/CH1/OUT";
    via.layer = 0;
    via.endLayer = 2;
    via.start = via.end = {Nm{5'000'000}, Nm{-6'000'000}};
    via.width = Nm{800'000};
    via.drill = Nm{400'000};
    via.isFree = true;
    return {segment, arc, via};
}

// M7-T5: a Loom ROUTE entry keeps its router run (with its allowed layers and its tracks' hash) and its track
// list instead of a session; layers by name; written again byte for byte.
TEST(JsonRouteTest, ALoomRouteJournalRoundTripsExactly)
{
    const JournalHeader header{"abc1234", "137344c0", "board.kicad_pcb", {1, 1}, 1};
    Journal journal;
    JournalEntry route;
    route.kind = JournalEntry::Kind::k_Route;
    route.intent = "route it with Loom";
    route.router.router = "loom";
    route.router.version = "0.1";
    route.router.outputSha256 = std::string(64, 'c');
    route.router.existing = perfboard::kicad::ExistingTracks::k_Clear;
    route.router.allowedLayers = {0, 4};
    route.router.rulesLeftToDrc = {"no_vias_inside_u1"}; // M7-T11
    route.router.netsNotTried = {"GND", "Net-(U1-Pad3)"};
    route.router.mayHaveHitTimeLimit = true; // M7-T12b
    route.router.loomFallback = false;       // M7b-T8
    route.tracks = SomeTracks();
    route.undo.emplace_back(RoutingStep{{{"id-new"}, {}, std::string(64, 'e'), {}}, std::nullopt});
    journal.Append(route);

    const std::string line = JournalLine(header, journal, {1, 1});
    EXPECT_NE(line.find(R"("rules_left_to_drc":["no_vias_inside_u1"])"), std::string::npos) << line;
    EXPECT_NE(line.find(R"j("nets_not_tried":["GND","Net-(U1-Pad3)"])j"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("may_have_hit_time_limit":true)"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("loom_fallback":false)"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("layer":"In1.Cu")"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("allowed_layers":["F.Cu","In1.Cu"])"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("tracks_sha256":")"), std::string::npos) << line;
    EXPECT_EQ(line.find("session"), std::string::npos) << "a Loom entry has no session";
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    const JournalEntry& back = loaded.journal.GetEntriesConst().at(0);
    EXPECT_EQ(back.router, route.router);
    EXPECT_EQ(back.tracks, route.tracks);
    EXPECT_TRUE(back.session.empty());
    EXPECT_EQ(JournalLine(loaded.header, loaded.journal, loaded.atHead), line);
    EXPECT_EQ(TracksText(back.tracks), TracksText(route.tracks)); // what the tracks' hash covers
}

// M7-T11: Loom's counts and its two new times are in `run`'s route line (not in the journal).
TEST(JsonRouteTest, LoomsCountsAndTimesAreInTheRouteLine)
{
    RouteResult result;
    result.timing.planMs = 25.5;
    result.timing.retryMs = 3'000.25;
    result.timing.slowestWalkaroundCallMs = 120.5; // M7-T12
    result.timing.slowestShoveCallMs = 40.25;
    result.timing.ripUpMs = 500.5;    // M7-T12c
    result.timing.searchMs = 400.25;  // M7-T12h
    result.timing.firstPassMs = 90.5; // M7b-T9
    LoomStats stats;
    stats.planned = 200;
    stats.planRounds = 1;
    stats.drawnPlanned = 170;
    stats.drawnFree = 2;
    stats.joined = 1;
    stats.drawnRetry = 16;
    stats.drawnRipUp = 2; // M7-T12c
    stats.ripUpTries = 5;
    stats.ripUpPasses = 3; // M7-T12g
    stats.isRipUpCutShort = true;
    stats.searches = 7; // M7-T12h
    stats.searchRefused = 1;
    stats.searchKept = 4;
    stats.pathsWritten = 6; // M7-T12i
    stats.pathsFellBack = 2;
    stats.stackedViasDropped = 9; // M7-T12j
    stats.viasCleaned = 3;
    stats.failed = 10;
    stats.notTried = 1;
    stats.vias = 64;
    stats.passedWaypoints = 13;
    stats.walkaroundLimitsFired = 0; // M7-T12b: counted (a check run)
    stats.shoveLimitsFired = 2;
    result.loom = stats;
    const std::string line = RouteResultLine(result);
    for (const char* field : {R"("plan_ms":25.5)",
                              R"("retry_ms":3000.25)",
                              R"("slowest_walkaround_call_ms":120.5)",
                              R"("slowest_shove_call_ms":40.25)",
                              R"("planned":200)",
                              R"("plan_rounds":1)",
                              R"("plan_overflow":0)",
                              R"("drawn_planned":170)",
                              R"("drawn_free":2)",
                              R"("joined":1)",
                              R"("drawn_retry":16)",
                              R"("failed":10)",
                              R"("not_tried":1)",
                              R"("vias":64)",
                              R"("passed_waypoints":13)",
                              R"("rip_up_ms":500.5)",
                              R"("drawn_rip_up":2)",
                              R"("rip_up_tries":5)",
                              R"("rip_up_passes":3)",
                              R"("rip_up_cut_short":true)",
                              R"("search_ms":400.25)",
                              R"("first_pass_ms":90.5)",
                              R"("searches":7)",
                              R"("search_refused":1)",
                              R"("search_kept":4)",
                              R"("paths_written":6)",
                              R"("paths_fell_back":2)",
                              R"("stacked_vias_dropped":9)",
                              R"("vias_cleaned":3)",
                              R"("limits_fired":{"shove":2,"walkaround":0})"}) {
        EXPECT_NE(line.find(field), std::string::npos) << field << " in " << line;
    }
    result.loom->walkaroundLimitsFired = -1; // not counted: not in the line
    result.loom->shoveLimitsFired = -1;
    EXPECT_EQ(RouteResultLine(result).find("limits_fired"), std::string::npos);
    result.loom.reset();
    EXPECT_EQ(RouteResultLine(result).find(R"("loom")"), std::string::npos)
        << "Freerouting's line has no counts";
}

// M7b-T7: the cross-check goes in the loom line only when it ran: the pieces, the differences and each one
// with what it hit; a failed check, as its error alone.
TEST(JsonRouteTest, TheCrossCheckIsInTheLoomLineOnlyWhenItRan)
{
    RouteResult result;
    result.loom = LoomStats{};
    EXPECT_EQ(RouteResultLine(result).find("cross_check"), std::string::npos);
    perfboard::kicad::CrossCheck check;
    check.pieces = 12;
    perfboard::kicad::CrossCheckDifference difference;
    difference.piece.kind = perfboard::kicad::TrackKind::k_Via;
    difference.piece.net = "GND";
    difference.piece.start = {perfboard::core::Nm(1'000), perfboard::core::Nm(2'000)};
    difference.piece.end = difference.piece.start;
    perfboard::kicad::PieceHit hit;
    hit.kind = perfboard::kicad::HitKind::k_Pad;
    hit.name = "U1.3";
    hit.net = "VCC";
    hit.clearanceNm = 199'500;
    hit.shortNm = 2'000;
    difference.hits.push_back(hit);
    check.differences.push_back(difference);
    result.loom->crossCheck = check;
    const std::string line = RouteResultLine(result);
    for (const char* field : {R"("cross_check":{"differences":1)", R"("pieces":12)", R"("piece":"via")",
                              R"("net":"GND")", R"("layer":"F.Cu")", R"("ax_nm":1000)", R"("kind":"pad")",
                              R"("name":"U1.3")", R"("clearance_nm":199500)", R"("short_nm":2000)"}) {
        EXPECT_NE(line.find(field), std::string::npos) << field << " in " << line;
    }
    result.loom->crossCheck = perfboard::kicad::CrossCheck{};
    result.loom->crossCheck->error = "KiCad's router failed";
    EXPECT_NE(RouteResultLine(result).find(R"("cross_check":{"error":"KiCad's router failed"})"),
              std::string::npos);
}

// M7-T11: Loom 0.1's entries (M7-T5, T6) have no rules_left_to_drc and nets_not_tried; they still read.
TEST(JsonRouteTest, ALoomZeroOneEntryStillReads)
{
    const std::string line =
        R"({"journal": {"header": {"engine_commit": "", "kicad_commit": "", "board_path": "",
        "load_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "item_id_seed": 1},
        "head_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "entries": [)"
        R"({"revision": 1, "kind": "ROUTE", "intent": "", "ops": [], "after": [], "undo_steps": [], )"
        R"("router": {"name": "loom", "version": "0.1", "tracks_sha256": ")" +
        std::string(64, 'c') + R"(", "existing": "clear", "allowed_layers": ["F.Cu"]}, "tracks": []}]}})";
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    const JournalEntry& entry = loaded.journal.GetEntriesConst().at(0);
    EXPECT_EQ(entry.router.version, "0.1");
    EXPECT_EQ(entry.router.allowedLayers, (std::vector<std::int32_t>{0}));
    EXPECT_TRUE(entry.router.rulesLeftToDrc.empty());
    EXPECT_TRUE(entry.router.netsNotTried.empty());
    EXPECT_FALSE(entry.router.mayHaveHitTimeLimit); // M7-T12b: not in entries before it
}

TEST(JsonRouteTest, BadLoomEntriesAreRejected)
{
    const std::string head =
        R"({"journal": {"header": {"engine_commit": "", "kicad_commit": "", "board_path": "",
        "load_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "item_id_seed": 1},
        "head_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "entries": [)";
    const std::string router = R"("router": {"name": "loom", "version": "0.1", "tracks_sha256": ")" +
                               std::string(64, 'c') + R"(", "existing": "clear", "allowed_layers": []})";
    const auto entry = [&](const std::string& rest) {
        return head +
               R"({"revision": 1, "kind": "ROUTE", "intent": "", "ops": [], "after": [], "undo_steps": [], )" +
               router + rest + "}]}}";
    };
    EXPECT_EQ(ParseJournalLine(entry("")).error,
              "journal.entries[0]: a loom ROUTE entry has 'tracks' and no 'session'");
    EXPECT_EQ(ParseJournalLine(entry(R"(, "tracks": [], "session": "")")).error,
              "journal.entries[0]: a loom ROUTE entry has 'tracks' and no 'session'");
    const std::string track =
        R"({"kind": "segment", "net": "GND", "start": [0, 0], "end": [1, 0], "width": 1, )";
    EXPECT_EQ(
        ParseJournalLine(entry(R"(, "tracks": [)" + track + R"("layer": "Top"}])")).error,
        "journal.entries[0].tracks[0].layer: expected a copper layer's name: F.Cu, In1.Cu to In30.Cu, B.Cu");
    EXPECT_EQ(ParseJournalLine(entry(R"(, "tracks": [)" + track + R"("layer": "F.Cu", "drill": 1}])")).error,
              "journal.entries[0].tracks[0]: unknown field 'drill'");
    const std::string sideways =
        R"(, "tracks": [{"kind": "spiral", "net": "GND", "layer": "F.Cu", "start": [0, 0], "end": [1, 0], "width": 1}])";
    EXPECT_EQ(ParseJournalLine(entry(sideways)).error,
              "journal.entries[0].tracks[0].kind: expected segment, arc or via");
    std::string byNumber = entry(R"(, "tracks": [])");
    byNumber.replace(byNumber.find(R"("allowed_layers": [])"), 20, R"("allowed_layers": [0])");
    EXPECT_EQ(ParseJournalLine(byNumber).error,
              "journal.entries[0].router.allowed_layers[0]: expected a string");
    // M7-T12b: whether a time limit may have fired is a yes/no.
    const auto withLimit = [&](const std::string& value) {
        std::string line = entry(R"(, "tracks": [])");
        line.replace(line.find(R"("allowed_layers": [])"), 20,
                     R"("allowed_layers": [], "may_have_hit_time_limit": )" + value);
        return ParseJournalLine(line).error;
    };
    EXPECT_EQ(withLimit("false"), "");
    EXPECT_NE(withLimit("0"), "");
    EXPECT_NE(withLimit(R"("no")"), "");
    // M7b-T8: whether the fallback was on is a yes/no; left out (an entry from before) it reads as unknown.
    const auto withFallback = [&](const std::string& value) {
        std::string line = entry(R"(, "tracks": [])");
        line.replace(line.find(R"("allowed_layers": [])"), 20,
                     R"("allowed_layers": [], "loom_fallback": )" + value);
        return ParseJournalLine(line).error;
    };
    EXPECT_EQ(withFallback("true"), "");
    EXPECT_NE(withFallback("1"), "");
    const ParsedJournal before = ParseJournalLine(entry(R"(, "tracks": [])"));
    ASSERT_TRUE(before.loaded.has_value()) << before.error;
    EXPECT_FALSE(before.loaded.value_or(LoadedJournal{})
                     .journal.GetEntriesConst()
                     .at(0)
                     .router.loomFallback.has_value());
}

// M7-T5: the journal's layer names, from KiCad's numbering (pinned to KiCad itself by an integration test).
TEST(CopperLayerNames, NamesAndNumbersRoundTrip)
{
    using perfboard::kicad::CopperLayerName;
    using perfboard::kicad::CopperLayerNumber;
    EXPECT_EQ(CopperLayerName(0), "F.Cu");
    EXPECT_EQ(CopperLayerName(2), "B.Cu");
    EXPECT_EQ(CopperLayerName(4), "In1.Cu");
    EXPECT_EQ(CopperLayerName(62), "In30.Cu");
    for (std::int32_t layer = 0; layer <= 62; layer += 2) {
        EXPECT_EQ(CopperLayerNumber(CopperLayerName(layer)), layer) << layer;
    }
    for (const std::int32_t notCopper : {-1, 1, 3, 63, 64, 127}) {
        EXPECT_EQ(CopperLayerName(notCopper), "") << notCopper;
    }
    for (const char* bad : {"", "F.cu", "In0.Cu", "In31.Cu", "In01.Cu", "In1.Cux", "In.Cu", "In+1.Cu",
                            "In2147483647.Cu", "In1073741823.Cu", "In-1.Cu"}) {
        EXPECT_EQ(CopperLayerNumber(bad), std::nullopt) << bad;
    }
}

} // namespace
