// M8b2-T6b's "done when" on whole designs (T2.10 of docs/plan/milestones/M8b2-readable-drawing.md): each
// design's transactions through the worker's runner, then every page laid out by the readable drawing
// (LayoutSheets) and put into KiCad by TransactionRunner::DrawLayout, with both guards and the proof. On
// every design that lays out:
// - the push is accepted: the needed-junction guard is quiet and KiCad's netlist equals the design's (the
//   proof, with the local labels' name rule);
// - each design's transactions accepted and refused as known (a design whose transactions are all refused
//   must not pass on an empty drawing: only Solar-Module, which has no part, is);
// - what KiCad drew is what the layout placed (DrawingCompare): every pin end of every part, 0 off; KiCad's
//   body and pins inside the layout's body box (inside, not equal: the layout's box is A3's, rounded out to
//   the grid); every field found; labels, power symbols, PWR_FLAGs and no-connect flags 0 nm past the
//   layout's boxes; how far fields and titles reach is shown (B583, B590, B883); no item in KiCad's title
//   block (B872);
// - H1 by KiCad's own boxes on every page: 0 pairs (T2.10 rule 4; T2.5 rule 5: a power symbol's body and
//   Value apart, B882); the pairs with its whole box are shown;
// - the readability score of the saved copy, by KiCad's half (ReadPagesReadability), equals the layout's own
//   fill of the same layout (MakeScoredSheet), count for count on every page with parts (T2.6 rule 10);
// - KiCad's ERC of the saved tidy copy finds the errors of the saved plain copy, type by type and no more
//   (exit check 5's rule: the nets are the same); warnings are shown.
// The beacon-like design (in the repo) always runs; the reference designs run in the long test when
// PERFBOARD_SCH_DESIGNS names their folders (scripts/sch-tidy-check.sh). PERFBOARD_SCH_TIDY_REPORT names a
// file for one JSON line a design (the notes' numbers; "accepted": the readable drawing's push was accepted,
// "transactions": the design's own); PERFBOARD_SCH_TIDY_OUT a folder for each design's saved tidy copy (the
// script compares two processes' copies byte for byte).

#include "../../unit/schematic/DesignScoreInputs.hpp"
#include "DrawingSupport.hpp"
#include "TidyDrawingSupport.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/DrawingCompare.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/ProjectFolder.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/SheetReadability.hpp"
#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/ScoredSheetFromLayout.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;

// What one design gave.
struct TidyRun
{
    RunCount transactions;
    std::optional<schematic::SchErrorInfo> layoutRefusal;
    schematic::TransactionReport drawn;
    kicad_sch::DrawingCompare compare;
    // H1 by KiCad's boxes, by page: by T2.5 rule 5, a power symbol's body and Value apart (judged), and its
    // whole box (shown, B882).
    std::map<std::string, std::vector<schematic::OverlapPair>> kicadOverlaps;
    std::map<std::string, std::vector<schematic::OverlapPair>> kicadOverlapsWhole;
    std::vector<std::string> fillDifferences;
    std::int64_t pagesCompared = 0;
    schematic::ErcReport plainErc;
    schematic::ErcReport tidyErc;
    std::size_t parts = 0;
    std::string failure; // a throw: its stage and message (the design's line says it; the test fails)
};

// The design folders to run: the beacon-like design, and the reference designs when `isLong` and
// PERFBOARD_SCH_DESIGNS names their folder (its own beacon-like copy is the repo's).
std::vector<std::pair<std::string, fs::path>> Designs(const bool isLong)
{
    std::vector<std::pair<std::string, fs::path>> designs;
    const char* folder = std::getenv("PERFBOARD_SCH_DESIGNS"); // NOLINT(concurrency-mt-unsafe): one thread
    if (!isLong) {
        designs.emplace_back("beacon-like", BeaconFolder());
        return designs;
    }
    if (folder == nullptr) {
        return designs;
    }
    for (const auto& entry : fs::directory_iterator(folder)) {
        if (entry.is_directory() && fs::exists(entry.path() / "transactions.jsonl") &&
            entry.path().filename() != "beacon-like") {
            designs.emplace_back(entry.path().filename().string(), entry.path());
        }
    }
    std::ranges::sort(designs);
    return designs;
}

// Q98's signal pins of a design folder (its nets.tsv), as the KiCad-free runner takes them.
std::set<schematic::PinRef> SignalPins(const fs::path& folder)
{
    return schematic::test_support::SignalNetPins(folder / "nets.tsv");
}

// The shown numbers both fills must agree on (scripts/sch-readability.py's `ours`: not KiCad's own check of
// split pieces, not the area, which reads sheet symbols' boxes apart).
schematic::ReadabilityShown Comparable(schematic::ReadabilityShown shown)
{
    shown.kicadSplitPieces = 0;
    shown.areaWidthNm = 0;
    shown.areaHeightNm = 0;
    return shown;
}

// Both fills of every page with parts: the saved copy's by KiCad's half, the layout's own.
void CompareFills(kicad_sch::SchematicLoader& saved, const schematic::SchematicLayout& layout,
                  const schematic::Design& design, const schematic::SymbolTexts& texts,
                  const std::set<schematic::PinRef>& signalPins, TidyRun& run)
{
    kicad_sch::ReadabilityOptions options;
    options.signalNetPins = signalPins;
    const std::vector<kicad_sch::PageReadability> kicad = kicad_sch::ReadPagesReadability(saved, options);
    const schematic::SignalNetRule rule{signalPins};
    for (const std::string& page : PagesOf(design)) {
        const schematic::ScoredSheet scored = schematic::MakeScoredSheet(layout, design, texts, page);
        if (scored.parts.empty()) {
            continue;
        }
        ++run.pagesCompared;
        const schematic::SheetRoles roles = schematic::FindSheetRoles(design, page);
        const schematic::ScoredGroups groups = schematic::ToScoredGroups(roles);
        const schematic::ReadabilityResult mine = schematic::CountReadability(scored, design, rule, &groups);
        const auto theirs = std::ranges::find(kicad, page, &kicad_sch::PageReadability::sheet);
        if (theirs == kicad.end()) {
            run.fillDifferences.push_back("page \"" + page + "\": not in the saved copy");
            continue;
        }
        if (theirs->result.counts != mine.counts) {
            run.fillDifferences.push_back(std::format(
                "page \"{}\": counts differ: labels {} / {}, crossings {} / {}, wire {} / {}, half "
                "perimeter {} / {}, in group {} / {}, wired pins {} / {} (KiCad / layout)",
                page, theirs->result.counts.labels, mine.counts.labels, theirs->result.counts.crossings,
                mine.counts.crossings, theirs->result.counts.pieceWire, mine.counts.pieceWire,
                theirs->result.counts.halfPerimeter, mine.counts.halfPerimeter,
                theirs->result.counts.smallInGroup, mine.counts.smallInGroup,
                theirs->result.counts.wiredSignalPins, mine.counts.wiredSignalPins));
        }
        if (Comparable(theirs->result.shown) != Comparable(mine.shown)) {
            run.fillDifferences.push_back(std::format("page \"{}\": a shown number differs", page));
        }
        if (theirs->result.shown.kicadSplitPieces != 0) {
            run.fillDifferences.push_back(std::format("page \"{}\": {} pieces KiCad splits", page,
                                                      theirs->result.shown.kicadSplitPieces));
        }
    }
}

schematic::ErcReport ErcOf(const fs::path& rootSheet)
{
    kicad_sch::SchematicLoader loader(rootSheet);
    return kicad_sch::RunErc(loader);
}

TidyRun DrawTidy(const std::string& name, const fs::path& folder)
{
    TidyRun run;
    const kicad_sch::TemporaryFolder scratch;
    fs::path plainRoot;
    fs::path tidyRoot;
    schematic::SchematicLayout layout;
    schematic::Design design;
    schematic::SymbolTexts texts;
    {
        kicad_sch::SchematicLoader loader(
            kicad_sch::MakeEmptyProject(scratch.GetPathConst() / "project", "perfboard"));
        kicad_sch::TransactionRunner runner(loader);
        run.transactions = RunLines(runner, TransactionLines(folder));
        plainRoot = kicad_sch::SaveSchematicCopy(loader, scratch.GetPathConst() / "plain").rootSheet;
        const schematic::DrawResult laidOut = LayOutEveryPage(runner);
        run.layoutRefusal = laidOut.refusal;
        if (laidOut.refusal) {
            return run;
        }
        try {
            run.drawn = runner.DrawLayout(laidOut);
        } catch (const core::EngineException& error) {
            run.failure = std::string("DrawLayout: ") + error.what();
            return run;
        }
        if (!run.drawn.isAccepted) {
            return run;
        }
        layout = runner.GetLayoutConst();
        design = runner.GetDesignConst();
        texts = runner.GetSymbolTextsConst();
        run.parts = design.parts.size();
        try {
            run.compare = kicad_sch::CompareDrawing(loader.GetSchematic(), layout, design, texts);
        } catch (const core::EngineException& error) {
            run.failure = std::string("CompareDrawing: ") + error.what();
            return run;
        }
        for (const std::string& page : PagesOf(design)) {
            run.kicadOverlaps[page] = kicad_sch::FindKicadOverlaps(loader.GetSchematic(), design, page);
            run.kicadOverlapsWhole[page] = kicad_sch::FindKicadOverlaps(loader.GetSchematic(), design, page,
                                                                        kicad_sch::PowerSymbolBox::k_Whole);
        }
        tidyRoot = kicad_sch::SaveSchematicCopy(loader, scratch.GetPathConst() / "tidy").rootSheet;
        const char* out = std::getenv("PERFBOARD_SCH_TIDY_OUT"); // NOLINT(concurrency-mt-unsafe): one thread
        if (out != nullptr) {
            static_cast<void>(kicad_sch::SaveSchematicCopy(loader, fs::path(out) / name));
        }
    }
    {
        kicad_sch::SchematicLoader saved(tidyRoot);
        CompareFills(saved, layout, design, texts, SignalPins(folder), run);
    }
    run.plainErc = ErcOf(plainRoot);
    run.tidyErc = ErcOf(tidyRoot);
    return run;
}

// Errors by type (warnings apart).
std::map<std::string, std::int64_t> ErrorsByType(const schematic::ErcReport& report)
{
    std::map<std::string, std::int64_t> errors;
    for (const schematic::ErcCount& count : report.counts) {
        if (count.errors > 0) {
            errors[count.type] = count.errors;
        }
    }
    return errors;
}

std::string CountsJson(const schematic::ErcReport& report)
{
    std::string text;
    for (const schematic::ErcCount& count : report.counts) {
        text += std::format(R"({}"{}":[{},{}])", text.empty() ? "" : ",", count.type, count.errors,
                            count.warnings);
    }
    return "{" + text + "}";
}

std::string Quoted(const std::string& text)
{
    return JsonQuote(text);
}

// Each page's pairs: their count and the first three.
std::string OverlapsJson(const std::map<std::string, std::vector<schematic::OverlapPair>>& byPage)
{
    std::string overlaps;
    for (const auto& [page, pairs] : byPage) {
        std::string first;
        for (std::size_t index = 0; index < pairs.size() && index < 3; ++index) {
            first += (first.empty() ? "" : ",") + JsonQuote(pairs[index].first + " / " + pairs[index].second);
        }
        overlaps += std::format(R"({}{}:{{"pairs":{},"first":[{}]}})", overlaps.empty() ? "" : ",",
                                JsonQuote(page), pairs.size(), first);
    }
    return "{" + overlaps + "}";
}

std::string ReportLine(const std::string& name, const TidyRun& run)
{
    std::string boxes;
    for (const auto& [kind, reach] : run.compare.boxes) {
        boxes += std::format(R"({}"{}":{{"compared":{},"reaching_out":{},"worst_nm":{},"worst":{}}})",
                             boxes.empty() ? "" : ",", kind, reach.compared, reach.reachingOut, reach.worstNm,
                             Quoted(reach.worst));
    }
    std::string differences;
    for (const std::string& difference : run.fillDifferences) {
        differences += (differences.empty() ? "" : ",") + Quoted(difference);
    }
    const auto list = [](const std::vector<std::string>& items) {
        std::string text;
        for (const std::string& item : items) {
            text += (text.empty() ? "" : ",") + Quoted(item);
        }
        return text;
    };
    return std::format(
        R"({{"design":{},"failure":{},"transactions":{{"accepted":{},"refused":{}}},"layout_refusal":{},)"
        R"("accepted":{},"refusal":{},"symbols":{},"pins":{},"pins_off":{},"bodies_not_held":{},)"
        R"("boxes":{{{}}},"title_block":[{}],"fields_not_found":[{}],"kicad_overlaps":{},)"
        R"("kicad_overlaps_whole":{},"pages_compared":{},"fill_differences":[{}],"erc_plain":{},"erc_tidy":{}}})",
        Quoted(name), Quoted(run.failure), run.transactions.accepted, run.transactions.refused,
        Quoted(run.layoutRefusal ? run.layoutRefusal->code + ": " + run.layoutRefusal->message
                                 : std::string()),
        run.drawn.isAccepted,
        Quoted(run.drawn.refusal ? run.drawn.refusal->code + ": " + run.drawn.refusal->message
                                 : std::string()),
        run.compare.symbolsCompared, run.compare.pinsCompared, run.compare.pinsOff.size(),
        run.compare.bodiesNotHeld.size(), boxes, list(run.compare.inTitleBlock),
        list(run.compare.fieldsNotFound), OverlapsJson(run.kicadOverlaps),
        OverlapsJson(run.kicadOverlapsWhole), run.pagesCompared, differences, CountsJson(run.plainErc),
        CountsJson(run.tidyErc));
}

void Write(const std::string& line)
{
    const char* out = std::getenv("PERFBOARD_SCH_TIDY_REPORT"); // NOLINT(concurrency-mt-unsafe): one thread
    if (out != nullptr) {
        std::ofstream(out, std::ios::app) << line << "\n";
    }
}

// The boxes that must not reach past the layout's by a single nm (fields and titles are B883's, shown).
void ExpectNoReachOut(const std::string& name, const kicad_sch::DrawingCompare& compare)
{
    for (const char* kind : {"local_label", "global_label", "power_symbol", "pwr_flag", "no_connect"}) {
        const auto reach = compare.boxes.find(kind);
        if (reach != compare.boxes.end()) {
            EXPECT_EQ(reach->second.reachingOut, 0) << name << ": " << kind << " " << reach->second.worst
                                                    << " reaches " << reach->second.worstNm << " nm out";
        }
    }
}

// T2.10's "done when" on one design (see the top).
void ExpectDrawnAsLaidOut(const std::string& name, const TidyRun& run)
{
    const auto known = KnownTransactions().find(name);
    if (known == KnownTransactions().end()) {
        ADD_FAILURE() << name << ": not a known design folder (KnownTransactions)";
    } else {
        EXPECT_EQ(run.transactions.accepted, known->second.accepted) << name << ": transactions accepted";
        EXPECT_EQ(run.transactions.refused, known->second.refused) << name << ": transactions refused";
    }
    EXPECT_TRUE(run.transactions.isLikeKicadFree)
        << name << ": the worker's step-by-step drawing differs from the KiCad-free one (B922)";
    if (run.layoutRefusal) {
        // A design the layout refuses is the layout's (T6a-1, T6a-2), not the KiCad half's: none is refused
        // since Q103 a's page step, so this is a failure too.
        ADD_FAILURE() << name << ": the layout refused it: " << run.layoutRefusal->message;
        return;
    }
    ASSERT_EQ(run.failure, "") << name;
    ASSERT_TRUE(run.drawn.isAccepted) << name << ": " << Describe(run.drawn);
    EXPECT_EQ(run.compare.pinsOff, std::vector<std::string>{}) << name;
    EXPECT_EQ(run.compare.pinsCompared > 0, run.parts > 0) << name;
    EXPECT_EQ(run.compare.bodiesNotHeld, std::vector<std::string>{}) << name;
    EXPECT_EQ(run.compare.fieldsNotFound, std::vector<std::string>{}) << name;
    EXPECT_EQ(run.compare.inTitleBlock, std::vector<std::string>{}) << name;
    ExpectNoReachOut(name, run.compare);
    for (const auto& [page, pairs] : run.kicadOverlaps) {
        EXPECT_EQ(pairs.size(), 0U) << name << " page \"" << page << "\": "
                                    << (pairs.empty() ? ""
                                                      : pairs.front().first + " / " + pairs.front().second);
    }
    EXPECT_EQ(run.fillDifferences, std::vector<std::string>{}) << name;
    EXPECT_EQ(run.pagesCompared > 0, run.parts > 0) << name;
    EXPECT_EQ(ErrorsByType(run.tidyErc), ErrorsByType(run.plainErc)) << name;
}

void RunDesigns(const bool isLong)
{
    for (const auto& [name, folder] : Designs(isLong)) {
        SCOPED_TRACE(name);
        const TidyRun run = DrawTidy(name, folder);
        Write(ReportLine(name, run));
        ExpectDrawnAsLaidOut(name, run);
    }
}

TEST(TidyDrawingTest, TheBeaconLikeDesignIsDrawnByKicadAsLaidOut)
{
    RunDesigns(false);
}

TEST(TidyDrawingTest, LongEveryReferenceDesignIsDrawnByKicadAsLaidOut)
{
    if (std::getenv("PERFBOARD_SCH_DESIGNS") == nullptr) { // NOLINT(concurrency-mt-unsafe): one thread
        GTEST_SKIP() << "PERFBOARD_SCH_DESIGNS is not set: the reference designs are not in the repo";
    }
    RunDesigns(true);
}

} // namespace
} // namespace perfboard::test_schematics
