// Model -> board (M4-T7, exit check 4), on the core boards: seeded target placements made in the model become
// a normal transaction; after Apply, a model built fresh from KiCad holds every target pose, every pad lands
// where the model's search math puts it (1 nm differences at odd angles are counted), and the journal
// replays.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/ModelPlacement.hpp"

#include "TestBoards.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/model/Digest.hpp"
#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::Nm;
using perfboard::kicad::BoardFingerprint;
using perfboard::test_boards::TestBoard;
using namespace perfboard::kernel;
using namespace perfboard::model;

constexpr int k_placements = 100;
constexpr std::int64_t k_maxShiftNm = 5'000'000; // targets within ±5 mm of where the part is

// 1-20 unlocked parts, each moved within ±5 mm, on a random side, at a random angle: 90° steps, or odd
// angles when `isOdd`. Plain modulo on a seeded generator and our own shuffle (std::shuffle's order differs
// between standard libraries): the same everywhere.
std::vector<PartTarget> RandomTargets(const Board& model, std::mt19937_64& rng, const bool isOdd)
{
    constexpr std::array<std::int32_t, 4> k_square{0, 900, 1800, -900};
    constexpr std::array<std::int32_t, 5> k_odd{333, -1234, 450, 1, 1799};
    std::vector<std::uint32_t> free;
    for (std::uint32_t p = 0; p < model.PartCount(); ++p) {
        if (!model.IsLocked({p})) {
            free.push_back(p);
        }
    }
    for (std::size_t i = free.size(); i > 1; --i) { // Fisher-Yates
        std::swap(free[i - 1], free[rng() % i]);
    }
    free.resize(std::min<std::size_t>(free.size(), 1 + rng() % 20));
    std::vector<PartTarget> targets;
    for (const std::uint32_t p : free) {
        const auto shift = [&rng] {
            return Nm(static_cast<std::int64_t>(rng() % (2 * k_maxShiftNm + 1)) - k_maxShiftNm);
        };
        const Point at = model.GetPose({p}).anchor;
        const std::int32_t angle =
            isOdd ? k_odd.at(rng() % k_odd.size()) : k_square.at(rng() % k_square.size());
        targets.push_back({PartIndex{p}, {{at.x + shift(), at.y + shift()}, Ddeg(angle)}, rng() % 2 == 0});
    }
    return targets;
}

class ModelPlacementTest : public ::testing::TestWithParam<TestBoard>
{
};

// Exit check 4.
TEST_P(ModelPlacementTest, TargetPosesBecomeTheBoardsPosesAndTheJournalReplays)
{
    std::optional<JournalHeader> header;
    std::optional<Journal> journal;
    std::optional<BoardFingerprint> atEnd;
    std::int64_t committed = 0;
    std::int64_t padsChecked = 0;
    std::int64_t padsOffBy1Nm = 0;
    {
        Session session(GetParam().path, {"test", "test", false});
        std::mt19937_64 rng(4); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
        for (int i = 0; i < k_placements; ++i) {
            const bool isOdd = i % 20 == 7; // 5 of the 100 at odd angles
            const std::vector<PartTarget> targets = RandomTargets(session.GetModelConst(), rng, isOdd);
            const Transaction transaction = MakePlacementTransaction(session.GetModelConst(), targets);
            if (transaction.ops.empty()) {
                continue;
            }
            const Board before = session.GetModelConst();
            const ApplyResult result = session.Apply(transaction);
            ASSERT_TRUE(result.isCommitted)
                << "placement " << i << ": " << result.transactionError.value_or(ErrorInfo{}).message;
            ++committed;
            const auto fresh = session.BuildModelFromBoard();
            ASSERT_EQ(fresh.padMismatches, 0); // the fresh model's pad positions are KiCad's
            EXPECT_EQ(Digest(fresh.model), Digest(session.GetModelConst()));
            std::vector<bool> isTarget(before.PartCount(), false);
            for (const PartTarget& target : targets) {
                isTarget[target.part.value] = true;
            }
            for (std::uint32_t p = 0; p < before.PartCount(); ++p) { // every other part stayed where it was
                if (!isTarget[p]) {
                    EXPECT_EQ(fresh.model.GetPose({p}), before.GetPose({p})) << "placement " << i;
                    EXPECT_EQ(fresh.model.GetExactPoseConst({p}), before.GetExactPoseConst({p}))
                        << "placement " << i;
                    EXPECT_EQ(fresh.model.IsBottom({p}), before.IsBottom({p})) << "placement " << i;
                }
            }
            for (const PartTarget& target : targets) {
                EXPECT_EQ(fresh.model.GetPose(target.part), target.pose) << "placement " << i;
                EXPECT_EQ(fresh.model.IsBottom(target.part), target.isBottom) << "placement " << i;
                const PadIndex first = fresh.model.GetFirstPad(target.part);
                for (std::uint32_t k = 0; k < fresh.model.GetPadCount(target.part); ++k) {
                    const PadIndex pad{first.value + k};
                    const Point ours = ApplySearch(fresh.model.GetLibPosition(pad), target.pose);
                    const Point kicads = fresh.model.GetBoardPosition(pad);
                    const std::int64_t dx = std::abs((ours.x - kicads.x).GetValue());
                    const std::int64_t dy = std::abs((ours.y - kicads.y).GetValue());
                    ASSERT_LE(std::max(dx, dy), 1) << "placement " << i;
                    padsOffBy1Nm += std::max(dx, dy);
                    ++padsChecked;
                }
            }
        }
        header = session.GetHeaderConst();
        journal = session.GetJournalConst();
        atEnd = session.ComputeFingerprint();
    } // one board per process: the session is gone before the replay loads the board again
    const ReplayResult replay = Session::Replay(GetParam().path, *header, *journal);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.fingerprint, atEnd); // fingerprint_match
    EXPECT_EQ(committed, k_placements);   // every placement moved at least one part
    RecordProperty("committed", std::to_string(committed));
    RecordProperty("pads_checked", std::to_string(padsChecked));
    RecordProperty("pads_off_by_1nm", std::to_string(padsOffBy1Nm));
}

INSTANTIATE_TEST_SUITE_P(Corpus, ModelPlacementTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

} // namespace
