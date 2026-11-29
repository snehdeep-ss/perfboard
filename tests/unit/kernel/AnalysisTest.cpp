// kernel Analysis (M5-T18): the ask's scope resolved on the model (a group or a region name refused, every
// unknown name named), only the analyses asked for run, the too-thin check's pads read only with currents,
// and the head's revision, pours, fills' age and stackup carried into the answer. The analyses' own answers
// and the scope rules are the analysis library's tests (PowerLoopsTest, ReturnPathTest, TooThinTest,
// AnalysisScopeTest); the same through KiCad and the session, SessionAnalyzeTest.

#include "perfboard/kernel/Analysis.hpp"

#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/CopperBuilder.hpp"

#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

namespace {

// The value of an optional the test has asserted is there (a throw fails the test if it isn't).
template <typename T> const T& Have(const std::optional<T>& value)
{
    if (!value) {
        throw std::logic_error("the test expected a value here");
    }
    return *value;
}

using namespace perfboard;
using kernel::AnalysisAsk;
using kernel::AnalysisKind;

model::Point Mm(const double x, const double y)
{
    return {core::Nm(std::llround(x * 1e6)), core::Nm(std::llround(y * 1e6))};
}

// A buck U1 (VIN, GND, SW) with its coil L1 and input capacitor C1, as AnalysisScopeTest's board.
model::Board Buck()
{
    model::BoardBuilder builder({"VIN", "GND", "SW", "VOUT"});
    int next = 0;
    const auto add = [&](const std::string& refdes, const model::Point at,
                         const std::vector<std::tuple<double, std::uint32_t, std::string>>& pins) {
        model::PartInput part;
        part.id = "00000000-0000-0000-0000-00000000000" + std::to_string(next++);
        part.refdes = refdes;
        part.pose = {at, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{Mm(-2, -1), Mm(2, 1)};
        const model::PartIndex index = builder.AddPart(part);
        int number = 1;
        for (const auto& [dx, net, name] : pins) {
            model::PadInput pad{index, Mm(dx, 0), model::NetIndex{net}, std::nullopt};
            pad.pinName = name;
            pad.number = std::to_string(number++);
            static_cast<void>(builder.AddPad(pad));
        }
    };
    add("U1", Mm(10, 10), {{-1, 0, "VIN"}, {0, 1, "GND"}, {1, 2, "SW"}});
    add("L1", Mm(15, 10), {{-1, 2, "1"}, {1, 3, "2"}});
    add("C1", Mm(10, 13), {{-0.5, 0, "1"}, {0.5, 1, "2"}});
    builder.SetOutlineBox(model::Box{Mm(0, 0), Mm(30, 30)});
    return builder.Build();
}

model::Copper Tracks(const bool areFillsStale)
{
    model::CopperBuilder builder(4);
    builder.SetStackup(
        {{{0, "F.Cu", core::Nm(35'000), core::Nm(1'500'000)}, {2, "B.Cu", core::Nm(35'000), core::Nm(0)}},
         true,
         "the board has no stackup of its own"});
    builder.AddSegment({Mm(11, 10), Mm(14, 10), core::Nm(500'000), 0, model::NetIndex{2}});
    builder.SetFillsStale(areFillsStale);
    return builder.Build();
}

kernel::ItemRef Ref(const kernel::ItemRef::Kind kind, std::string value)
{
    return {kind, std::move(value)};
}

TEST(AnalysisTest, AScopeNamesPartsAndNetsOnly)
{
    const model::Board board = Buck();
    AnalysisAsk ask;
    ask.scope = AnalysisAsk::Scope::k_Items;
    ask.items = {Ref(kernel::ItemRef::Kind::k_Refdes, "U1"), Ref(kernel::ItemRef::Kind::k_Group, "buck")};
    const auto group = kernel::ResolveAnalysisScope(board, ask);
    ASSERT_TRUE(std::holds_alternative<kernel::ErrorInfo>(group));
    EXPECT_EQ(std::get<kernel::ErrorInfo>(group).code, kernel::error_code::k_refKindNotAllowed);

    ask.items = {Ref(kernel::ItemRef::Kind::k_Refdes, "U9"), Ref(kernel::ItemRef::Kind::k_Net, "SW"),
                 Ref(kernel::ItemRef::Kind::k_Net, "NOPE")};
    const auto unknown = kernel::ResolveAnalysisScope(board, ask);
    ASSERT_TRUE(std::holds_alternative<kernel::ErrorInfo>(unknown));
    EXPECT_EQ(std::get<kernel::ErrorInfo>(unknown).code, kernel::error_code::k_unknownRef);
    EXPECT_NE(std::get<kernel::ErrorInfo>(unknown).message.find("U9, NOPE"), std::string::npos)
        << std::get<kernel::ErrorInfo>(unknown).message;

    ask.items = {Ref(kernel::ItemRef::Kind::k_Refdes, "L1"), Ref(kernel::ItemRef::Kind::k_Net, "SW")};
    const auto named = kernel::ResolveAnalysisScope(board, ask);
    ASSERT_TRUE(std::holds_alternative<analysis::AnalysisScope>(named));
    EXPECT_EQ(std::get<analysis::AnalysisScope>(named).parts, std::vector<std::uint32_t>{1});
    EXPECT_EQ(std::get<analysis::AnalysisScope>(named).nets, std::vector<std::uint32_t>{2});
}

TEST(AnalysisTest, OnlyWhatIsAskedRunsWithTheHeadsFacts)
{
    const model::Board board = Buck();
    const model::Copper copper = Tracks(true);
    kernel::PourAge pours;
    pours.hasPours = true;
    pours.staleSince = 3;
    const kernel::AnalysisHead at{.revision = 4, .pours = pours};
    AnalysisAsk ask;
    ask.kinds = {AnalysisKind::k_PowerLoops};
    const kernel::AnalysisAnswer loops = kernel::RunAnalyses(board, board, copper, nullptr, at, ask, {});
    ASSERT_TRUE(loops.powerLoops.has_value());
    EXPECT_FALSE(loops.returnPath.has_value());
    EXPECT_FALSE(loops.tooThin.has_value());
    EXPECT_EQ(Have(loops.powerLoops).loops.hotSpecs.size(), 1U);
    EXPECT_EQ(loops.revision, 4U);
    EXPECT_EQ(loops.pours, pours);
    EXPECT_TRUE(loops.areFillsStale);
    EXPECT_TRUE(loops.isStackupAssumed);
    EXPECT_EQ(loops.whyStackupAssumed, "the board has no stackup of its own");

    // The too-thin check with no current: every net with tracks named, nothing judged; its switch node's
    // routed length from the loops.
    ask.kinds = {AnalysisKind::k_TooThin};
    EXPECT_FALSE(kernel::NeedsPadCopper(ask));
    const kernel::AnalysisAnswer thin = kernel::RunAnalyses(board, board, copper, nullptr, at, ask, {});
    ASSERT_TRUE(thin.tooThin.has_value());
    EXPECT_FALSE(thin.powerLoops.has_value());
    EXPECT_TRUE(Have(thin.tooThin).result.checks.empty());
    EXPECT_EQ(Have(thin.tooThin).result.netsWithNoCurrent, std::vector<model::NetIndex>{model::NetIndex{2}});
    ASSERT_EQ(Have(thin.tooThin).switchNodes.size(), 1U);
    EXPECT_EQ(Have(thin.tooThin).switchNodes[0].trackLengthNm, core::Nm(3'000'000));
    ask.currents.push_back({"SW", {}, {}});
    EXPECT_TRUE(kernel::NeedsPadCopper(ask));
    ask.kinds = {AnalysisKind::k_ReturnPath};
    EXPECT_FALSE(kernel::NeedsPadCopper(ask));
}

} // namespace
