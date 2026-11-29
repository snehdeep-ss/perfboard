// Tests for JsonCodec (perfboard/kernel/JsonCodec.hpp): requests in the proto's names, strict rejection
// of bad input (never a crash), result lines, and an exact journal round trip.

#include "perfboard/kernel/JsonCodec.hpp"

#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::Nm;
using namespace perfboard::kernel;

Transaction ParseApply(const std::string& line)
{
    const ParsedRequest parsed = ParseRequestLine(line);
    EXPECT_TRUE(parsed.request.has_value()) << parsed.error;
    const auto* transaction = parsed.request ? std::get_if<Transaction>(&*parsed.request) : nullptr;
    return transaction != nullptr ? *transaction : Transaction{};
}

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

TEST(JsonCodecTest, ReadsATransactionInTheProtosNames)
{
    const Transaction transaction = ParseApply(
        R"({"apply": {"branch": {"branch_id": "main"}, "expect_revision": 4, "allow_partial": false, "dry_run": true,
            "checks": {"ratsnest": true}, "intent": "decouple U1",
            "ops": [
              {"op_id": "a", "rationale": "close to the pin", "sources": [{"kind": "datasheet", "locator": "p.12"}],
               "place_at": {"item": {"refdes": "C1"}, "position": {"x_nm": 1000000, "y_nm": -2000000},
                            "rotation_ddeg": 900, "side": "SIDE_BOTTOM"}},
              {"op_id": "b", "rotate": {"item": {"uuid": "id-u1"}, "rotation_ddeg": -450}},
              {"op_id": "c", "flip": {"item": {"refdes": "R3"}}},
              {"op_id": "d", "lock": {"item": {"refdes": "J1"}, "locked": true}},
              {"op_id": "e", "add_via": {"anything": "is not read"}}]}})");
    EXPECT_EQ(transaction.branchId, "main");
    EXPECT_EQ(transaction.expectRevision, 4U);
    EXPECT_TRUE(transaction.isAtomic);
    EXPECT_TRUE(transaction.isDryRun);
    EXPECT_EQ(transaction.intent, "decouple U1");
    ASSERT_EQ(transaction.ops.size(), 5U);
    const auto& place = std::get<PlaceAt>(transaction.ops[0].kind);
    EXPECT_EQ(place.item, (ItemRef{ItemRef::Kind::k_Refdes, "C1"}));
    EXPECT_EQ(place.position, (perfboard::kicad::PointNm{Nm(1'000'000), Nm(-2'000'000)}));
    EXPECT_EQ(place.rotation, Ddeg(900));
    EXPECT_EQ(place.side, Side::k_Bottom);
    EXPECT_EQ(transaction.ops[0].sources.at(0).locator, "p.12");
    EXPECT_EQ(std::get<Rotate>(transaction.ops[1].kind).rotation, Ddeg(-450));
    EXPECT_EQ(std::get<Flip>(transaction.ops[2].kind).item.value, "R3");
    EXPECT_TRUE(std::get<Lock>(transaction.ops[3].kind).isLocked);
    EXPECT_EQ(std::get<UnsupportedOp>(transaction.ops[4].kind).kind, "add_via"); // the planner says "not yet"
}

TEST(JsonCodecTest, MissingFieldsTakeTheProtosDefaults)
{
    const Transaction transaction =
        ParseApply(R"({"apply": {"ops": [{"op_id": "a", "flip": {"item": {"refdes": "R1"}}}]}})");
    EXPECT_TRUE(transaction.isAtomic); // allow_partial unset: all-or-nothing (M3-T3)
    EXPECT_FALSE(transaction.expectRevision.has_value());
    EXPECT_FALSE(transaction.isDryRun);
}

TEST(JsonCodecTest, ReadsTheOtherRequests)
{
    const Request undo = RequestOf(R"({"undo": {"to_revision": 2, "intent": "back"}})");
    ASSERT_TRUE(std::holds_alternative<UndoRequest>(undo));
    EXPECT_EQ(std::get<UndoRequest>(undo).toRevision, 2U);
    EXPECT_TRUE(std::holds_alternative<FingerprintRequest>(RequestOf(R"({"fingerprint": {}})")));
    EXPECT_TRUE(std::holds_alternative<JournalRequest>(RequestOf(R"({"journal": {}})")));
    EXPECT_TRUE(std::holds_alternative<FootprintsRequest>(RequestOf(R"({"footprints": {}})")));
    // M5-T9: an undo may ask for the scoped DRC; a full DRC is a request of its own.
    const Request checked =
        RequestOf(R"({"undo": {"to_revision": 1, "intent": "", "checks": {"scoped_drc": true}}})");
    EXPECT_TRUE(std::get<UndoRequest>(checked).checks.scopedDrc);
    EXPECT_FALSE(std::get<UndoRequest>(undo).checks.scopedDrc);
    EXPECT_TRUE(std::holds_alternative<DrcRequest>(RequestOf(R"({"drc": {}})")));
}

TEST(JsonCodecTest, RejectsBadInputWithThePathToTheProblem)
{
    EXPECT_EQ(ErrorOf("not json"), "not valid JSON");
    EXPECT_EQ(ErrorOf("[]"), "expected an object");
    EXPECT_EQ(ErrorOf("{}"), "needs one of its fields set");
    EXPECT_EQ(ErrorOf(R"({"apply": {}, "undo": {"to_revision": 1}})"),
              "'apply' and 'undo' can't both be set");
    EXPECT_EQ(ErrorOf(R"({"apply": {"oops": 1}})"), "apply: unknown field 'oops'");
    EXPECT_EQ(ErrorOf(R"({"apply": {"allow_partial": "yes"}})"),
              "apply.allow_partial: expected true or false");
    // `atomic` was retired in M3-T3 (reserved in the proto): it is an unknown field now.
    EXPECT_EQ(ErrorOf(R"({"apply": {"atomic": true}})"), "apply: unknown field 'atomic'");
    EXPECT_EQ(ErrorOf(R"({"apply": {"ops": {}}})"), "apply.ops: expected a list");
    EXPECT_EQ(ErrorOf(R"({"apply": {"ops": [{"op_id": "a"}]}})"),
              "apply.ops[0]: needs one of its fields set");
    EXPECT_EQ(
        ErrorOf(R"({"apply": {"ops": [{"op_id": "a", "flip": {"item": {"refdes": "R1"}}, "rotate": {}}]}})"),
        "apply.ops[0]: 'rotate' and 'flip' can't both be set");
    EXPECT_EQ(ErrorOf(R"({"apply": {"ops": [{"op_id": "a", "flip": {}}]}})"),
              "apply.ops[0].flip: missing field 'item'");
    EXPECT_EQ(
        ErrorOf(R"({"apply": {"ops": [{"op_id": "a", "flip": {"item": {"refdes": "R1", "uuid": "x"}}}]}})"),
        "apply.ops[0].flip.item: 'uuid' and 'refdes' can't both be set");
    EXPECT_EQ(
        ErrorOf(
            R"({"apply": {"ops": [{"op_id": "a", "rotate": {"item": {"refdes": "R1"}, "rotation_ddeg": 3000000000}}]}})"),
        "apply.ops[0].rotate.rotation_ddeg: expected a whole number from -2147483648 to 2147483647");
    EXPECT_EQ(
        ErrorOf(
            R"({"apply": {"ops": [{"op_id": "a", "rotate": {"item": {"refdes": "R1"}, "rotation_ddeg": 1.5}}]}})"),
        "apply.ops[0].rotate.rotation_ddeg: expected a whole number from -2147483648 to 2147483647");
    EXPECT_EQ(
        ErrorOf(
            R"({"apply": {"ops": [{"op_id": "a", "place_at": {"item": {"refdes": "R1"}, "side": "LEFT"}}]}})"),
        "apply.ops[0].place_at.side: expected \"SIDE_UNSPECIFIED\", \"SIDE_TOP\" or \"SIDE_BOTTOM\"");
    EXPECT_EQ(ErrorOf(R"({"undo": {"to_revision": -1}})"),
              "undo.to_revision: expected a whole number from 0 to 18446744073709551615");
    EXPECT_EQ(ErrorOf(R"({"fingerprint": {"extra": 1}})"), "fingerprint: unknown field 'extra'");
}

TEST(JsonCodecTest, RejectsDuplicateKeysAsProtobufDoes)
{
    // nlohmann alone would keep the last value: {"allow_partial": false, "allow_partial": true} would mean a
    // partial apply.
    EXPECT_EQ(ErrorOf(R"({"apply": {"allow_partial": false, "allow_partial": true}})"),
              "the key 'allow_partial' appears twice in one object");
    EXPECT_EQ(ErrorOf(R"({"fingerprint": {"x": 1}, "fingerprint": {}})"),
              "the key 'fingerprint' appears twice in one object");
    // The same key in two different objects is fine.
    EXPECT_TRUE(std::holds_alternative<Transaction>(RequestOf(
        R"({"apply": {"ops": [{"op_id": "a", "flip": {"item": {"refdes": "R1"}}}, {"op_id": "b", "flip": {"item": {"refdes": "R2"}}}]}})")));
}

TEST(JsonCodecTest, HugeOrDeeplyNestedLinesNeverCrash)
{
    EXPECT_EQ(ErrorOf(R"({"apply": {"intent": ")" + std::string(k_maxLineBytes, 'x') + R"("}})"),
              "the line is longer than 1 MB");
    // 300,000 nested lists in under 1 MB: parsed and destroyed without recursion (nlohmann 3.11).
    const std::string deep =
        R"({"apply": {"intent": )" + std::string(300'000, '[') + std::string(300'000, ']') + "}}";
    EXPECT_EQ(ErrorOf(deep), "apply.intent: expected a string");
}

TEST(JsonCodecTest, ResultLinesKeepTimingOutsideTheResult)
{
    ApplyResult result;
    result.newRevision = 3;
    result.isCommitted = true;
    result.results = {
        {"a", OpResult::Status::k_Ok, std::nullopt},
        {"b", OpResult::Status::k_Rejected, ErrorInfo{"LOCKED", "U1 is locked", {}, "unlock it first"}}};
    result.modifiedRefdes = {"C1", "R2"};
    result.durationMs = 1.25;
    const std::string line = ApplyResultLine("apply", result);
    EXPECT_NE(line.find(R"("timing":{"ms":1.25})"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("status":"STATUS_REJECTED")"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("diff":{"modified":["C1","R2"]})"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("new_revision":3)"), std::string::npos) << line;
    // M5-T9: the pours' age always; the check's time beside the call's.
    EXPECT_NE(
        line.find(
            R"("pours":{"filled_at_revision":0,"has_pours":false,"stale":false,"stale_since_revision":0})"),
        std::string::npos)
        << line;
    result.check = EditCheck{};
    result.check->checkMs = 0.5;
    const std::string checked = ApplyResultLine("apply", result);
    EXPECT_NE(checked.find(R"("check_ms":0.5)"), std::string::npos) << checked;
    EXPECT_NE(checked.find(R"("has_base":false)"), std::string::npos) << checked;
    // M5-T10: a refill's report in the result, its time beside the call's.
    RefillReport refill;
    refill.revision = 3;
    refill.zones = 2;
    refill.zoneLayers = 4;
    refill.zoneLayersChanged = 1;
    refill.poursBefore = {.hasPours = true, .filledAtRevision = 0, .staleSince = 1};
    refill.metricsBefore.unconnected = 7;
    refill.refillMs = 0.75;
    result.refill = refill;
    const std::string refilled = ApplyResultLine("apply", result);
    EXPECT_NE(refilled.find(R"("refill_ms":0.75)"), std::string::npos) << refilled;
    EXPECT_NE(
        refilled.find(R"("refill":{"metrics_before":{"ratsnest_length_nm":0,"routed_length_nm":0,)"
                      R"("unrouted_connections":7,"via_count":0},"pours_before":{"filled_at_revision":0,)"
                      R"("has_pours":true,"stale":true,"stale_since_revision":1},"revision":3,)"
                      R"("zone_layers":4,"zone_layers_changed":1,"zones":2})"),
        std::string::npos)
        << refilled;
    EXPECT_EQ(FingerprintLine({0xABCDEFULL, 42}),
              R"({"fingerprint":{"hash":"0000000000abcdef","text_bytes":42}})");
}

TEST(JsonCodecTest, ReadsAPlacementJobInTheProtosNames)
{
    const Request request = RequestOf(
        R"({"optimize_placement": {"branch": {"branch_id": "main"}, "expect_revision": 2, "dry_run": true,
            "intent": "finish the demo", "seed": 9, "seeds": 4, "threads": 2, "moves_per_seed": 5000,
            "time_budget_ms": 100, "allow_flip": true, "move_connectors": true, "move_mounting_holes": true,
            "move_test_points": true, "movable": [{"refdes": "R1"}, {"uuid": "id-c1"}], "fixed": [{"refdes": "U1"}],
            "edge_rules": [{"item": {"refdes": "J1"}, "edge": "EDGE_BOTTOM", "overhang_nm": 1000000,
                            "position_along": 0.25, "rotation_ddeg": 900},
                           {"item": {"refdes": "J2"}, "edge": "EDGE_LEFT"}],
            "decoupling_pairs": [{"cap_power": "C7.1", "ic_power": "U1.4", "cap_ground": "C7.2",
                                  "ic_ground": "U1.5"}],
            "gap_nm": 1000000, "part_gaps": [{"item": {"refdes": "U1"}, "gap_nm": 0}]}})");
    const auto* job = std::get_if<PlacementRequest>(&request);
    ASSERT_NE(job, nullptr);
    EXPECT_EQ(job->branchId, "main");
    EXPECT_EQ(job->expectRevision, 2U);
    EXPECT_TRUE(job->isDryRun);
    EXPECT_EQ(job->intent, "finish the demo");
    EXPECT_EQ(job->seed, 9U);
    EXPECT_EQ(job->seeds, 4);
    EXPECT_EQ(job->threads, 2);
    EXPECT_EQ(job->movesPerSeed, 5000);
    EXPECT_EQ(job->timeBudgetMs, 100);
    EXPECT_TRUE(job->canFlip && job->shouldMoveConnectors && job->shouldMoveMountingHoles &&
                job->shouldMoveTestPoints);
    ASSERT_EQ(job->movable.size(), 2U);
    EXPECT_EQ(job->movable[1], (ItemRef{ItemRef::Kind::k_Uuid, "id-c1"}));
    ASSERT_EQ(job->fixed.size(), 1U);
    ASSERT_EQ(job->edgeRules.size(), 2U);
    EXPECT_EQ(job->edgeRules[0], (EdgeRuleRequest{{ItemRef::Kind::k_Refdes, "J1"},
                                                  perfboard::model::BoardEdge::k_Bottom,
                                                  0.25,
                                                  Nm(1'000'000),
                                                  Ddeg(900)}));
    EXPECT_EQ(job->edgeRules[1], (EdgeRuleRequest{{ItemRef::Kind::k_Refdes, "J2"},
                                                  perfboard::model::BoardEdge::k_Left,
                                                  std::nullopt,
                                                  Nm(0),
                                                  std::nullopt})); // anywhere along, as placed
    EXPECT_EQ(job->decouplingPairs, (std::vector<DecouplingPairRequest>{{"C7.1", "U1.4", "C7.2", "U1.5"}}));
    EXPECT_EQ(job->gapNm, Nm(1'000'000));
    EXPECT_EQ(job->partGaps, (std::vector<PartGapRequest>{{{ItemRef::Kind::k_Refdes, "U1"}, Nm(0)}}));
    EXPECT_NE(ErrorOf(R"({"optimize_placement": {"part_gaps": [{"item": {"refdes": "U1"}, "gap": 1}]}})")
                  .find("part_gaps[0]"),
              std::string::npos);
    EXPECT_EQ(std::get<PlacementRequest>(RequestOf(R"({"optimize_placement": {}})")), PlacementRequest{});
    EXPECT_NE(
        ErrorOf(
            R"({"optimize_placement": {"edge_rules": [{"item": {"refdes": "J1"}, "edge": "EDGE_NORTH"}]}})")
            .find("edge_rules[0].edge: expected EDGE_LEFT"),
        std::string::npos);
    EXPECT_NE(ErrorOf(R"({"optimize_placement": {"seeds": 1.5}})").find("seeds"), std::string::npos);
}

TEST(JsonCodecTest, APlacementJobReadsWeightsAnUnsetEdgeAndRefusesBranchFields)
{
    const auto jobOf = [](const std::string& body) {
        const Request request = RequestOf(R"({"optimize_placement": )" + body + "}");
        const auto* job = std::get_if<PlacementRequest>(&request);
        return job != nullptr ? *job : PlacementRequest{};
    };
    const PlacementRequest weighed =
        jobOf(R"({"score": {"weights": {"wirelength": 2, "edge": 0.5}, "include_breakdown": true},
                  "time_budget_ms": 500, "candidates_to_return": 1, "respect_regions": true})");
    EXPECT_EQ(weighed.weights, (std::map<std::string, double>{{"edge", 0.5}, {"wirelength", 2.0}}));
    EXPECT_EQ(weighed.timeBudgetMs, 500);
    EXPECT_TRUE(jobOf(R"({"score": {}})").weights.empty());
    // No edge, or EDGE_UNSPECIFIED: read as "no side", which the job check refuses (as for the proto).
    for (const char* rule :
         {R"({"item": {"refdes": "J1"}})", R"({"item": {"refdes": "J1"}, "edge": "EDGE_UNSPECIFIED"})"}) {
        const PlacementRequest unset = jobOf(std::string(R"({"edge_rules": [)") + rule + "]}");
        ASSERT_EQ(unset.edgeRules.size(), 1U);
        EXPECT_FALSE(unset.edgeRules[0].edge.has_value());
    }
    EXPECT_NE(ErrorOf(R"({"optimize_placement": {"candidates_to_return": 2}})").find("branches (M6)"),
              std::string::npos);
    EXPECT_NE(ErrorOf(R"({"optimize_placement": {"strategy_labels": ["smallest"]}})").find("branches (M6)"),
              std::string::npos);
    EXPECT_NE(ErrorOf(R"({"optimize_placement": {"score": {"weights": {"edge": "high"}}}})").find("number"),
              std::string::npos);
    EXPECT_NE(ErrorOf(R"({"optimize_placement": {"time_budget_ms": 3000000000}})").find("time_budget_ms"),
              std::string::npos);
}

TEST(JsonCodecTest, APlacementResultLineKeepsTheSearchTimesApart)
{
    OptimizeResult result;
    result.apply.durationMs = 2.5;
    PlacementReport report;
    report.isLegal = true;
    report.fixed = {{"J1", "connector"}};
    report.seeds = {{17, 3.5, true, {}, 40, 0.75, 1e6, false}};
    report.searchSeconds = 0.5;
    report.threads = 8;
    report.after.pairDistanceNm = 12'000'000;
    report.decouplingPairCount = 3;
    report.areDecouplingPairsGiven = true;
    result.report = report;
    const std::string line = OptimizeResultLine(result);
    EXPECT_NE(line.find(R"("decoupling_pair_count":3,"decoupling_pairs_given":true)"), std::string::npos)
        << line;
    EXPECT_NE(line.find(R"("pair_distance_nm":12000000)"), std::string::npos) << line;
    EXPECT_TRUE(line.starts_with(R"({"optimize_placement":{)")) << line;
    EXPECT_NE(line.find(R"("fixed":[{"part":"J1","reason":"connector"}])"), std::string::npos) << line;
    EXPECT_NE(
        line.find(
            R"("seeds":[{"accepted":40,"cost":3.5,"hpwl_nm":0,"legal":true,"seed":17,"skipped":false}])"),
        std::string::npos)
        << line;
    const std::size_t timing = line.find(R"("timing":)");
    ASSERT_NE(timing, std::string::npos);
    EXPECT_EQ(line.find("search_ms"), line.find("search_ms", timing)) << line; // only in the timing
    EXPECT_EQ(line.find("threads"), line.find("threads", timing)) << line;
    EXPECT_EQ(line.find("tries_per_s"), line.find("tries_per_s", timing)) << line;
    EXPECT_EQ(OptimizeResultLine({}).find("report"), std::string::npos); // refused before the search
    // D1c-T5: the gap's numbers only when there are any, so lines from jobs without gaps stay as before.
    EXPECT_EQ(line.find("gap"), std::string::npos) << line;
    result.report->after.gapPairs = 2;
    result.report->gapOnlyParts = {"J1"};
    const std::string gapped = OptimizeResultLine(result);
    EXPECT_NE(gapped.find(R"("gap_pairs":2)"), std::string::npos) << gapped;
    EXPECT_NE(gapped.find(R"("gap_only_parts":["J1"])"), std::string::npos) << gapped;
    // L1-P2: the rules each part breaks and the board as given, in the proto's names, only when there are
    // any.
    EXPECT_EQ(line.find("rule_breaks"), std::string::npos) << line;
    EXPECT_EQ(line.find("as_given"), std::string::npos) << line;
    result.report->ruleBreaks = {
        {"C1", perfboard::solvers::PlacementRule::k_Overlap, {"J1"}, 1, true, false}};
    result.report->asGiven.movableBreaking = 1;
    result.report->asGiven.tooClose = 1;
    result.report->asGiven.byRule[0] = 1;
    const std::string why = OptimizeResultLine(result);
    EXPECT_NE(why.find(R"("rule_breaks":[{"as_given":true,"fixed":false,"others":["J1"],"others_total":1,)"
                       R"("part":"C1","rule":"RULE_OVERLAP"}])"),
              std::string::npos)
        << why;
    EXPECT_NE(
        why.find(R"("as_given":{"area":0,"edge":0,"gap":0,"keepout":0,"movable_breaking":1,"off_board":0,)"
                 R"("overlap":1,"too_close":1})"),
        std::string::npos)
        << why;
}

TEST(JsonCodecTest, JournalRoundTripsExactly)
{
    const JournalHeader header{"abc1234", "365e21af", "board.kicad_pcb", {0x1234567890ABCDEFULL, 999}, 1};
    Journal journal;
    JournalEntry apply;
    apply.intent = "move";
    apply.expectRevision = 0;
    apply.ops.push_back({{"a",
                          "why",
                          {{"datasheet", "U1", "p.3", "quote"}},
                          PlaceAt{{ItemRef::Kind::k_Refdes, "R1"}, {Nm(-5), Nm(7)}, Ddeg(333), Side::k_Top}},
                         "id-r1"});
    // Doubles that don't print short: they must read back to the very same value.
    const perfboard::kicad::FootprintSnapshot before{
        "id-r1", {Nm(1), Nm(2)}, 33.300000000000004, false, true, {{"id-ref", 0.1 + 0.2, -1, 1, true}}};
    apply.undo.emplace_back(perfboard::kicad::UndoRecord{{before}, {{"id-via", 12}}});
    apply.after = {before};
    apply.fingerprint = perfboard::kicad::BoardFingerprint{7, 8};
    journal.Append(apply);
    JournalEntry undo;
    undo.kind = JournalEntry::Kind::k_Undo;
    undo.undoneToRevision = 0;
    undo.undo.emplace_back(perfboard::kicad::UndoRecord{{before}, {}});
    journal.Append(undo);

    const std::string line = JournalLine(header, journal, {0xFFULL, 1});
    EXPECT_EQ(line.find("undo_steps"), std::string::npos) << "a placement-only journal keeps its M2 shape";
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    EXPECT_EQ(loaded.header.engineCommit, "abc1234");
    EXPECT_EQ(loaded.header.loadFingerprint, header.loadFingerprint);
    EXPECT_EQ(loaded.atHead, (perfboard::kicad::BoardFingerprint{0xFFULL, 1}));
    ASSERT_EQ(loaded.journal.GetHeadRevision(), 2U);
    const JournalEntry& back = loaded.journal.GetEntriesConst()[0];
    EXPECT_EQ(back.undo, apply.undo);
    EXPECT_EQ(back.after, apply.after); // 33.300000000000004 and 0.1 + 0.2 exactly
    EXPECT_EQ(back.expectRevision, 0U);
    EXPECT_EQ(back.fingerprint, apply.fingerprint);
    EXPECT_EQ(back.ops.at(0).footprintId, "id-r1");
    EXPECT_EQ(std::get<PlaceAt>(back.ops.at(0).op.kind).rotation, Ddeg(333));
    EXPECT_EQ(loaded.journal.GetEntriesConst()[1].kind, JournalEntry::Kind::k_Undo);
    EXPECT_EQ(JournalLine(loaded.header, loaded.journal, loaded.atHead), line); // byte for byte
}

TEST(JsonCodecTest, TellsJournalLinesFromOtherLinesEvenWhenBroken)
{
    EXPECT_FALSE(
        ParseJournalLine(R"({"fingerprint":{"hash":"0000000000000001","text_bytes":1}})").isJournalLine);
    EXPECT_FALSE(ParseJournalLine("garbage").isJournalLine);
    const ParsedJournal broken = ParseJournalLine(R"({"journal": {"header": "broken"}})");
    EXPECT_TRUE(broken.isJournalLine); // replay must report it, not fall back to an older journal
    EXPECT_FALSE(broken.loaded.has_value());
    EXPECT_TRUE(
        ParseJournalLine(R"({"journal": {"header": )").isJournalLine);     // cut off: still a journal line
    EXPECT_TRUE(ParseJournalLine(R"(  { "journal": oops)").isJournalLine); // spaces around the brace
    // Too long for the journal limit: reported as a broken journal, not skipped (no fallback).
    const ParsedJournal tooLong =
        ParseJournalLine(R"({"journal": {"header": ")" + std::string(k_maxJournalLineBytes, 'x') + R"("}})");
    EXPECT_TRUE(tooLong.isJournalLine);
    EXPECT_EQ(tooLong.error, "the line is longer than 256 MB");
}

TEST(JsonCodecTest, BadJournalsAreRejectedNotAsserted)
{
    const std::string head =
        R"({"journal": {"header": {"engine_commit": "", "kicad_commit": "", "board_path": "",
        "load_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "item_id_seed": 1},
        "head_fingerprint": {"hash": "0000000000000001", "text_bytes": 1}, "entries": )";
    const std::string entry =
        R"({"revision": 1, "kind": "UNDO", "intent": "", "undone_to_revision": 1, "ops": [],
        "undo": {"footprints": [], "net_changes": []}, "after": []})";
    EXPECT_EQ(ParseJournalLine(head + "[" + entry + "]}}").error,
              "journal.entries[0].undone_to_revision: an undo must bring back an earlier revision");
    std::string outOfOrder = entry;
    outOfOrder.replace(outOfOrder.find("\"revision\": 1"), 13, "\"revision\": 5");
    EXPECT_EQ(ParseJournalLine(head + "[" + outOfOrder + "]}}").error,
              "journal.entries[0].revision: expected 1 (entries are numbered in order)");
    EXPECT_NE(ParseJournalLine(R"({"journal": {"header": {}}})").error, "");
}

} // namespace
