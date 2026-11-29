// L1-V2 (the reviews of the fix rounds; kernel/LoomPourCheck.hpp): the pour check's own steps on Loom's
// drawing of tests/boards/pour-joins (2 join vias), with a made-up check in place of KiCad's trial: a cancel
// before the trial skips it, and one during it is seen right after it: either way the cancel comes back (the
// route is refused, nothing of it on the board) and the trace says which; a time stop does not skip it, and
// the trace says it ran after one, with its time; a trial import that refuses the tracks gives no answer: the
// vias stay unchecked, never counted as joined.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/LoomPourCheck.hpp"

#include "perfboard/kernel/LoomPasses.hpp"
#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace {

using namespace perfboard::kernel;
using perfboard::kicad::TrackData;

const StopCheck k_never = [] { return std::optional<ErrorInfo>{}; };

StopCheck StopWith(const std::string_view code)
{
    return [code] { return std::optional<ErrorInfo>(ErrorInfo{std::string(code), "the test's", {}, ""}); };
}

// A trace file of its own, emptied.
std::filesystem::path FreshTracePath()
{
    std::filesystem::path path = std::filesystem::temp_directory_path() /
                                 ("perfboard-pour-check-" + std::to_string(::getpid()) + ".jsonl");
    std::filesystem::remove(path);
    return path;
}

// The small board, its plan, and Loom's drawing of it with the joins placed, traced to a file of its own
// (removed at the end). One at a time: the walls' reader uses KiCad's router's copy.
struct Drawn
{
    std::filesystem::path tracePath = FreshTracePath();
    perfboard::kicad::BoardLoader loaded{std::filesystem::path(PERFBOARD_REPO_ROOT) /
                                         "tests/boards/pour-joins/pour-joins.kicad_pcb"};
    perfboard::kicad::ModelBuildResult built = perfboard::kicad::BuildModel(loaded.GetBoard());
    LoomPlan plan{loaded.GetBoard(), built.model, {}};
    LoomTrace trace{tracePath};
    OwnRoute route{loaded.GetBoard(), plan, &trace, JoinSwitches{.isPlacing = true, .isPlanning = true}};
    int checks = 0; // how often the made-up check was asked

    Drawn()
    {
        EXPECT_FALSE(route.Draw(k_never, {.isFallbackOn = false, .isCountingTimeLimits = false}));
        EXPECT_EQ(route.PourVias().size(), 2U);
    }
    Drawn(const Drawn&) = delete;
    Drawn& operator=(const Drawn&) = delete;
    Drawn(Drawn&&) = delete;
    Drawn& operator=(Drawn&&) = delete;
    ~Drawn()
    {
        std::error_code ignored;
        std::filesystem::remove(tracePath, ignored);
    }

    // Whether the board holds no track or via (the small board has none of its own).
    [[nodiscard]] bool IsBoardBare()
    {
        return perfboard::kicad::BoardEditor(loaded.GetBoard()).ListTracks().empty();
    }

    // A check that answers `answer` for every via (nothing: the import refused the tracks).
    PourCheck Answering(const std::optional<std::uint8_t> answer)
    {
        return [this, answer](const std::vector<TrackData>&, const std::vector<TrackData>& vias) {
            ++checks;
            return answer ? std::optional(std::vector<std::uint8_t>(vias.size(), *answer)) : std::nullopt;
        };
    }

    [[nodiscard]] LoomStats Counts() const
    {
        LoomStats stats;
        RouteTiming timing;
        route.Count(stats, timing);
        return stats;
    }

    // The trace's `pour_check` line.
    std::string PourCheckLine()
    {
        trace.Flush();
        std::ifstream in(tracePath);
        std::string line;
        std::string found;
        while (std::getline(in, line)) {
            if (line.find(R"("ev":"pour_check")") != std::string::npos) {
                found = line;
            }
        }
        return found;
    }
};

TEST(LoomPourCheckTest, ACancelBeforeTheTrialSkipsItAndComesBack)
{
    Drawn drawn;
    RouteTiming timing;
    const std::optional<ErrorInfo> reason =
        CheckPours(drawn.route, drawn.Answering(0), StopWith(error_code::k_jobCancelled), timing);
    ASSERT_TRUE(reason.has_value());
    EXPECT_EQ(reason.value_or(ErrorInfo{}).code, error_code::k_jobCancelled); // the route is refused
    EXPECT_TRUE(drawn.IsBoardBare());
    EXPECT_EQ(drawn.checks, 0);
    const LoomStats stats = drawn.Counts();
    EXPECT_EQ(stats.pourViasUnchecked, 2);
    EXPECT_EQ(stats.pourJoined, 0);
    EXPECT_EQ(stats.pourVias, 0);
    EXPECT_EQ(stats.pourDropped, 0);
    EXPECT_EQ(drawn.route.PourVias().size(), 2U); // still there, not asked
    const std::string line = drawn.PourCheckLine();
    EXPECT_NE(line.find(R"("asked":false)"), std::string::npos) << line;
    EXPECT_NE(line.find("a cancel came before the trial"), std::string::npos) << line;
}

TEST(LoomPourCheckTest, ACancelDuringTheTrialComesBackAfterIt)
{
    Drawn drawn;
    RouteTiming timing;
    bool isCancelled = false; // set by the check, as a cancel landing while the trial runs
    const PourCheck cancelling = [&](const std::vector<TrackData>&, const std::vector<TrackData>& vias) {
        ++drawn.checks;
        isCancelled = true;
        return std::optional(std::vector<std::uint8_t>(vias.size(), 0));
    };
    const StopCheck stop = [&isCancelled] {
        return isCancelled ? std::optional<ErrorInfo>(
                                 ErrorInfo{std::string(error_code::k_jobCancelled), "the test's", {}, ""})
                           : std::nullopt;
    };
    const std::optional<ErrorInfo> reason = CheckPours(drawn.route, cancelling, stop, timing);
    ASSERT_TRUE(reason.has_value());
    EXPECT_EQ(reason.value_or(ErrorInfo{}).code, error_code::k_jobCancelled);
    EXPECT_EQ(drawn.checks, 1);
    EXPECT_TRUE(drawn.IsBoardBare());
    EXPECT_EQ(drawn.Counts().pourDropped, 0); // the answer was not applied
    EXPECT_NE(drawn.PourCheckLine().find("a cancel came during the trial"), std::string::npos);
}

TEST(LoomPourCheckTest, ATimeStopStillRunsTheTrial)
{
    Drawn drawn;
    RouteTiming timing;
    EXPECT_FALSE(CheckPours(drawn.route, drawn.Answering(1), StopWith(error_code::k_routerTimeout), timing));
    EXPECT_EQ(drawn.checks, 1);
    const LoomStats stats = drawn.Counts();
    EXPECT_EQ(stats.pourJoined, 2);
    EXPECT_EQ(stats.pourVias, 2);
    EXPECT_EQ(stats.pourViasUnchecked, 0);
    const std::string line = drawn.PourCheckLine();
    EXPECT_NE(line.find(R"("asked":true)"), std::string::npos) << line;
    EXPECT_NE(line.find("run after a time stop"), std::string::npos) << line;
    EXPECT_NE(line.find(R"("ms":)"), std::string::npos) << line;
}

TEST(LoomPourCheckTest, ARefusedTrialImportLeavesTheViasUncheckedNotJoined)
{
    Drawn drawn;
    RouteTiming timing;
    EXPECT_FALSE(CheckPours(drawn.route, drawn.Answering(std::nullopt), k_never, timing));
    EXPECT_EQ(drawn.checks, 1);
    const LoomStats stats = drawn.Counts();
    EXPECT_EQ(stats.pourViasUnchecked, 2);
    EXPECT_EQ(stats.pourJoined, 0);
    EXPECT_EQ(stats.pourVias, 0);
    EXPECT_EQ(drawn.route.PourVias().size(), 2U);
    EXPECT_NE(drawn.PourCheckLine().find("the trial import refused the tracks"), std::string::npos);
}

TEST(LoomPourCheckTest, ViasTheCheckFindsNotJoinedAreTakenOut)
{
    Drawn drawn;
    RouteTiming timing;
    EXPECT_FALSE(CheckPours(drawn.route, drawn.Answering(0), k_never, timing));
    const LoomStats stats = drawn.Counts();
    EXPECT_EQ(stats.pourUnjoined, 2);
    EXPECT_EQ(stats.pourJoined, 0);
    EXPECT_EQ(stats.pourViasKeptUnjoined + stats.pourDropped, 2);
    EXPECT_NE(drawn.PourCheckLine().find(R"("asked":true,"why":"")"), std::string::npos);
}

} // namespace
