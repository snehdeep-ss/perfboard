// perfboard-scoped-drc-check (M5-T7b, B5): the scoped DRC (Session::RunScopedDrc) judged by the full DRC on
// one board, and timed. Made from the M5-T3 spike's judged, chain and speed passes; it reads the board only
// through the Session. Its command line: ScopedDrcCheckOptions.hpp; its tally: ScopedDrcTally.hpp.
//
//   perfboard-scoped-drc-check <board.kicad_pcb> [--edits N] [--five-part-edits N] [--undos N] [--refills R]
//       [--hostile-edits H] [--chain-edits N] [--speed-edits N] [--pools 1,2,4] [--seed S] [--speed-only]
//       [--recorded FILE [--start FILE]] [--save-copy FILE]
//
// 1. Judged (default 100 one-op edits and 10 five-part edits, every so often one of the second kind, and
// since
//    M5-T9 20 of the one-op edits replaced by an undo of the last edit, spread over the run; seed S;
//    first, each part that carries a board edge, then each that carries a keepout, up to 2 of each, moved
//    once and undone, so the board-edge rule and the place view are judged on purpose): after each edit a
//    scoped check and a full DRC (ScopedDrcJudge.hpp): (a) T3's measure: the full DRC's findings about the
//    edit equal the scoped answer's, every field; and the
//        scoped findings outside the edit are in the full DRC too (P2);
//    (b) P1's first half: every finding the full DRC says the edit changed, anywhere, is about the edit, of a
//        type the answer lists as not checked, or names a pour; else it is a miss. `unconnected_items` per
//        net: the touched nets equal in both answers, every net equal (the provider counts the whole
//        board's), and an untouched net's count unchanged;
//    (c) the answer's own claims (AnswerClaims): its board-edge flag, its list of types not checked, and no
//        finding of a type it lists as not checked; and the pass is not empty (findings compared, every edit
//        judged, an edge part planted where the board has one).
//    (d) M5-T9: every edit is made through Apply or Undo with scoped_drc, the way an AI gets its check,
//        after a full DRC at the start; its new, changed and resolved findings, and the findings kept after
//        it, are judged by the full DRCs before and after it (KeptFindingsJudge.hpp: no drift, the sum, the
//        lists, and the types only some checks look at);
//    (e) M5-T9 (B499): at load and after each hostile edit (a jump, a flip, a planted edit), RunDrc by items:
//        about 20 seeded parts, each edge and keepout part and one shared refdes (ScopedDrcExtraPasses.hpp).
//    (f) M5-T10 (B614): --refills R refills of every copper pour (default 2) between the seeded edits,
//        every second one undone and redone; each judged by the full DRCs around it (RefillTally in
//        ScopedDrcExtraPasses.hpp: the kept findings reset, the pours fresh); a full DRC then starts the kept
//        findings again for the edits after it.
//    (g) M5-T11: --hostile-edits H hostile edits (HostileEdits.hpp: onto a part, across and past the board
//        edge, into a keepout, a pad on a via of another net, odd angles, a flip at an odd angle, a net-tie
//        part), spread over the run beside the seeded ones, each judged as above and followed by the parts
//        pass; the kinds made and passed over are reported.
//    (h) M5-T11 (exit check 7): --recorded FILE judges an AI's recorded edits in place of the seeded ones:
//        request lines (`apply`, `undo` with the AI session's own revisions), each made as the AI made it,
//        after --start FILE's requests (applied unchecked: the board the AI was given). An edit the planner
//        now refuses is counted and skipped.
//    --save-copy FILE (exit check 9): the board after the pass's last edit saved there (Session::SaveCopy).
//    --speed-only skips this pass.
// 2. Speed (default 0 edits; seed S + 1): for each pool size (KiCad's thread pool for a scoped check,
//    SessionOptions::scopedDrcThreads), a new session, part 1's edits made unchecked, then the same edits
//    each an Apply and a scoped check, timed; the first 10 untimed. The answers must be the same at every
//    size (`unconnected_items` as counts per net: KiCad names other pairs from run to run, B284).
// 3. Chain (default 60 edits; seed S + 2): a new session on the board as loaded, scoped checks one after
//    another, every 5th judged as in (a); around each check the fingerprint and the unrouted list must not
//    change.
// Prints JSON. `problems` counts everything that must be 0; exit code 3 if it isn't, 1 on an error.
// Over STRUCTURE.md's ~400 lines (about 500): the three passes share the session, check and timing helpers
// here; the command line, the tallies, M5-T9's extra passes (ScopedDrcExtraPasses.*), part 1's per-edit
// judging (ScopedDrcJudgedPass.*, moved out in M5-T11) and the recorded AI edits (ScopedDrcRecorded.*) live
// apart. The speed pass is the next cut if it grows again.
//
// License: GPL-3.0-or-later (links KiCad).

#include "HostileEdits.hpp"
#include "ScopedDrcCheckOptions.hpp"
#include "ScopedDrcJudge.hpp"
#include "ScopedDrcJudgedPass.hpp"
#include "ScopedDrcOracle.hpp"
#include "ScopedDrcRecorded.hpp"
#include "ScopedDrcTally.hpp"
#include "TimingStats.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardViews.hpp"
#include "perfboard/kicad/HeadlessProgram.hpp"
#include "perfboard/kicad/KicadThreads.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nlohmann::json;
using perfboard::bench::FullDrc;
using perfboard::bench::JudgedPass;
using perfboard::bench::RunRecorded;
using perfboard::bench::SaveCopyIfAsked;
using perfboard::bench::ScopedDrcTally;
using Options = perfboard::bench::ScopedDrcCheckOptions;
using perfboard::kernel::Session;
using perfboard::kicad::ScopedDrcResult;
using perfboard::oracle::AnswerClaims;
using perfboard::oracle::ApplyEdit;
using perfboard::oracle::Describe;
using perfboard::oracle::DrcResult;
using perfboard::oracle::Edit;
using perfboard::oracle::EditMaker;
using perfboard::oracle::EditScope;
using perfboard::oracle::Finding;
using perfboard::oracle::FindingLine;
using perfboard::oracle::HostileMaker;
using perfboard::oracle::IsEdgeEdit;
using perfboard::oracle::JudgeScoped;
using perfboard::oracle::RefdesOf;
using perfboard::oracle::ScopeOf;
using perfboard::oracle::UnconnectedPerNet;

constexpr std::int64_t k_warmEdits = 10;
constexpr std::int64_t k_judgeEvery = 5;
constexpr std::int64_t k_progressEvery = 25;
constexpr std::int64_t k_maxPlantedParts = 2; // planted edits per kind: parts moved and undone
constexpr std::size_t k_maxAnswerSamples = 4; // of the edits whose answer differs between pool sizes
constexpr std::size_t k_maxAnswerLines = 6;

// `threads`: KiCad's pool size for a scoped check.
perfboard::kernel::SessionOptions
CheckSession(const std::size_t threads = perfboard::kicad::k_scopedDrcThreads)
{
    perfboard::kernel::SessionOptions options{
        .engineCommit = "check", .kicadCommit = "check", .shouldFingerprintEntries = false};
    options.scopedDrcThreads = threads;
    return options;
}

json TimesOf(const std::vector<double>& samples)
{
    if (samples.empty()) {
        return nullptr;
    }
    const perfboard::bench::TimingSummary summary = perfboard::bench::Summarize(samples);
    return {
        {"runs", summary.runs}, {"p50", summary.medianMs}, {"p99", summary.p99Ms}, {"max", summary.maxMs}};
}

double MsSince(const std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// The scoped check of the head's edit. A refusal or a KiCad failure stops the run: it must never happen here.
ScopedDrcResult CheckHead(Session& session, const Edit& edit)
{
    perfboard::kernel::ScopedDrcAnswer answer = session.RunScopedDrc();
    if (answer.error.has_value()) {
        throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_Internal,
                                               "scoped DRC refused after " + Describe(edit) + ": " +
                                                   answer.error->message);
    }
    if (!answer.check.drc.failure.empty()) {
        throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_Internal,
                                               "scoped DRC failed after " + Describe(edit) + ": " +
                                                   answer.check.drc.failure);
    }
    return std::move(answer.check);
}

// The planted edits of a judged run: each part's move and its undo.
struct PlantedEdits
{
    std::int64_t edge = 0;
    std::int64_t keepout = 0;
};

// Each part of `parts` (up to k_maxPlantedParts) moved once and that move undone. Returns how many edits
// that made.
std::int64_t Plant(JudgedPass& pass, EditMaker& maker, const Session& session,
                   const std::set<std::string>& parts)
{
    std::int64_t planted = 0;
    for (const std::string& partId : parts) {
        if (planted >= k_maxPlantedParts * 2) {
            break;
        }
        if (const std::optional<Edit> edit = maker.NextOn(session, partId)) {
            pass.Run(*edit, true);
            pass.Run(maker.UndoLast(), true);
            planted += 2;
        }
    }
    return planted;
}

// M5-T10: `wanted` steps spread over a run of `total` edits, one before every (total / (wanted + 1))th edit.
struct SpreadSteps
{
    std::int64_t wanted = 0;
    std::int64_t total = 0;
    std::int64_t done = 0;

    // Whether one is due before edit `i`; counts it if so.
    bool TakeIfDue(const std::int64_t i)
    {
        const std::int64_t every = wanted > 0 ? std::max<std::int64_t>(1, total / (wanted + 1)) : 0;
        if (every == 0 || i == 0 || i % every != 0 || done >= wanted) {
            return false;
        }
        ++done;
        return true;
    }
};

// The refills a judged run made into its report; refills asked for and none made (a run too short for them)
// would leave the refill judging empty, so that is a problem.
void AddRefillsMade(const SpreadSteps& refills, const bool isChecked, json& report)
{
    const bool isEmpty = isChecked && refills.wanted > 0 && refills.done == 0;
    report["refills_made"] = refills.done;
    report["refills_not_made"] = isEmpty;
    report["problems"] = report["problems"].get<std::int64_t>() + (isEmpty ? 1 : 0);
}

// M5-T11: --hostile-edits hostile edits, spread over the run beside the seeded ones (one before every
// (total / (H + 1))th seeded edit), each followed by the parts pass, as a planted edit is. The maker is built
// only when some are asked for (it reads the board's vias).
struct HostileSteps
{
    std::optional<HostileMaker> maker;
    SpreadSteps steps;

    void RunIfDue(const std::int64_t i, Session& session, EditMaker& edits, JudgedPass& pass)
    {
        if (!maker || !steps.TakeIfDue(i)) {
            return;
        }
        if (const std::optional<Edit> edit = maker->Next(session, edits)) {
            pass.Run(*edit, true);
        }
    }

    // The edits made, by kind, the kinds passed over, and what the board has for them (vias, readable or not;
    // keepouts and those that forbid only pours; into_keepout anchors outside an odd keepout's outline), into
    // the report. Asked for and none made would leave them unjudged, so that is a problem.
    void AddTo(const Session& session, const bool isChecked, json& report) const
    {
        if (!maker) {
            report["hostile"] = {{"asked", 0}};
            return;
        }
        std::int64_t made = 0;
        for (const auto& [kind, count] : maker->GetMadeConst()) {
            made += count;
        }
        const bool isEmpty = isChecked && steps.wanted > 0 && made == 0;
        report["hostile"] = {{"asked", steps.wanted},
                             {"made", made},
                             {"made_by_kind", maker->GetMadeConst()},
                             {"passed_over_by_kind", maker->GetSkippedConst()},
                             {"vias", maker->CountVias()},
                             {"vias_unreadable", maker->AreViasUnreadable()},
                             {"keepouts", HostileMaker::CountKeepouts(session)},
                             {"pour_only_keepouts", HostileMaker::CountPourOnlyKeepouts(session)},
                             {"keepout_anchors_outside", maker->CountAnchorsOutside()},
                             {"none_made", isEmpty}};
        report["problems"] = report["problems"].get<std::int64_t>() + (isEmpty ? 1 : 0);
    }
};

// The planted edits into the report. An edge or keepout part that couldn't be planted (locked, or its refdes
// not unique) would leave its rule unjudged, so that is a problem.
void AddPlanted(const Session& session, const PlantedEdits planted, const bool isChecked, json& report)
{
    const std::set<std::string>& edgeParts = session.GetEdgePartIdsConst();
    const std::set<std::string>& keepoutParts = session.GetKeepoutPartIdsConst();
    const bool isEdgeUnplanted = isChecked && !edgeParts.empty() && planted.edge == 0;
    const bool isKeepoutUnplanted = isChecked && !keepoutParts.empty() && planted.keepout == 0;
    report["edge_parts"] = edgeParts.size();
    report["planted_edge_edits"] = planted.edge; // each edge part's move and its undo
    report["edge_parts_not_planted"] = isEdgeUnplanted;
    report["keepout_parts"] = keepoutParts.size();
    report["planted_keepout_edits"] = planted.keepout;
    report["keepout_parts_not_planted"] = isKeepoutUnplanted;
    report["problems"] =
        report["problems"].get<std::int64_t>() + (isEdgeUnplanted ? 1 : 0) + (isKeepoutUnplanted ? 1 : 0);
}

// Part 1's edits. First the planted ones: each part that carries a board edge, then each part that carries a
// keepout (up to k_maxPlantedParts of each kind), moved once and that move undone, so the board-edge rule
// (M5-T7b) and the place view (M5-T8a) are judged on every board that has such a part, not by luck. Then the
// seeded edits; five-part edits come every (all seeded edits / five-part edits)th edit, so they spread over
// the run.
json RunJudged(Session& session, const Options& options, const bool isChecked)
{
    JudgedPass pass(session, isChecked, options.seed + 3);
    EditMaker maker(options.seed);
    const PlantedEdits planted{.edge = Plant(pass, maker, session, session.GetEdgePartIdsConst()),
                               .keepout = Plant(pass, maker, session, session.GetKeepoutPartIdsConst())};
    const std::int64_t total = options.edits + options.fivePartEdits;
    const std::int64_t every = options.fivePartEdits > 0 ? total / options.fivePartEdits : 0;
    std::int64_t fiveDone = 0;
    // M5-T9: --undos more undos, spread over the run (each the last edit taken back), beside the one in ten
    // that Next makes itself.
    const std::int64_t undoEvery = options.undos > 0 ? std::max<std::int64_t>(2, total / options.undos) : 0;
    std::int64_t undosDone = 0;
    // M5-T10: --refills refills, spread over the run (edits, a refill, edits).
    SpreadSteps refills{options.refills, total};
    HostileSteps hostile{.maker = options.hostileEdits > 0
                                      ? std::optional<HostileMaker>(std::in_place, session, options.seed + 4)
                                      : std::nullopt,
                         .steps = {.wanted = options.hostileEdits, .total = total}};
    for (std::int64_t i = 0; i < total; ++i) {
        if (refills.TakeIfDue(i)) {
            pass.Refill(maker);
        }
        hostile.RunIfDue(i, session, maker, pass);
        const bool isFive = every > 0 && (i + 1) % every == 0 && fiveDone < options.fivePartEdits;
        const bool isUndo = !isFive && undoEvery > 0 && (i + 1) % undoEvery == 0 &&
                            undosDone < options.undos && maker.CanUndo();
        fiveDone += isFive ? 1 : 0;
        undosDone += isUndo ? 1 : 0;
        if (isFive) {
            pass.Run(maker.NextFiveParts(session));
        } else {
            pass.Run(isUndo ? maker.UndoLast() : maker.Next(session));
        }
        if (isChecked && (i + 1) % k_progressEvery == 0) {
            std::cerr << "  " << (i + 1) << " edits, problems " << pass.Problems() << "\n";
        }
    }
    json report = pass.Report();
    AddPlanted(session, planted, isChecked, report);
    AddRefillsMade(refills, isChecked, report);
    hostile.AddTo(session, isChecked, report);
    if (isChecked) {
        SaveCopyIfAsked(session, options, report);
    }
    report["one_op_edits"] = total - fiveDone - undosDone;
    report["extra_undos"] = undosDone;
    report["five_part_edits"] = fiveDone;
    return report;
}

// One pool size's timings in part 2, and its answers to compare across sizes.
struct SpeedRun
{
    std::vector<double> applyMs;
    std::vector<double> scopedMs; // the whole RunScopedDrc call
    std::vector<double> selectMs;
    std::vector<double> cachesMs;
    std::vector<double> providersMs;
    std::vector<double> wholeMs; // Apply plus the scoped check: what an AI would wait for, less gRPC
    std::vector<double> findings;
    std::vector<std::string> edits;
    std::vector<std::vector<std::string>> answers;

    [[nodiscard]] json Report() const
    {
        return {{"apply_ms", TimesOf(applyMs)},         {"scoped_ms", TimesOf(scopedMs)},
                {"select_ms", TimesOf(selectMs)},       {"caches_ms", TimesOf(cachesMs)},
                {"providers_ms", TimesOf(providersMs)}, {"whole_ms", TimesOf(wholeMs)},
                {"findings", TimesOf(findings)}};
    }
};

// The answer as lines to compare across pool sizes: every finding but `unconnected_items`, whose pairs KiCad
// names differently from run to run (B284), so that type is its count per net.
std::vector<std::string> AnswerLines(const ScopedDrcResult& scoped)
{
    std::vector<std::string> lines{"pour findings left out " + std::to_string(scoped.pourFindingsLeftOut)};
    for (const Finding& finding : scoped.drc.violations) {
        if (finding.type != "unconnected_items") {
            lines.push_back(FindingLine(finding));
        }
    }
    for (const auto& [net, count] : UnconnectedPerNet(scoped.drc.violations)) {
        lines.push_back("unconnected_items on " + net + ": " + std::to_string(count));
    }
    std::ranges::sort(lines);
    return lines;
}

SpeedRun RunSpeedAt(Session& session, const Options& options)
{
    SpeedRun run;
    EditMaker maker(options.seed + 1);
    for (std::int64_t i = 0; i < options.speedEdits; ++i) {
        const Edit edit = maker.Next(session);
        const perfboard::kernel::ApplyResult applied = ApplyEdit(session, edit);
        const auto start = std::chrono::steady_clock::now();
        const ScopedDrcResult scoped = CheckHead(session, edit);
        const double ms = MsSince(start);
        run.edits.push_back(Describe(edit));
        run.answers.push_back(AnswerLines(scoped));
        if (i >= k_warmEdits) {
            run.applyMs.push_back(applied.durationMs);
            run.scopedMs.push_back(ms);
            run.selectMs.push_back(scoped.selectMs);
            run.cachesMs.push_back(scoped.cachesMs);
            run.providersMs.push_back(scoped.providersMs);
            run.wholeMs.push_back(applied.durationMs + ms);
            run.findings.push_back(static_cast<double>(scoped.drc.violations.size()));
        }
    }
    return run;
}

// One edit whose answer at another pool size differs from the first size's: the lines only one of them has.
void AddDifferingSample(json& samples, const SpeedRun& first, const SpeedRun& other, const std::size_t edit)
{
    if (samples.size() >= k_maxAnswerSamples) {
        return;
    }
    const auto onlyIn = [](const std::vector<std::string>& from, const std::vector<std::string>& notIn) {
        std::vector<std::string> only;
        std::ranges::set_difference(from, notIn, std::back_inserter(only));
        only.resize(std::min(only.size(), k_maxAnswerLines));
        return only;
    };
    samples.push_back({{"edit", first.edits[edit]},
                       {"first_size_only", onlyIn(first.answers[edit], other.answers[edit])},
                       {"other_size_only", onlyIn(other.answers[edit], first.answers[edit])}});
}

// Part 2. Each pool size in its own session (its SessionOptions::scopedDrcThreads), with part 1's edits made
// unchecked first, so every size times the same board. `problems` counts the edits whose answer differs from
// the first size's.
json RunSpeed(const Options& options)
{
    json report;
    std::vector<SpeedRun> runs;
    for (const std::size_t pool : options.pools) {
        Session session(options.board, CheckSession(pool));
        static_cast<void>(RunJudged(session, options, false));
        runs.push_back(RunSpeedAt(session, options));
        report["pools"][std::to_string(pool)] = runs.back().Report();
    }
    std::int64_t differing = 0;
    bool isSameEdits = true;
    json samples = json::array();
    for (std::size_t r = 1; r < runs.size(); ++r) {
        isSameEdits = isSameEdits && runs[r].edits == runs.front().edits;
        for (std::size_t i = 0; i < runs[r].answers.size() && i < runs.front().answers.size(); ++i) {
            if (runs[r].answers[i] != runs.front().answers[i]) {
                ++differing;
                AddDifferingSample(samples, runs.front(), runs[r], i);
            }
        }
    }
    report["answer_samples"] = samples;
    report["edits"] = options.speedEdits;
    report["timed_edits"] = std::max<std::int64_t>(0, options.speedEdits - k_warmEdits);
    report["same_edits"] = isSameEdits;
    report["answers_differing"] = differing;
    report["problems"] = differing + (isSameEdits ? 0 : 1);
    return report;
}

// Part 3.
json RunChain(const Options& options)
{
    Session session(options.board, CheckSession());
    EditMaker maker(options.seed + 2);
    ScopedDrcTally tally;
    AnswerClaims claims;
    std::int64_t fingerprintChanges = 0;
    std::int64_t unroutedChanges = 0;
    for (std::int64_t i = 0; i < options.chainEdits; ++i) {
        const Edit edit = maker.Next(session);
        static_cast<void>(ApplyEdit(session, edit));
        const perfboard::kicad::BoardFingerprint printBefore = session.ComputeFingerprint();
        const std::vector<perfboard::kicad::UnroutedConnection> unroutedBefore = session.ViewUnrouted();
        const ScopedDrcResult scoped = CheckHead(session, edit);
        tally.AddClaims(claims.Check(scoped, IsEdgeEdit(edit, session.GetEdgePartIdsConst())), edit);
        fingerprintChanges += session.ComputeFingerprint() == printBefore ? 0 : 1;
        unroutedChanges += session.ViewUnrouted() == unroutedBefore ? 0 : 1;
        if ((i + 1) % k_judgeEvery == 0) {
            const DrcResult full = FullDrc(session);
            const EditScope scope = ScopeOf(session, RefdesOf(edit), scoped);
            tally.AddJudgement(JudgeScoped(session, scope, scoped, full), edit, scoped, full,
                               session.GetPourIdsConst());
        }
    }
    json report = tally.Report();
    const bool isEmpty = tally.Judged() != options.chainEdits / k_judgeEvery ||
                         (tally.Judged() > 0 && tally.FindingsCompared() == 0);
    report["checks"] = options.chainEdits;
    report["fingerprint_changes"] = fingerprintChanges;
    report["unrouted_changes"] = unroutedChanges;
    report["is_empty"] = isEmpty;
    report["problems"] = tally.Problems() + fingerprintChanges + unroutedChanges + (isEmpty ? 1 : 0);
    return report;
}

json RunCheck(const Options& options)
{
    json report = {{"board", options.board.stem().string()},
                   {"seed", options.seed},
                   {"scoped_drc_threads", perfboard::kicad::k_scopedDrcThreads},
                   {"kicad_threads_all", perfboard::kicad::CountAllKicadThreads()}};
    std::int64_t problems = 0;
    if (!options.isSpeedOnly) {
        Session session(options.board, CheckSession());
        report["judged"] =
            options.recorded.empty() ? RunJudged(session, options, true) : RunRecorded(session, options);
        problems += report["judged"]["problems"].get<std::int64_t>();
    }
    if (options.speedEdits > 0) {
        report["speed"] = RunSpeed(options);
        problems += report["speed"]["problems"].get<std::int64_t>();
    }
    if (options.chainEdits > 0) {
        report["chain"] = RunChain(options);
        problems += report["chain"]["problems"].get<std::int64_t>();
    }
    report["problems"] = problems;
    return report;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::cerr << "usage: perfboard-scoped-drc-check <board.kicad_pcb> [--edits N] [--five-part-edits N] "
                     "[--undos N] [--refills R] [--hostile-edits H] [--chain-edits N] [--speed-edits N] "
                     "[--pools 1,2,4] [--seed S] [--speed-only] [--recorded FILE [--start FILE]] "
                     "[--save-copy FILE]\n";
        return 2;
    }
    try {
        const Options options = perfboard::bench::ParseScopedDrcCheckOptions(
            std::span<char*>(argv, static_cast<std::size_t>(argc)));
        const perfboard::kicad::HeadlessProgram program(argc, argv);
        const json report = RunCheck(options);
        std::cout << report.dump(1) << "\n";
        return report["problems"].get<std::int64_t>() == 0 ? 0 : 3;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
    }
    return 1;
}
