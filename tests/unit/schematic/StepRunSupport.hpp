// The KiCad-free run of the step-by-step drawing on the beacon-like design (M8b2-T7's row; moved out of
// StepDrawingPropertyTest.cpp at M8b2-T8b): the design drawn from nothing by its own transactions, then
// seeded transactions by M8b-1's exit check 5 generator (TransactionGenerator.hpp), with a step back to a
// seeded revision after every 4th accepted one, and M8b2-T8's measuring mode (a tidy and one retry on
// SHEET_FULL), and M8b2-T8c's fair run (StepFairRunSupport.hpp: a refused change applied anyway, its pages
// laid out at once, so every build meets the same changes). Every accepted transaction is checked for T7's
// promises (StepSessionSupport.hpp); every first-try refusal is counted by its case, its message and its sort
// (RefusalSortSupport.hpp).
#pragma once

#include "RefusalSortSupport.hpp"
#include "StepFairRunSupport.hpp"
#include "StepMoveSupport.hpp"
#include "StepSessionSupport.hpp"
#include "TidyCureSupport.hpp"
#include "TransactionGenerator.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::schematic::test_support {

inline constexpr std::uint64_t k_seed = 20261120; // UndoReplayTest's
inline constexpr std::uint64_t k_stepBackEvery = 4;

// The first symbol text the beacon's transactions give a part with this prefix ("R", "C").
inline std::string BeaconSymbolText(const std::vector<std::string>& lines, const std::string& prefix)
{
    for (const std::string& line : lines) {
        const auto read = ReadTransactionJson(line);
        for (const SchOp& op : std::get<SchematicTransaction>(read).ops) {
            const auto* add = std::get_if<AddSymbol>(&op.kind);
            if (add != nullptr && add->refdesPrefix == prefix && !add->symbolText.empty()) {
                return add->symbolText;
            }
        }
    }
    ADD_FAILURE() << "the beacon-like design has no " << prefix << " symbol text";
    return {};
}

// The named case of a drawing's refusal of a valid change (T2.5 rule 9; T2.11 rules 4 and 5): SHEET_FULL for
// a name too long for its room, for an old pin's item made again that does not fit the room it had, or for a
// part that finds no place. "" for any other refusal (INTERNAL is our own bug).
inline std::string RefusalCase(const SchErrorInfo& refusal)
{
    if (refusal.code != "SHEET_FULL") {
        return {};
    }
    for (const std::string_view named :
         {"name too long for its room", "the room it had", "no free place", "is full"}) {
        if (refusal.message.find(named) != std::string::npos) {
            return std::string(named);
        }
    }
    return {};
}

// What a run saw.
struct RunFacts
{
    std::vector<std::string> layoutTexts; // after every kept transaction, in order
    std::uint64_t generated = 0;
    std::uint64_t accepted = 0;
    std::uint64_t planRefused = 0;                      // the planner's refusals: changes that are not valid
    std::uint64_t sheetFull = 0;                        // the drawing's SHEET_FULL refusals
    std::map<std::string, std::uint64_t> refusedByCase; // every refusal of the drawing, by its case
    std::map<std::string, std::uint64_t> refusedWhy;    // and by its whole message
    std::uint64_t stepsBack = 0;
    // Each accepted generated transaction's plan and draw (the session's Apply alone, since M8b2-T8c: before,
    // the test's own checks of the step were timed with it).
    std::vector<double> opMs;
    // M8b2-T8b: each generated transaction the drawing refused, its plan and draw (rule 5b's search runs
    // there)
    std::vector<double> refusedMs;
    // M8b2-T8's measuring mode only: the tidies done, those refused (by code and message), the transactions
    // tried once more after a tidy, those then kept (cured), and those still refused (by code and message).
    std::uint64_t tidies = 0;
    std::map<std::string, std::uint64_t> tidyRefusedWhy;
    std::uint64_t retried = 0;
    std::uint64_t cured = 0;
    std::map<std::string, std::uint64_t> stillRefusedWhy;
    std::vector<double> tidyMs; // each tidy's RelayoutSheets
    // M8b2-T8b: every first-try refusal sorted by what blocks it (RefusalSortSupport.hpp).
    std::map<SortedRefusal, std::uint64_t> sorted;
    // M8b2-T8c's fair run only: the refused changes applied and laid out at once, those whose at-once layout
    // was refused too (left out, by code and message), and the design's path (WithDesign after every kept
    // state: a transaction drawn or laid out at once, a step back).
    std::uint64_t laidOutAtOnce = 0;
    std::map<std::string, std::uint64_t> atOnceRefusedWhy; // by code, the step's verdict and message
    std::uint64_t leftOutRefusedByStep = 0;                // of those, the ones the step refused too
    std::vector<double> atOnceMs; // each change's at-once layout (the test's own work, not the step's)
    std::uint64_t designPath = core::k_fnvOffsetBasis;
    // M8b2-T8c: the accepted changes that used T2.11 rule 5c, and for each part side drawn again its lone
    // labels drawn and those now elsewhere.
    std::uint64_t sidesUsed = 0;
    std::vector<std::int32_t> sideLabels;
    std::vector<std::int32_t> sideMoved;
    // M8b2-T8f: the labels T2.11 rule 5e teed off their own lane or wire in accepted changes.
    std::uint64_t teesUsed = 0;
    // B913: the new labels of accepted steps whose text runs back toward their part.
    std::uint64_t labelsTowardPart = 0;
    // M8b2-T8e (B923 item 5): how far rules 5b, 5c, 5d (and since M8b2-T8f 5e) moved what they placed
    // (StepMoveSupport.hpp).
    MovedItems moved;
};

// What a run does when the drawing refuses a valid change: nothing more; a tidy and one retry (M8b2-T8's
// measuring mode); or the change applied with its pages laid out at once (M8b2-T8c's fair run, B914).
enum class OnSheetFull : std::uint8_t { k_Refuse, k_TidyAndRetry, k_LayOutAtOnce };

class StepRun
{
public:
    explicit StepRun(const OnSheetFull onSheetFull = OnSheetFull::k_Refuse)
        : m_lines(TransactionLines(std::filesystem::path(PERFBOARD_BEACON_LIKE_DIR) / "transactions.jsonl")),
          m_generator(k_seed, BeaconSymbolText(m_lines, "R"), BeaconSymbolText(m_lines, "C")),
          m_onSheetFull(onSheetFull)
    {
    }

    void DrawBeacon()
    {
        for (std::size_t index = 0; index < m_lines.size(); ++index) {
            const StepSession::Outcome outcome = Apply(m_lines[index], std::format("beacon {}", index + 1));
            ASSERT_TRUE(outcome.isKept) << "beacon transaction " << index + 1 << ": "
                                        << outcome.drawn.refusal.value_or(SchErrorInfo{}).message;
        }
    }

    // Exit check 7's single ops (UndoReplayTest's measure): a resistor or capacitor added with no net, or one
    // pin put on a net, until `accepted` are accepted. M8b2-T8c's fair run: until `generated` are made,
    // however many are accepted (its at-once layout refuses the root page once its loose row is too long,
    // B903, and then leaves out every part added there).
    void GenerateSingleOps(const std::uint64_t accepted,
                           const std::optional<std::uint64_t> generated = std::nullopt)
    {
        const std::uint64_t most = generated.value_or(accepted * 10);
        while ((generated.has_value() || m_facts.accepted < accepted) && m_facts.generated < most) {
            ++m_facts.generated;
            const std::string line = m_generator.NextSingleOp(m_session.GetDesignConst());
            CountGenerated(Apply(line, std::format("single op {}", m_facts.generated)));
        }
        if (!generated.has_value()) {
            ASSERT_EQ(m_facts.accepted, accepted);
        }
    }

    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): two counts, named at every call
    void Generate(const std::uint64_t accepted, const std::uint64_t stepsBack)
    {
        while (m_facts.accepted < accepted && m_facts.generated < accepted * 10) {
            ++m_facts.generated;
            const std::string line = m_generator.Next(m_session.GetDesignConst());
            if (!CountGenerated(Apply(line, std::format("generated {}", m_facts.generated)))) {
                continue;
            }
            if (m_facts.accepted % k_stepBackEvery == 0 && m_facts.stepsBack < stepsBack) {
                StepBack();
            }
        }
        ASSERT_EQ(m_facts.accepted, accepted)
            << "the generator made too few transactions the planner accepts";
    }

    [[nodiscard]] const RunFacts& GetFactsConst() const { return m_facts; }

private:
    // One generated transaction's outcome counted: accepted or not, its plan and draw's time (a refused one's
    // apart). Whether it was kept.
    bool CountGenerated(const StepSession::Outcome& outcome)
    {
        const bool isRefused = outcome.drawn.refusal.has_value() && !outcome.plan.transactionError;
        if (isRefused) {
            m_facts.refusedMs.push_back(m_lastStepMs);
        } else if (outcome.isKept) {
            m_facts.opMs.push_back(m_lastStepMs);
        }
        m_facts.accepted += outcome.isKept ? 1U : 0U;
        return outcome.isKept;
    }

    // NOLINTNEXTLINE(readability-function-cognitive-complexity): the checks of one step, in the order kept
    StepSession::Outcome Apply(const std::string& line, const std::string& where, const bool isRetry = false)
    {
        const SchematicLayout before = m_session.GetLayoutConst();
        const bool isFair = m_onSheetFull == OnSheetFull::k_LayOutAtOnce;
        const std::optional<StepSession> was = isFair ? std::optional<StepSession>(m_session) : std::nullopt;
        const auto start = std::chrono::steady_clock::now();
        StepSession::Outcome outcome = m_session.Apply(line);
        m_lastStepMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (outcome.plan.transactionError || !outcome.plan.HasChanges()) {
            ++m_facts.planRefused;
            return outcome;
        }
        if (outcome.drawn.refusal) {
            return Refused(line, where, before, was, std::move(outcome), isRetry);
        }
        if (was.has_value()) {
            outcome = FairOutcome(where, *was, std::move(outcome));
            if (!outcome.isKept) {
                return outcome;
            }
        }
        for (const std::string& moved : MovedOldItems(before, outcome.drawn.layoutAfter, outcome.plan, where,
                                                      outcome.drawn.labelsRedrawn)) {
            ADD_FAILURE() << moved << "\n" << line;
        }
        for (const std::string& problem : LegalityProblems(
                 m_session.GetLayoutConst(), m_session.GetDesignConst(), m_session.GetTextsConst(), where)) {
            ADD_FAILURE() << problem << "\n" << line;
        }
        for (const LabelsRedrawn& side : outcome.drawn.labelsRedrawn) {
            m_facts.sideLabels.push_back(side.lone);
            m_facts.sideMoved.push_back(static_cast<std::int32_t>(side.pins.size()));
        }
        m_facts.sidesUsed += outcome.drawn.labelsRedrawn.empty() ? 0U : 1U;
        m_facts.labelsTowardPart += NewLabelsTowardTheirPart(
            before, m_session.GetLayoutConst(), m_session.GetDesignConst(), m_session.GetTextsConst());
        CountMoves(before, m_session.GetLayoutConst(), m_session.GetDesignConst(), m_session.GetTextsConst(),
                   outcome.drawn.labelsRedrawn, outcome.drawn.labelsTeed, m_facts.moved);
        m_facts.teesUsed += outcome.drawn.labelsTeed.size();
        Keep();
        m_facts.cured += isRetry ? 1U : 0U;
        return outcome;
    }

    // A change the drawing refused (promise 3: a change the planner accepted is refused by the drawing only
    // for want of room, and then nothing changes), counted by its case, its message and its sort; then, by
    // the run's mode, tidied and tried again, or laid out at once (the fair run, `was` the session before
    // it). NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the line and where it is, named at the one
    // call
    StepSession::Outcome Refused(const std::string& line, const std::string& where,
                                 const SchematicLayout& before, const std::optional<StepSession>& was,
                                 StepSession::Outcome outcome, const bool isRetry)
    {
        const SchErrorInfo refusal = outcome.drawn.refusal.value_or(SchErrorInfo{});
        const std::string refusedCase = RefusalCase(refusal);
        EXPECT_NE(refusedCase, "") << where << ": not one of the named cases: " << refusal.code << ": "
                                   << refusal.message << "\n"
                                   << line;
        EXPECT_EQ(outcome.drawn.layoutAfter, before) << where;
        EXPECT_TRUE(outcome.drawn.edits.empty()) << where;
        if (isRetry) {
            ++m_facts.stillRefusedWhy[std::format("{}: {}", refusal.code, refusal.message)];
            return outcome;
        }
        m_facts.sheetFull += refusal.code == "SHEET_FULL" ? 1U : 0U;
        ++m_facts.refusedByCase[refusedCase.empty() ? refusal.code : refusedCase];
        ++m_facts.refusedWhy[std::format("{}: {}", refusal.code, refusal.message)];
        ++m_facts.sorted[SortRefusal(refusal.message, before, outcome.plan.designBefore,
                                     outcome.plan.designAfter, m_session.TextsWith(outcome.plan))];
        if (m_onSheetFull == OnSheetFull::k_TidyAndRetry && refusal.code == "SHEET_FULL") {
            return TidyAndRetry(line, where, refusal, outcome);
        }
        if (was.has_value()) {
            return FairOutcome(where, *was, std::move(outcome));
        }
        return outcome;
    }

    // The session as it is now kept: its layout text, a revision to step back to, the design's path.
    void Keep()
    {
        m_facts.layoutTexts.push_back(ToLayoutText(m_session.GetLayoutConst()));
        m_history.push_back(m_session);
        m_facts.designPath = WithDesign(m_facts.designPath, m_session.GetDesignConst());
    }

    // M8b2-T8c's fair run (B914): whether a change is kept depends on the design alone, never on the step's
    // rules. Each change the planner accepts is first laid out at once on the pages it touches (ChangedPages,
    // and the page a refusal names), on the session as it was (`was`): when that is refused, the change is
    // left out (counted apart, the step's own verdict too) and the session goes back to `was`. Else a change
    // the step refused is kept with that at-once drawing, checked as a tidy's is; a change the step drew is
    // kept as drawn. So every build meets the same changes in the same order.
    StepSession::Outcome FairOutcome(const std::string& where, const StepSession& was,
                                     StepSession::Outcome outcome)
    {
        std::vector<std::string> pages = ChangedPages(outcome.plan.designBefore, outcome.plan.designAfter);
        if (outcome.drawn.refusal) {
            const std::string named =
                SheetOfRefusal(outcome.drawn.refusal->message).value_or(std::string(k_rootPageName));
            if (std::ranges::find(pages, named) == pages.end()) {
                pages.push_back(named);
            }
        }
        if (pages.empty()) {
            pages.emplace_back(k_rootPageName); // a change no page shows: the root page stands for it
        }
        const auto start = std::chrono::steady_clock::now();
        const Relayout atOnce = was.LayOutAtOnce(outcome.plan, pages);
        m_facts.atOnceMs.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        if (atOnce.drawn.refusal) {
            const SchErrorInfo why = atOnce.drawn.refusal.value_or(SchErrorInfo{});
            ++m_facts.atOnceRefusedWhy[std::format("{} (the step {}): {}", why.code,
                                                   outcome.isKept ? "drew it" : "refused it", why.message)];
            m_facts.leftOutRefusedByStep += outcome.isKept ? 0U : 1U;
            m_session = was;
            outcome.isKept = false;
            return outcome;
        }
        if (outcome.isKept) {
            return outcome;
        }
        m_session.TakeAtOnce(outcome.plan, atOnce);
        for (const std::string& problem :
             LegalityProblems(m_session.GetLayoutConst(), m_session.GetDesignConst(),
                              m_session.GetTextsConst(), where + " laid out at once")) {
            ADD_FAILURE() << problem;
        }
        ++m_facts.laidOutAtOnce;
        Keep();
        outcome.isKept = true;
        return outcome;
    }

    // M8b2-T8's measuring mode: the page the refusal names laid out again (one revision, as the worker's
    // journal has it), its drawing checked, then the same transaction once more. The retry's outcome, or the
    // refusal's when the tidy itself was refused.
    StepSession::Outcome TidyAndRetry(const std::string& line, const std::string& where,
                                      const SchErrorInfo& refusal, const StepSession::Outcome& refused)
    {
        const std::optional<std::string> sheet = SheetOfRefusal(refusal.message);
        EXPECT_TRUE(sheet.has_value()) << where << ": the refusal names no page: " << refusal.message;
        ++m_facts.tidies;
        const auto start = std::chrono::steady_clock::now();
        const Relayout tidy = m_session.Tidy({sheet.value_or("/")});
        m_facts.tidyMs.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        if (tidy.drawn.refusal) {
            const SchErrorInfo why = tidy.drawn.refusal.value_or(SchErrorInfo{});
            ++m_facts.tidyRefusedWhy[std::format("{}: {}", why.code, why.message)];
            return refused;
        }
        for (const std::string& problem :
             LegalityProblems(m_session.GetLayoutConst(), m_session.GetDesignConst(),
                              m_session.GetTextsConst(), where + " tidied")) {
            ADD_FAILURE() << problem;
        }
        Keep();
        ++m_facts.retried;
        return Apply(line, where + " retried", true);
    }

    // As an undo to a seeded revision: the session goes on from that revision's state.
    void StepBack()
    {
        const std::uint64_t target = m_generator.Pick(m_history.size());
        m_session = m_history[target];
        Keep();
        ++m_facts.stepsBack;
    }

    std::vector<std::string> m_lines;
    test_generator::Generator m_generator;
    StepSession m_session;
    std::vector<StepSession> m_history; // after each kept transaction, tidy or step back
    RunFacts m_facts;
    OnSheetFull m_onSheetFull = OnSheetFull::k_Refuse;
    double m_lastStepMs = 0.0; // the last transaction's plan and draw (the session's Apply)
};

} // namespace perfboard::schematic::test_support
