// Tests for PlacementRequest (perfboard/kernel/PlacementRequest.hpp) on a hand-made model: parts named by
// refdes or uuid become the job's part indices, every bad name or number comes back as the right error, the
// intent names the job, and the report names the parts; decoupling pairs (D1-T10) come from the board as
// opened unless the caller gives its own, named "<part>.<number>"; gaps between parts (D1c-T5) reach the job,
// bad ones are refused, and the report tells the parts that only miss a gap.

#include "perfboard/kernel/PlacementRequest.hpp"

#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::Nm;
using namespace perfboard;
using namespace perfboard::kernel;

model::Point Mm(const double x, const double y)
{
    return {Nm(static_cast<std::int64_t>(x * 1e6)), Nm(static_cast<std::int64_t>(y * 1e6))};
}

// R1, two parts named R2, and a locked U1 on a 30 x 20 mm board, each with one pad on net N.
model::Board Model()
{
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(30, 20)});
    const auto add = [&builder](const std::string& id, const std::string& refdes, const double x,
                                const bool isLocked) {
        const model::PartIndex part = builder.AddPart({id,
                                                       refdes,
                                                       {Mm(x, 10), 0.0, 1.0, 1.0},
                                                       false,
                                                       isLocked,
                                                       model::Box{Mm(-1, -1), Mm(1, 1)},
                                                       false,
                                                       Nm(0)});
        builder.AddPad({part, {Nm(0), Nm(0)}, model::NetIndex{0}, std::nullopt});
    };
    add("id-1", "R1", 5, false);
    add("id-2", "R2", 10, false);
    add("id-3", "R2", 15, false);
    add("id-4", "U1", 20, true);
    return builder.Build();
}

// U1 (pin 1 VDD on +3V3, pin 2 GND, pin "3.1" on SIG: a pad number with a dot, and a 2nd pad "1" on +3V3 at
// x 11, a tab) on a 40 x 20 mm board, C1 (100nF) with its +3V3 pad at x 12.5 and C2 (100nF) at x 24.5, both
// on +3V3 and GND.
model::Board DecouplingModel()
{
    model::BoardBuilder builder({"+3V3", "GND", "SIG"});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(40, 20)});
    const auto add = [&builder](const std::string& refdes, const std::string& value, const double x,
                                const std::vector<std::pair<std::string, std::uint32_t>>& pins) {
        model::PartInput part;
        part.id = "id-" + refdes;
        part.refdes = refdes;
        part.value = value;
        part.pose = {Mm(x, 10), 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-1, -1), Mm(1, 1)};
        const model::PartIndex index = builder.AddPart(part);
        double offset = -0.5;
        for (const auto& [number, net] : pins) {
            model::PadInput pad{index, Mm(offset, 0), model::NetIndex{net}, std::nullopt};
            pad.number = number;
            static_cast<void>(builder.AddPad(pad));
            offset += 0.5;
        }
    };
    add("U1", "MCU", 10, {{"1", 0}, {"2", 1}, {"3.1", 2}, {"1", 0}});
    add("C1", "100nF", 13, {{"1", 0}, {"2", 1}});
    add("C2", "100nF", 25, {{"1", 0}, {"2", 1}});
    return builder.Build();
}

model::PadIndex Pad(const model::Board& board, const std::string& refdes, const std::size_t k)
{
    return model::PadIndex{
        board.GetFirstPad(model::PartIndex{board.FindPartsByRefdes(refdes).front()}).value +
        static_cast<std::uint32_t>(k)};
}

ItemRef Refdes(const std::string& refdes)
{
    return {ItemRef::Kind::k_Refdes, refdes};
}

std::string CodeOf(const std::variant<solvers::PlacementJob, ErrorInfo>& resolved)
{
    const auto* error = std::get_if<ErrorInfo>(&resolved);
    return error != nullptr ? error->code : "";
}

TEST(PlacementRequestTest, NamesBecomeThePartsOfTheJob)
{
    const model::Board board = Model();
    PlacementRequest request;
    request.seed = 4;
    request.movesPerSeed = 1000;
    request.movable = {Refdes("R1"), {ItemRef::Kind::k_Uuid, "id-3"}};
    request.edgeRules = {{Refdes("R1"), model::BoardEdge::k_Top, 0.5, Nm(250), Ddeg(900)}};
    const auto resolved = ResolveJob(board, request, nullptr);
    ASSERT_EQ(CodeOf(resolved), "");
    const auto& job = std::get<solvers::PlacementJob>(resolved);
    EXPECT_EQ(job.seed, 4U);
    EXPECT_EQ(job.seeds, k_defaultSeeds); // 0 asks for the default
    EXPECT_EQ(job.moves, 1000);
    ASSERT_EQ(job.movable.size(), 2U);
    EXPECT_EQ(job.movable[1], model::PartIndex{2});
    ASSERT_EQ(job.edgeRules.size(), 1U);
    EXPECT_EQ(job.edgeRules[0].part, model::PartIndex{0});
    EXPECT_EQ(job.edgeRules[0].overhangNm, Nm(250));
    EXPECT_EQ(job.edgeRules[0].angle, Ddeg(900));
    EXPECT_EQ(JobIntent(request, job, 1000),
              "optimize placement (placement search: seed 4, 8 seeds, 1000 moves each)");
    request.intent = "finish it";
    EXPECT_EQ(JobIntent(request, job, 1000),
              "finish it (placement search: seed 4, 8 seeds, 1000 moves each)");
    request.weights = {{"wirelength", 2.0}, {"edge", 0.5}, {"region", 3.0}, {"decap_distance", 3.0}};
    const auto weighed = ResolveJob(board, request, nullptr);
    ASSERT_EQ(CodeOf(weighed), "");
    const model::ScoreWeights& weights = std::get<solvers::PlacementJob>(weighed).weights;
    EXPECT_EQ(weights.perHpwlMm, 2.0);
    EXPECT_EQ(weights.perEdgeMm, 5.0); // each term's default times its weight
    EXPECT_EQ(weights.perEdgeViolation, 50.0);
    EXPECT_EQ(weights.perAreaViolation, 300.0);
    EXPECT_EQ(weights.perKeepoutViolation, 300.0);
    EXPECT_EQ(weights.perPairMm, 6.0);
    EXPECT_EQ(weights.perOverlapMm2, 10.0); // not given: the default
    EXPECT_EQ(
        JobIntent(request, job, 1000),
        "finish it (placement search: seed 4, 8 seeds, 1000 moves each; weights: decap_distance 3, edge 0.5, "
        "region 3, wirelength 2)");
}

TEST(PlacementRequestTest, BadNamesAndNumbersComeBackAsErrors)
{
    const model::Board board = Model();
    const auto codeFor = [&board](const PlacementRequest& request) {
        return CodeOf(ResolveJob(board, request, nullptr));
    };
    PlacementRequest unknown;
    unknown.fixed = {Refdes("C9")};
    EXPECT_EQ(codeFor(unknown), error_code::k_unknownRef);
    PlacementRequest twice;
    twice.movable = {Refdes("R2")};
    EXPECT_EQ(codeFor(twice), error_code::k_ambiguousRef);
    PlacementRequest net;
    net.edgeRules = {{{ItemRef::Kind::k_Net, "N"}, model::BoardEdge::k_Top, {}, Nm(0), {}}};
    EXPECT_EQ(codeFor(net), error_code::k_refKindNotAllowed);
    PlacementRequest threads;
    threads.threads = k_maxJobThreads + 1;
    EXPECT_EQ(codeFor(threads), error_code::k_invalidJob);
    threads.threads = -1;
    EXPECT_EQ(codeFor(threads), error_code::k_invalidJob);
    PlacementRequest turned;
    turned.edgeRules = {{Refdes("R1"), model::BoardEdge::k_Top, {}, Nm(0), Ddeg(k_maxRotationDdeg + 1)}};
    EXPECT_EQ(codeFor(turned), error_code::k_invalidJob);
    PlacementRequest locked; // solvers::CheckJob's refusal, with its words
    locked.edgeRules = {{Refdes("U1"), model::BoardEdge::k_Top, {}, Nm(0), {}}};
    const auto refused = ResolveJob(board, locked, nullptr);
    ASSERT_EQ(CodeOf(refused), error_code::k_invalidJob);
    EXPECT_NE(std::get<ErrorInfo>(refused).message.find("U1 has an edge rule but can't move (locked)"),
              std::string::npos);
    PlacementRequest noSide;
    noSide.edgeRules = {{Refdes("R1"), std::nullopt, {}, Nm(0), {}}};
    EXPECT_EQ(codeFor(noSide), error_code::k_invalidJob);
    PlacementRequest decap;
    decap.weights = {{"loop_area", 1.0}}; // M5
    EXPECT_EQ(codeFor(decap), error_code::k_unknownScoreTerm);
    PlacementRequest negative;
    negative.weights = {{"overlap", -1.0}};
    EXPECT_EQ(codeFor(negative), error_code::k_invalidJob);
    PlacementRequest crowded;
    crowded.movable.assign(k_maxOps + 1, Refdes("R1"));
    EXPECT_EQ(codeFor(crowded), error_code::k_invalidJob);
    crowded.movable.clear();
    crowded.edgeRules.assign(k_maxOps + 1, {Refdes("R1"), model::BoardEdge::k_Top, {}, Nm(0), {}});
    EXPECT_EQ(codeFor(crowded), error_code::k_invalidJob);
    PlacementRequest wordy;
    wordy.intent = std::string(k_maxTextBytes - k_jobIntentBytes + 1, 'x');
    EXPECT_EQ(codeFor(wordy), error_code::k_textTooLong);
}

TEST(PlacementRequestTest, TheReportAndTheRefusalNameTheParts)
{
    const model::Board board = Model();
    solvers::PlacementJob job;
    job.seeds = 2;
    job.moves = 100;
    job.padPairs = {{model::PadIndex{0}, model::PadIndex{1}},
                    {model::PadIndex{2}, model::PadIndex{3}}}; // one decoupling pair
    const solvers::PlacementSearch search(board, job);
    solvers::SearchResult result;
    result.seeds.resize(2);
    result.seeds[1].placement = solvers::AsPlaced(board);
    result.seeds[1].cost = 7.0;
    result.seeds[1].terms.hpwlNm = 42;
    result.seeds[1].legal.illegalParts = {model::PartIndex{0}, model::PartIndex{2}};
    result.seeds[1].legal.illegalFixedParts = {model::PartIndex{3}};
    result.winner = 1;
    const PlacementReport report = MakePlacementReport(board, job, search.GetFixedConst(), result);
    EXPECT_EQ(report.parts, 4);
    EXPECT_EQ(report.movable, 3);
    EXPECT_EQ(report.movesPerSeed, 100);
    EXPECT_EQ(report.costAfter, 7.0);
    EXPECT_EQ(report.after.hpwlNm, 42);
    EXPECT_EQ(report.decouplingPairCount, 1);
    ASSERT_EQ(report.illegalParts.size(), 2U);
    EXPECT_EQ(report.illegalParts[0], "R1");
    EXPECT_EQ(report.illegalParts[1], board.GetDesignConst().partNames[2]); // the second R2's unique name
    EXPECT_EQ(report.illegalFixedParts, std::vector<std::string>{"U1"});
    ASSERT_EQ(report.fixed.size(), 1U);
    EXPECT_EQ(report.fixed[0], (FixedPartInfo{"U1", "locked"}));
    const ErrorInfo error = NotLegalError(board, job, result, report);
    EXPECT_EQ(error.code, error_code::k_placementNotLegal);
    ASSERT_EQ(error.involved.size(), 2U);
    EXPECT_EQ(error.involved[0], Refdes("R1"));
    EXPECT_EQ(error.involved[1], (ItemRef{ItemRef::Kind::k_Uuid, "id-3"})); // R2 twice: by uuid
    EXPECT_EQ(error.message.find("gap"), std::string::npos); // a job without gaps doesn't name them
    EXPECT_TRUE(report.gapOnlyParts.empty());
}

// L1-P2: C1 under the header J1 (a connector the job keeps), as on tests/boards/courtyard-on-purpose, and R1
// apart, on a 30 x 20 mm board.
model::Board PackedModel()
{
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(30, 20)});
    const auto add = [&builder](const std::string& refdes, const double x, const double halfWidth) {
        model::PartInput part;
        part.id = "id-" + refdes;
        part.refdes = refdes;
        part.pose = {Mm(x, 10), 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-halfWidth, -1), Mm(halfWidth, 1)};
        const model::PartIndex index = builder.AddPart(part);
        builder.AddPad({index, {Nm(0), Nm(0)}, model::NetIndex{0}, std::nullopt});
    };
    add("C1", 10, 0.5);
    add("J1", 10, 3);
    add("R1", 20, 1);
    return builder.Build();
}

TEST(PlacementRequestTest, TheReportNamesEachPartsRuleAndTheRefusalSaysTheBoardAsGivenBreaksIt)
{
    const model::Board board = PackedModel();
    solvers::PlacementJob job;
    job.seeds = 1;
    job.moves = 100;
    job.fixed = {model::PartIndex{1}}; // J1 stays, as a connector would
    const solvers::PlacementSearch search(board, job);
    solvers::SearchResult result;
    result.seeds.resize(1);
    result.seeds[0].placement = solvers::AsPlaced(board); // the best leaves C1 where it was
    result.seeds[0].legal.illegalParts = {model::PartIndex{0}};
    result.seeds[0].legal.illegalFixedParts = {model::PartIndex{1}};
    const PlacementReport report = MakePlacementReport(board, job, search.GetFixedConst(), result);
    EXPECT_EQ(report.ruleBreaks,
              (std::vector<PartRuleBreak>{{"C1", solvers::PlacementRule::k_Overlap, {"J1"}, 1, true, false},
                                          {"J1", solvers::PlacementRule::k_Overlap, {"C1"}, 1, true, true}}));
    EXPECT_EQ(report.asGiven.movableBreaking, 1); // C1 of the two movable parts (C1, R1)
    EXPECT_EQ(report.asGiven.tooClose, 1);
    const ErrorInfo error = NotLegalError(board, job, result, report);
    EXPECT_NE(error.message.find("before this job, 1 of the 2 parts it moves already broke one"),
              std::string::npos)
        << error.message;
    EXPECT_EQ(error.hint.find("more moves or seeds"), std::string::npos) << error.hint;
    EXPECT_NE(error.hint.find("keep the board as placed"), std::string::npos) << error.hint;
    // A board that keeps the rules as given: the hint offers more moves or seeds, as before L1-P2.
    PlacementReport legalAsGiven = report;
    legalAsGiven.asGiven = {};
    const ErrorInfo plain = NotLegalError(board, job, result, legalAsGiven);
    EXPECT_EQ(plain.message.find("before this job"), std::string::npos) << plain.message;
    EXPECT_NE(plain.hint.find("more moves or seeds"), std::string::npos) << plain.hint;
}

TEST(PlacementRequestTest, ThePartsRuleNamesAtMostEightOthersAndCountsThemAll)
{
    // Ten parts on one spot: each overlaps the nine others.
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(30, 20)});
    for (int i = 0; i < 10; ++i) {
        model::PartInput part;
        part.id = "id-" + std::to_string(i);
        part.refdes = "R" + std::to_string(i);
        part.pose = {Mm(10, 10), 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-1, -1), Mm(1, 1)};
        builder.AddPad({builder.AddPart(part), {Nm(0), Nm(0)}, model::NetIndex{0}, std::nullopt});
    }
    const model::Board board = builder.Build();
    solvers::PlacementJob job;
    job.seeds = 1;
    job.moves = 100;
    const solvers::PlacementSearch search(board, job);
    solvers::SearchResult result;
    result.seeds.resize(1);
    result.seeds[0].placement = solvers::AsPlaced(board);
    result.seeds[0].legal.illegalParts = {model::PartIndex{0}};
    const PlacementReport report = MakePlacementReport(board, job, search.GetFixedConst(), result);
    ASSERT_EQ(report.ruleBreaks.size(), 1U);
    EXPECT_EQ(report.ruleBreaks[0].others,
              (std::vector<std::string>{"R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8"}));
    EXPECT_EQ(report.ruleBreaks[0].othersTotal, 9);
    EXPECT_EQ(report.asGiven.movableBreaking, 10);
}

TEST(PlacementRequestTest, GapsReachTheJobAndTheIntent)
{
    const model::Board board = Model();
    PlacementRequest request;
    request.gapNm = Nm(1'000'000);
    request.partGaps = {{Refdes("R1"), Nm(2'000'000)}, {{ItemRef::Kind::k_Uuid, "id-3"}, Nm(0)}};
    const auto resolved = ResolveJob(board, request, nullptr);
    ASSERT_EQ(CodeOf(resolved), "");
    const auto& job = std::get<solvers::PlacementJob>(resolved);
    EXPECT_EQ(job.gapNm, Nm(1'000'000));
    EXPECT_EQ(job.partGaps, (std::vector<solvers::PartGap>{{model::PartIndex{0}, Nm(2'000'000)},
                                                           {model::PartIndex{2}, Nm(0)}}));
    EXPECT_EQ(
        JobIntent(request, job, 1000),
        "optimize placement (placement search: seed 1, 8 seeds, 1000 moves each; gap 1000000 nm between "
        "parts; 2 parts' own gaps)");
    request.gapNm = Nm(0);
    request.partGaps.resize(1);
    const auto own = ResolveJob(board, request, nullptr);
    ASSERT_EQ(CodeOf(own), "");
    EXPECT_EQ(JobIntent(request, std::get<solvers::PlacementJob>(own), 1000),
              "optimize placement (placement search: seed 1, 8 seeds, 1000 moves each; 1 part's own gap)");
    request.gapNm = solvers::k_maxGapNm; // the largest gap is taken
    EXPECT_EQ(CodeOf(ResolveJob(board, request, nullptr)), "");
}

TEST(PlacementRequestTest, BadGapsComeBackAsErrors)
{
    const model::Board board = Model();
    const auto resolve = [&board](const PlacementRequest& request) {
        return ResolveJob(board, request, nullptr);
    };
    for (const std::int64_t bad :
         {std::int64_t{-1}, solvers::k_maxGapNm.GetValue() + 1, std::numeric_limits<std::int64_t>::min()}) {
        SCOPED_TRACE(bad);
        PlacementRequest every;
        every.gapNm = Nm(bad);
        const auto refused = resolve(every);
        ASSERT_EQ(CodeOf(refused), error_code::k_invalidJob);
        EXPECT_NE(std::get<ErrorInfo>(refused).message.find("the gap between parts is"), std::string::npos);
        PlacementRequest one;
        one.partGaps = {{Refdes("R1"), Nm(bad)}};
        const auto ownRefused = resolve(one);
        ASSERT_EQ(CodeOf(ownRefused), error_code::k_invalidJob);
        EXPECT_NE(std::get<ErrorInfo>(ownRefused).message.find("R1's gap is"), std::string::npos);
    }
    PlacementRequest twice;
    twice.partGaps = {{Refdes("R1"), Nm(1)}, {{ItemRef::Kind::k_Uuid, "id-1"}, Nm(2)}};
    const auto doubled = resolve(twice);
    ASSERT_EQ(CodeOf(doubled), error_code::k_invalidJob);
    EXPECT_NE(std::get<ErrorInfo>(doubled).message.find("R1 has more than one gap of its own"),
              std::string::npos);
    PlacementRequest unknown;
    unknown.partGaps = {{Refdes("C9"), Nm(1)}};
    EXPECT_EQ(CodeOf(resolve(unknown)), error_code::k_unknownRef);
    PlacementRequest ambiguous;
    ambiguous.partGaps = {{Refdes("R2"), Nm(1)}};
    EXPECT_EQ(CodeOf(resolve(ambiguous)), error_code::k_ambiguousRef);
    PlacementRequest crowded;
    crowded.partGaps.assign(k_maxOps + 1, {Refdes("R1"), Nm(1)});
    const auto many = resolve(crowded);
    ASSERT_EQ(CodeOf(many), error_code::k_invalidJob);
    EXPECT_NE(std::get<ErrorInfo>(many).message.find("part_gaps"), std::string::npos);
}

TEST(PlacementRequestTest, TheReportTellsThePartsThatOnlyMissTheGap)
{
    // Model(): 2 x 2 mm courtyards 3 mm apart in a row (R1, R2, R2, the locked U1). With a 4 mm gap each
    // meets its neighbours through it; R1 put on the first R2 overlaps it for real.
    const model::Board board = Model();
    solvers::PlacementJob job;
    job.seeds = 1;
    job.moves = 100;
    job.gapNm = Nm(4'000'000);
    const solvers::PlacementSearch search(board, job);
    solvers::SearchResult result;
    result.seeds.resize(1);
    result.seeds[0].placement = solvers::AsPlaced(board);
    result.seeds[0].placement.poses[0].anchor = Mm(10.5, 10);
    result.seeds[0].legal.illegalParts = {model::PartIndex{2}, model::PartIndex{0}, model::PartIndex{1}};
    result.seeds[0].legal.illegalFixedParts = {model::PartIndex{3}};
    const PlacementReport report = MakePlacementReport(board, job, search.GetFixedConst(), result);
    EXPECT_EQ(report.gapOnlyParts, (std::vector<std::string>{board.GetDesignConst().partNames[2], "U1"}));
    const ErrorInfo error = NotLegalError(board, job, result, report);
    EXPECT_NE(error.message.find("(overlap, closer than the job's gap, off the board"), std::string::npos)
        << error.message;
    EXPECT_NE(error.hint.find("a smaller gap"), std::string::npos) << error.hint;
    solvers::PlacementJob ownOnly = job; // a part's own gap is a gap too
    ownOnly.gapNm = Nm(0);
    ownOnly.partGaps = {{model::PartIndex{3}, Nm(8'000'000)}};
    EXPECT_EQ(MakePlacementReport(board, ownOnly, search.GetFixedConst(), result).gapOnlyParts,
              (std::vector<std::string>{board.GetDesignConst().partNames[2], "U1"}));
    solvers::PlacementJob zeros = ownOnly; // own gaps of 0 keep no room: the refusal doesn't name a gap
    zeros.partGaps = {{model::PartIndex{3}, Nm(0)}};
    EXPECT_EQ(
        NotLegalError(board, zeros, result, MakePlacementReport(board, zeros, search.GetFixedConst(), result))
            .message.find("gap"),
        std::string::npos);
}

TEST(PlacementRequestTest, PartsOnlyCloserThanTheGapComeInPartOrderAndAMissedEdgeRuleCounts)
{
    // As placed, every neighbour meets through a 4 mm gap. R1 (part 0) is fixed by the job, after the moved
    // parts in the legaliser's lists; the second R2 (part 2) also misses its edge rule (the top side, 9 mm
    // away), so it breaks more than the gap.
    const model::Board board = Model();
    solvers::PlacementJob job;
    job.seeds = 1;
    job.moves = 100;
    job.gapNm = Nm(4'000'000);
    job.fixed = {model::PartIndex{0}};
    job.edgeRules = {{model::PartIndex{2}, model::BoardEdge::k_Top, std::nullopt, Nm(0), std::nullopt}};
    const solvers::PlacementSearch search(board, job);
    solvers::SearchResult result;
    result.seeds.resize(1);
    result.seeds[0].placement = solvers::AsPlaced(board);
    result.seeds[0].legal.illegalParts = {model::PartIndex{1}, model::PartIndex{2}};
    result.seeds[0].legal.illegalFixedParts = {model::PartIndex{0}, model::PartIndex{3}};
    const model::Design& design = board.GetDesignConst();
    EXPECT_EQ(MakePlacementReport(board, job, search.GetFixedConst(), result).gapOnlyParts,
              (std::vector<std::string>{"R1", design.partNames[1], "U1"}));
}

TEST(PlacementRequestTest, DecouplingPairsAreDetectedOrGivenByPadName)
{
    const model::Board board = DecouplingModel();
    const model::PadIndex tab = Pad(board, "U1", 3);        // U1's 2nd pad "1"
    const model::PadPair c1Power{Pad(board, "C1", 0), tab}; // the "1" nearest C1's +3V3 pad
    const model::PadPair c1Ground{Pad(board, "C1", 1), Pad(board, "U1", 1)};
    // As opened, C2 is 13.5 mm from the tab: a guess, left out. Unplaced, the spread has two +3V3 pins to
    // choose from: every pair a guess.
    EXPECT_EQ(DetectedPadPairs(board, &board), (std::vector<model::PadPair>{c1Power, c1Ground}));
    EXPECT_TRUE(DetectedPadPairs(board, nullptr).empty());
    const auto detected = ResolveJob(board, PlacementRequest{}, &board);
    ASSERT_EQ(CodeOf(detected), "");
    EXPECT_EQ(std::get<solvers::PlacementJob>(detected).padPairs.size(), 2U);

    PlacementRequest given;
    given.decouplingPairs = {{"C1.1", "U1.1", "C1.2", "U1.2"}}; // as the view names the detected pair
    const auto same = ResolveJob(board, given, &board);
    ASSERT_EQ(CodeOf(same), "");
    EXPECT_EQ(std::get<solvers::PlacementJob>(same).padPairs, DetectedPadPairs(board, &board)); // the tab
    given.decouplingPairs = {{"C2.1", "U1.1", "C2.2", "U1.2"}};
    const auto resolved = ResolveJob(board, given, &board);
    ASSERT_EQ(CodeOf(resolved), "");
    EXPECT_EQ(std::get<solvers::PlacementJob>(resolved).padPairs,
              (std::vector<model::PadPair>{{Pad(board, "C2", 0), tab},
                                           {Pad(board, "C2", 1), Pad(board, "U1", 1)}})); // C2's, not C1's
    EXPECT_EQ(
        JobIntent(given, std::get<solvers::PlacementJob>(resolved), 10),
        "optimize placement (placement search: seed 1, 8 seeds, 10 moves each; 1 decoupling pair given)");
    given.decouplingPairs = {{"C2.1", "U1.3.1", "C2.2", "U1.2"}}; // a pad number with a dot
    const auto dotted = ResolveJob(board, given, nullptr);
    ASSERT_EQ(CodeOf(dotted), "");
    EXPECT_EQ(std::get<solvers::PlacementJob>(dotted).padPairs[0].b, Pad(board, "U1", 2));
}

TEST(PlacementRequestTest, BadDecouplingPairsComeBackAsErrors)
{
    const model::Board board = DecouplingModel();
    const auto refusalFor = [&board](const DecouplingPairRequest& pair) {
        PlacementRequest request;
        request.decouplingPairs = {pair};
        const auto resolved = ResolveJob(board, request, &board);
        const auto* error = std::get_if<ErrorInfo>(&resolved);
        return error != nullptr ? *error : ErrorInfo{};
    };
    const auto codeFor = [&refusalFor](const DecouplingPairRequest& pair) { return refusalFor(pair).code; };
    EXPECT_EQ(codeFor({"C2.9", "U1.1", "C2.2", "U1.2"}), error_code::k_unknownRef); // no pad 9
    EXPECT_EQ(codeFor({"C2", "U1.1", "C2.2", "U1.2"}), error_code::k_unknownRef);   // no pad number
    EXPECT_EQ(codeFor({"C9.1", "U1.1", "C2.2", "U1.2"}), error_code::k_unknownRef); // no part C9
    EXPECT_EQ(codeFor({"", "", "", ""}), error_code::k_unknownRef);
    EXPECT_EQ(codeFor({"U1.1", "C2.1", "U1.2", "C2.2"}), error_code::k_ambiguousRef); // "U1.1": 2 pads
    EXPECT_EQ(codeFor({"C2.1", "U1.1", "C1.2", "U1.2"}), error_code::k_invalidJob);   // two capacitors
    EXPECT_EQ(codeFor({"C2.1", "U1.1", "C2.2", "C1.2"}), error_code::k_invalidJob); // ground on another part
    EXPECT_EQ(codeFor({"C2.1", "C2.2", "C2.2", "C2.1"}), error_code::k_invalidJob); // the IC is the capacitor
    EXPECT_EQ(codeFor({"C2.1", "U1.1", "C2.1", "U1.2"}), error_code::k_invalidJob); // one pad twice
    const std::string unknown = "C2." + std::string(400, '9');
    const ErrorInfo shortened = refusalFor({unknown, "U1.1", "C2.2", "U1.2"});
    EXPECT_EQ(shortened.code, error_code::k_unknownRef);
    EXPECT_LT(shortened.message.size(), unknown.size()); // the name is cut short in the message
    EXPECT_EQ(codeFor({std::string(k_maxPadNameBytes + 1, 'C'), "U1.1", "C2.2", "U1.2"}),
              error_code::k_textTooLong);
    PlacementRequest many;
    many.decouplingPairs.assign(k_maxDecouplingPairs + 1, {"C2.1", "U1.1", "C2.2", "U1.2"});
    EXPECT_EQ(CodeOf(ResolveJob(board, many, nullptr)), error_code::k_invalidJob);
}

} // namespace
