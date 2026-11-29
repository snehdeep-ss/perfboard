// perfboard-bench: repeatable engine timings on one board, printed as JSON.
//
//   perfboard-bench <board.kicad_pcb> [--runs N] [--warmup W] [--edits E]
//   perfboard-bench <board.kicad_pcb> --soak P
//   perfboard-bench <board.kicad_pcb> --model
//   perfboard-bench <board.kicad_pcb> --render <folder>
//   perfboard-bench <board.kicad_pcb> --search [--seed S] [--seeds N] [--moves M] [--threads T] [--scramble]
//                                              [--movable-sheet <sheet> | --movable-off-board] [--decoupling]
//   perfboard-bench <board.kicad_pcb> --requests [--heap | --scramble] [--move-connectors] [--fixed REF,REF]
//                                                [--edge REF:SIDE] [--seed S] [--seeds N] [--moves M]
//                                                [--movable-sheet <sheet> | --movable-off-board]
//
// Each run loads the board (with its project), computes the ratsnest, runs a full DRC and unloads
// it again, all in this one process. The first W runs are thrown away (they warm up the file cache
// and KiCad's own caches); the next N are summarized per step: min, median, p95, p99, max, mean, in ms.
// See TimingStats.hpp for the exact definitions. Then E one-op edits, each with its undo, through the
// kernel's Session (EditBench.hpp; default 1,000, 0 skips them): steps edit_apply_1op and edit_undo_1op,
// and model_sync_1op (the model sync inside each of them, M4-T6).
//
// --soak P instead runs P edit + undo pairs and reports the heap every 1,000 pairs (EditBench.hpp):
// "editor" (nothing kept, so growth is a leak; M2 exit check 4: at most 1 MB from pair 1,000 to the
// end) and "session" (its journal grows on purpose).
//
// --render <folder> instead draws a fixed set of pictures into <folder> and times them (RenderBench.hpp,
// D1-T3).
//
// --model instead measures the board model (ModelBench.hpp, M4-T9): build time, size, one-part and
// whole-candidate scores per second, and a digest of the scores.
//
// --search instead runs the placement search (SearchBench.hpp, D1-T6, D1-T7): N seeds (default 8), T at once
// (default 0: all the machine's), from the board as placed or, with --scramble, from a random start; M tries
// per seed (default: the job's); with --decoupling, the board's detected decoupling pairs in the score as a
// placement job has them (D1-T10).
//
// --requests instead prints a request file for `perfboard-engine run` (RequestMaker.hpp, D1-T7): the start
// (a heap left of the board, or a scramble) as one transaction, then the job as an `optimize_placement` line.
//
// Every run must find the same board: the same counts and the same DRC results. If not, the JSON
// is still printed, with "results_identical": false, and the exit code is 3: the timings would
// then be timing different work. scripts/bench.sh runs this on the standard boards.
//
// The JSON also says what was timed (counts, DRC results), the build type and KiCad's worker
// thread count, and holds every measured sample, so reports can be compared later.
//
// Exit codes: 0 ok, 1 error, 2 bad command line, 3 the runs found different results (or an edit, undo
// or soak pair broke a rule, see EditBench.hpp).
//
// License: GPL-3.0-or-later (links KiCad).

#include "BenchOptions.hpp"
#include "BenchReports.hpp"
#include "EditBench.hpp"
#include "GlobalRouteBench.hpp"
#include "ModelBench.hpp"
#include "RenderBench.hpp"
#include "RequestMaker.hpp"
#include "SearchBench.hpp"
#include "TimingStats.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/HeadlessProgram.hpp"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <format>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using perfboard::bench::BenchOptions;
using perfboard::bench::EditBenchResult;
using perfboard::bench::ParseCommandLine;
using perfboard::bench::PrintUsage;
using perfboard::bench::SoakResult;
using perfboard::bench::Summarize;
using perfboard::bench::TimingSummary;
using perfboard::kicad::BoardInspector;

// What one run found. Two runs must find exactly the same. (Counts only: two runs whose DRC
// violations differ in place but not in number per type would still count as the same.)
struct RunResult
{
    BoardInspector::ItemCounts counts;
    std::int64_t unroutedConnections = 0;
    std::int64_t drcErrors = 0;
    std::int64_t drcWarnings = 0;
    std::map<std::string, std::int64_t> drcCountByType;

    bool operator==(const RunResult&) const = default;
};

// The time of each measured run, per step, in run order.
struct StepTimes
{
    std::vector<double> projectLoadMs;
    std::vector<double> boardLoadMs;
    std::vector<double> ratsnestMs;
    std::vector<double> drcFullMs;
};

// Everything the measured runs produced.
struct BenchRun
{
    RunResult firstResult;
    StepTimes times;
    bool isIdentical = true; // every run (warm-up too) found the same as the first
};

RunResult RunOnce(const std::string& boardPath, StepTimes* times)
{
    perfboard::kicad::BoardLoader loaded(boardPath);
    BoardInspector inspector(loaded.GetBoard());

    RunResult result;
    result.counts = inspector.CountItems();
    const BoardInspector::RatsnestResult ratsnest = inspector.ComputeRatsnest();
    result.unroutedConnections = ratsnest.unroutedConnections;
    const BoardInspector::DrcResult drc = inspector.RunFullDrc();
    if (!drc.failure.empty()) {
        throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_Internal,
                                               "DRC stopped early: " + drc.failure);
    }
    result.drcErrors = drc.errors;
    result.drcWarnings = drc.warnings;
    result.drcCountByType = drc.countByType;

    if (times != nullptr) {
        times->projectLoadMs.push_back(loaded.GetTimingsConst().projectLoadMs);
        times->boardLoadMs.push_back(loaded.GetTimingsConst().boardLoadMs);
        times->ratsnestMs.push_back(ratsnest.durationMs);
        times->drcFullMs.push_back(drc.durationMs);
    }
    return result;
}

BenchRun RunAll(const BenchOptions& options)
{
    std::optional<RunResult> first;
    BenchRun run;
    const auto check = [&first, &run](const RunResult& result) {
        if (!first) {
            first = result;
        } else if (!(result == *first)) {
            run.isIdentical = false;
        }
    };
    for (std::int64_t i = 0; i < options.warmupRuns; ++i) {
        check(RunOnce(options.boardPath, nullptr));
    }
    for (std::int64_t i = 0; i < options.runs; ++i) {
        check(RunOnce(options.boardPath, &run.times));
    }
    if (!first) { // can't happen: the command line requires --runs >= 1
        throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_Internal, "no runs were made");
    }
    run.firstResult = *first;
    return run;
}

nlohmann::json ToJson(const std::vector<double>& samplesMs)
{
    const TimingSummary summary = Summarize(samplesMs);
    return {{"runs", summary.runs},      {"min_ms", summary.minMs}, {"median_ms", summary.medianMs},
            {"p95_ms", summary.p95Ms},   {"p99_ms", summary.p99Ms}, {"max_ms", summary.maxMs},
            {"mean_ms", summary.meanMs}, {"samples_ms", samplesMs}};
}

nlohmann::json ToReport(const BenchOptions& options, const BenchRun& run, const std::int64_t kicadThreads)
{
    const RunResult& found = run.firstResult;
    nlohmann::json out;
    out["board"] = options.boardPath;
    out["build_type"] = PERFBOARD_BUILD_TYPE;
    out["runs"] = options.runs;
    out["warmup_runs"] = options.warmupRuns;
    out["hardware_threads"] = std::thread::hardware_concurrency();
    out["kicad_threads"] = kicadThreads;
    out["results_identical"] = run.isIdentical;

    // What was timed, so two reports can be checked to have timed the same work.
    out["counts"] = {{"footprints", found.counts.footprints},
                     {"tracks", found.counts.tracks},
                     {"vias", found.counts.vias},
                     {"zones", found.counts.zones},
                     {"nets", found.counts.nets},
                     {"copper_layers", found.counts.copperLayers}};
    out["unrouted_connections"] = found.unroutedConnections;
    out["drc"] = {
        {"errors", found.drcErrors}, {"warnings", found.drcWarnings}, {"by_type", found.drcCountByType}};

    out["steps"]["project_load"] = ToJson(run.times.projectLoadMs);
    out["steps"]["board_load"] = ToJson(run.times.boardLoadMs);
    out["steps"]["ratsnest"] = ToJson(run.times.ratsnestMs);
    out["steps"]["drc_full"] = ToJson(run.times.drcFullMs);
    return out;
}

// Adds the edit steps and their checks to a report.
void AddEdits(const EditBenchResult& edits, nlohmann::json& out)
{
    out["edits"] = {{"footprints_edited", edits.footprintsEdited},
                    {"warmup_edits", edits.warmupEdits},
                    {"op", "PlaceAt: 1 mm to the right, same angle and side; then a one-step undo"},
                    {"results_digest", std::format("{:016x}", edits.resultsDigest)},
                    {"problems", edits.problems},
                    {"fingerprint_restored", edits.isFingerprintRestored}};
    out["steps"]["edit_apply_1op"] = ToJson(edits.applyMs);
    out["steps"]["edit_undo_1op"] = ToJson(edits.undoMs);
    out["steps"]["model_sync_1op"] = ToJson(edits.modelSyncMs);
}

void PrintError(const std::string_view code, const std::string_view message)
{
    static_cast<void>(std::fputs(std::format("error ({}): {}\n", code, message).c_str(), stderr));
}

void PrintJson(const nlohmann::json& out)
{
    static_cast<void>(std::fputs((out.dump(2) + "\n").c_str(), stdout));
    static_cast<void>(std::fflush(stdout));
}

constexpr int k_exitResultsDiffer = 3;

// --render: the pictures and their checks (RenderBench.hpp), into `folder`.
int RunRender(const BenchOptions& options, const std::string& folder)
{
    const perfboard::bench::RenderBenchResult render =
        perfboard::bench::RunRenderBench(options.boardPath, folder);
    PrintJson(perfboard::bench::ToRenderReport(options, render));
    const bool areAllRepeatable =
        std::all_of(render.images.begin(), render.images.end(),
                    [](const perfboard::bench::RenderBenchImage& image) { return image.isRepeatable; });
    if (!areAllRepeatable || !render.isFingerprintUnchanged || !render.isBoardFolderUnchanged ||
        !render.isScratchEmpty) {
        PrintError("internal", "a render changed the board, left files behind or gave other bytes");
        return k_exitResultsDiffer;
    }
    return 0;
}

// The modes that run alone (--render, --model, --global-route, --search, --soak): their exit code; nothing
// for the timing runs.
std::optional<int> RunOtherMode(const BenchOptions& options)
{
    if (options.renderFolder) {
        return RunRender(options, *options.renderFolder);
    }
    if (options.isModel) {
        PrintJson(
            perfboard::bench::ToModelReport(options, perfboard::bench::RunModelBench(options.boardPath)));
        return 0;
    }
    if (options.isGlobalRoute) {
        const perfboard::bench::GlobalRouteBenchResult route =
            perfboard::bench::RunGlobalRouteBench(options.boardPath);
        PrintJson(perfboard::bench::ToGlobalRouteReport(options, route));
        return route.isSamePlan ? 0 : 3; // a plan that differs between runs fails, as the render bench does
    }
    if (options.isSearch) {
        PrintJson(perfboard::bench::ToSearchReport(
            options, perfboard::bench::RunSearchBench(options.boardPath, options.search)));
        return 0;
    }
    if (options.isRequests) {
        perfboard::bench::RequestOptions requests = options.requests;
        requests.search = options.search;
        for (const std::string& line : perfboard::bench::MakeRequests(options.boardPath, requests)) {
            static_cast<void>(std::fputs((line + "\n").c_str(), stdout));
        }
        return 0;
    }
    if (options.soakPairs) {
        const SoakResult soak = perfboard::bench::RunSoak(options.boardPath, *options.soakPairs);
        PrintJson(perfboard::bench::ToSoakReport(options, soak));
        if (soak.editor.problems != 0 || soak.session.problems != 0) {
            PrintError("internal", "an undo in the soak did not bring the board back");
            return k_exitResultsDiffer;
        }
        return 0;
    }
    return std::nullopt;
}

} // namespace

int main(int argc, char** argv)
{
    // No exception may leave main (docs/CODING_STANDARD.md §3.3, Zone C).
    try {
        const std::optional<BenchOptions> options =
            ParseCommandLine(std::span<char*>(argv, static_cast<std::size_t>(argc)));
        if (!options) {
            PrintUsage();
            return 2;
        }

        const perfboard::kicad::HeadlessProgram program(argc, argv);
        if (const std::optional<int> code = RunOtherMode(*options)) {
            return *code;
        }

        const BenchRun run = RunAll(*options);
        nlohmann::json out = ToReport(*options, run, program.GetWorkerThreadCount());
        bool areEditsExact = true;
        if (options->edits > 0) {
            const EditBenchResult edits = perfboard::bench::RunEditBench(options->boardPath, options->edits);
            AddEdits(edits, out);
            areEditsExact = edits.problems == 0 && edits.isFingerprintRestored;
        }
        PrintJson(out);
        if (!run.isIdentical) {
            PrintError("internal", "runs found different results; the timings are not comparable");
            return k_exitResultsDiffer;
        }
        if (!areEditsExact) {
            PrintError("internal", "an edit or its undo did not do exactly what it should (see \"edits\")");
            return k_exitResultsDiffer;
        }
        return 0;
    } catch (const perfboard::core::EngineException& error) {
        PrintError(perfboard::core::ToString(error.GetCode()), error.what());
    } catch (const std::exception& error) {
        PrintError("internal", error.what());
    } catch (...) {
        PrintError("internal", "unknown exception");
    }
    return 1;
}
