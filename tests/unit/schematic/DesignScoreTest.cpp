// The KiCad-free runner of the readability score (M8b2-T3, T2.6 rule 10): the long test that judges T6a-1 and
// T6a-2 with no worker and no KiCad. For each design folder it reads transactions.jsonl, plans every
// transaction with the planner and draws it, fills the score's form from the layout (MakeScoredSheet), counts
// each sheet with Q98's list of signal nets (from the folder's nets.tsv: the pins of every net with 2 or more
// pins in the engineer's project) and judges the design against T2.2's tables, held here as constants.
//
// The beacon-like design (tests/schematics/beacon-like/, in the repo) always runs. The other reference
// designs run when PERFBOARD_SCH_DESIGNS names a folder of design folders (scripts/sch-readability.sh layout
// writes them under build/ from KiCad's demos; nothing is copied into the repo); without it they are skipped,
// and the test says so. PERFBOARD_SCH_SCORE_OUT, when set, names a new file for one JSON line a sheet and one
// a design.
//
// In T3 it drew with part 1's plain method and gave the spike's S2 counts. From M8b2-T6a-1 on it draws the
// tidy sheet: the transactions step by step (since M8b2-T7 the readable drawing's own step-by-step method,
// whose score each design's "step_by_step" line shows, not judged), then one LayoutSheets of every
// page (T2.6 rule 10), whose layout is scored. Each page laid out must hold CheckLayout and the layout's own
// H1 (0 pairs), and R4 must pass its limit on the three review designs (T2.9's "Done when"). R4's groups are
// T4's (FindSheetRoles on the design after the last transaction, B560). Since M8b2-T6a-2 the pages are wired:
// no net may be put back, no two rooms the router is given may share a point (B577), and all five numbers
// must pass on the three review designs but for the named misses (T2.9b's "Done when"); each page's line
// says what the wiring did ("wiring").

#include "DesignScoreInputs.hpp"
#include "DesignScoreJudge.hpp"
#include "DesignScoreLines.hpp"
#include "DesignScoreSupport.hpp"
#include "LayoutJoins.hpp"
#include "PictureBlockSupport.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/ReadabilityReport.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/ScoredSheetFromLayout.hpp"
#include "perfboard/schematic/TidyLayout.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
namespace fs = std::filesystem;
using test_support::CheckLayoutJoins;
using test_support::DesignLine;
using test_support::DesignScore;
using test_support::DrawDesign;
using test_support::Drawn;
using test_support::EngineersOwn;
using test_support::ExpectDoneWhen;
using test_support::FitsA3;
using test_support::GroupMisses;
using test_support::k_knownMissPages;
using test_support::k_reviewDesigns;
using test_support::k_secondHalfDesigns;
using test_support::KnownMiss;
using test_support::PictureOfLayout;
using test_support::SignalNetPins;
using test_support::WritePictures;

// Every page of the design laid out anew by LayoutSheets, the root page among them.
void LayOutEverySheet(DesignScore& score)
{
    std::vector<std::string> pages{""};
    for (const Sheet& sheet : score.drawn.design.sheets) {
        pages.push_back(sheet.name);
    }
    const auto start = std::chrono::steady_clock::now();
    DrawResult tidy = LayoutSheets(score.drawn.layout, score.drawn.design, score.drawn.texts, pages);
    score.layoutMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    score.layoutRefusal = tidy.refusal;
    score.notes = tidy.sheetNotes;
    if (tidy.refusal) {
        return;
    }
    score.drawn.layout = std::move(tidy.layoutAfter);
    score.problems = CheckLayout(score.drawn.layout, score.drawn.design, score.drawn.texts, pages);
    for (const std::string& page : pages) {
        score.overlaps[page] = CountOverlaps(score.drawn.layout, score.drawn.design, score.drawn.texts, page);
        for (std::string& problem :
             CheckLayoutJoins(score.drawn.layout, score.drawn.design, score.drawn.texts, page)) {
            score.joinProblems.push_back(std::move(problem));
        }
    }
}

void Write(const std::string& text)
{
    const char* out = std::getenv("PERFBOARD_SCH_SCORE_OUT"); // NOLINT(concurrency-mt-unsafe): one thread
    if (out != nullptr) {
        std::ofstream(out, std::ios::app) << text << "\n";
    }
}

// M8b2-T7: the drawing the transactions built step by step, before the tidy layout: its R1 to R5 (shown, not
// judged: T2.11 sets no bar for it) as one JSON line, with the transactions the step drawing refused.
void WriteStepByStepLine(const std::string& name, const Drawn& drawn, const SignalNetRule& rule)
{
    ReadabilityCounts counts;
    bool isFirst = true;
    for (const Sheet& sheet : drawn.design.sheets) {
        const ScoredSheet scored = MakeScoredSheet(drawn.layout, drawn.design, drawn.texts, sheet.name);
        if (scored.parts.empty()) {
            continue;
        }
        const SheetRoles roles = FindSheetRoles(drawn.design, sheet.name);
        const ScoredGroups groups = ToScoredGroups(roles);
        const ReadabilityResult result = CountReadability(scored, drawn.design, rule, &groups);
        counts = isFirst ? result.counts : AddCounts(counts, result.counts);
        isFirst = false;
    }
    const auto own = EngineersOwn().find(name);
    const std::array<Verdict, k_scoreCount> verdicts =
        JudgeBar(counts, own == EngineersOwn().end() ? std::nullopt : std::optional(own->second));
    std::string shown;
    for (std::size_t index = 0; index < k_scoreCount; ++index) {
        shown +=
            std::format(R"({}"R{}":"{}")", index == 0 ? "" : ",", index + 1, ToString(verdicts.at(index)));
    }
    Write(std::format(
        R"({{"step_by_step_design":"{}","step_by_step":{{"refused_by_drawing":{},"labels":{},"signal_nets":{},)"
        R"("crossings":{},"piece_wire_units":{},"half_perimeter_units":{},"signal_pins":{},)"
        R"("wired_signal_pins":{},"small_with_group":{},"small_in_group":{},"verdicts":{{{}}}}}}})",
        name, drawn.stepRefused, counts.labels, counts.signalNets, counts.crossings, counts.pieceWire,
        counts.halfPerimeter, counts.signalPins, counts.wiredSignalPins, counts.smallWithGroup,
        counts.smallInGroup, shown));
}

DesignScore ScoreDesign(const std::string& name, const fs::path& folder)
{
    DesignScore score;
    score.drawn = DrawDesign(folder / "transactions.jsonl");
    const SignalNetRule rule{SignalNetPins(folder / "nets.tsv")};
    WriteStepByStepLine(name, score.drawn, rule);
    LayOutEverySheet(score);
    bool isFirst = true;
    for (const Sheet& sheet : score.drawn.design.sheets) {
        const ScoredSheet scored =
            MakeScoredSheet(score.drawn.layout, score.drawn.design, score.drawn.texts, sheet.name);
        if (scored.parts.empty()) {
            continue;
        }
        SheetRoles roles = FindSheetRoles(score.drawn.design, sheet.name);
        if (!score.layoutRefusal) {
            WritePictures(name, sheet.name,
                          PictureOfLayout(scored, score.drawn.layout, score.drawn.design, score.drawn.texts,
                                          sheet.name),
                          roles, PageOfSheet(score.drawn.layout, sheet.name));
        }
        for (const std::string& miss : GroupMisses(scored, roles)) {
            score.groupMisses.push_back(sheet.name + ": " + miss);
        }
        const ScoredGroups groups = ToScoredGroups(roles);
        const ReadabilityResult result = CountReadability(scored, score.drawn.design, rule, &groups);
        EXPECT_EQ(result.shown.mixedNetPieces, 0) << name << "/" << sheet.name;
        score.roles.emplace(sheet.name, std::move(roles));
        score.counts = isFirst ? result.counts : AddCounts(score.counts, result.counts);
        isFirst = false;
        score.sheets.emplace(sheet.name, result);
    }
    const auto own = EngineersOwn().find(name);
    score.verdicts =
        score.drawn.refused > 0 || score.layoutRefusal
            ? RefusedVerdicts()
            : JudgeBar(score.counts, own == EngineersOwn().end() ? std::nullopt : std::optional(own->second));
    return score;
}

// The reference designs in PERFBOARD_SCH_DESIGNS's folder, by name (none when it is not set).
std::vector<std::pair<std::string, fs::path>> ReferenceDesigns()
{
    std::vector<std::pair<std::string, fs::path>> designs;
    const char* folder = std::getenv("PERFBOARD_SCH_DESIGNS"); // NOLINT(concurrency-mt-unsafe): one thread
    if (folder == nullptr) {
        return designs;
    }
    for (const auto& entry : fs::directory_iterator(folder)) {
        // The folder's own beacon-like copy is the repo's design, which runs already.
        if (entry.is_directory() && fs::exists(entry.path() / "transactions.jsonl") &&
            entry.path().filename() != "beacon-like") {
            designs.emplace_back(entry.path().filename().string(), entry.path());
        }
    }
    std::ranges::sort(designs);
    return designs;
}

// When PERFBOARD_SCH_DESIGNS is set, every design a check names must be in its folder, with its
// transactions.jsonl: a design that went missing would drop out of the checks unseen.
void ExpectEveryNamedDesignFound(const std::vector<std::pair<std::string, fs::path>>& found)
{
    const auto isFound = [&found](const std::string_view name) {
        return name == "beacon-like" ||
               std::ranges::any_of(found, [name](const auto& one) { return one.first == name; });
    };
    const auto expectFound = [&isFound](const auto& names) {
        for (const std::string_view name : names) {
            EXPECT_TRUE(isFound(name)) << name << " is not in PERFBOARD_SCH_DESIGNS's folder";
        }
    };
    expectFound(k_reviewDesigns);
    expectFound(k_knownMissPages | std::views::transform(&KnownMiss::name));
    expectFound(k_secondHalfDesigns);
}

TEST(DesignScoreTest, ScoresEveryReferenceDesignAsDrawn)
{
    std::vector<std::pair<std::string, fs::path>> designs{{"beacon-like", PERFBOARD_BEACON_LIKE_DIR}};
    std::vector<DesignVerdicts> secondHalf;
    if (std::getenv("PERFBOARD_SCH_DESIGNS") == nullptr) { // NOLINT(concurrency-mt-unsafe): one thread
        std::cout << "PERFBOARD_SCH_DESIGNS is not set: only the beacon-like design runs\n";
    }
    const std::vector<std::pair<std::string, fs::path>> found = ReferenceDesigns();
    if (std::getenv("PERFBOARD_SCH_DESIGNS") != nullptr) { // NOLINT(concurrency-mt-unsafe): one thread
        ExpectEveryNamedDesignFound(found);
    }
    designs.insert(designs.end(), found.begin(), found.end());
    for (const auto& [name, path] : designs) {
        const DesignScore score = ScoreDesign(name, path);
        for (const auto& [sheet, result] : score.sheets) {
            Write(
                ReadabilityJson(std::format("{}/{}", name, sheet), result, &score.roles.at(sheet), nullptr));
        }
        Write(DesignLine(name, score));
        std::vector<double> times = score.drawn.stepMs;
        std::ranges::sort(times);
        std::cout << std::format(
            "{}: the step-by-step drawing refused {} of its transactions; each transaction "
            "drawn in {:.1f} ms at most; the whole layout at once in {:.1f} ms (this "
            "machine, shown)\n",
            name, score.drawn.stepRefused, times.empty() ? 0.0 : times.back(), score.layoutMs);
        for (const std::string& refusal : score.drawn.stepRefusals) {
            std::cout << "  " << refusal << "\n";
        }
        ExpectDoneWhen(name, score);
        EXPECT_EQ(score.drawn.stepRefused, test_support::KnownStepRefusals(name)) << name << " (B922)";
        if (std::ranges::find(k_secondHalfDesigns, name) != k_secondHalfDesigns.end()) {
            secondHalf.push_back(
                {name, score.drawn.refused > 0 || score.layoutRefusal.has_value(), score.verdicts});
        }
    }
    if (secondHalf.size() == k_secondHalfDesigns.size()) {
        const SecondHalfVerdict verdict = JudgeSecondHalf(secondHalf);
        std::string notJudged;
        for (const std::string& pair : verdict.notJudged) {
            notJudged += std::format("{}\"{}\"", notJudged.empty() ? "" : ",", pair);
        }
        Write(std::format(R"({{"second_half":{{"pairs":{},"judged":{},"passes":{},"share_met":{},)"
                          R"("judged_count_met":{},"passed":{},"not_judged":[{}]}}}})",
                          verdict.pairs, verdict.judged, verdict.passes, verdict.isShareMet,
                          verdict.isJudgedCountMet, verdict.IsPassed(), notJudged));
    }
}

// T6a-1's named misses, as they are since Q103 a: each lays out (no refusal, no finding of CheckLayout, 0 H1
// pairs: the "Done when"), but on a page bigger than A3, so it does not fit A3; `recovery_usb`'s R4 still
// misses (9 of 43 against the engineer's 20). When one of them fits A3, or its page or R4's verdict changes,
// this test fails: change k_knownMissPages, or take the design out of it once it fits A3.
TEST(DesignScoreTest, KnownMissesLayOutOnlyOnABiggerPage)
{
    std::int32_t found = 0;
    for (const auto& [name, path] : ReferenceDesigns()) {
        const auto* const miss = std::ranges::find(k_knownMissPages, name, &KnownMiss::name);
        if (miss == k_knownMissPages.end()) {
            continue;
        }
        ++found;
        const DesignScore score = ScoreDesign(name, path);
        ASSERT_FALSE(score.layoutRefusal)
            << name << ": " << score.layoutRefusal.value_or(SchErrorInfo{}).message;
        EXPECT_FALSE(FitsA3(score)) << name << " now fits A3: it is no longer a known miss";
        EXPECT_EQ(PageOfSheet(score.drawn.layout, std::string(miss->sheet)), miss->page) << name;
        EXPECT_EQ(score.verdicts.at(3), miss->r4) << name << ": R4 is " << ToString(score.verdicts.at(3));
    }
    if (std::getenv("PERFBOARD_SCH_DESIGNS") == nullptr) { // NOLINT(concurrency-mt-unsafe): one thread
        GTEST_SKIP() << "PERFBOARD_SCH_DESIGNS is not set: the known misses are not in the repo";
    }
    EXPECT_EQ(found, static_cast<std::int32_t>(k_knownMissPages.size()))
        << "a known miss is not in the folder";
}

} // namespace
