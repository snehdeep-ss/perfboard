// M5-T8b: the scoped DRC of parts named (Session::RunScopedDrc(const DrcScope&), RunDrc's items and region
// scope), judged by a full DRC with the judge's own code (ScopedDrcJudge: every field, unconnected items per
// net, the scoped findings in the full DRC too).
//
// 1. One-Air-Max's U5, at load and after U5 is put on U2: the scoped findings equal the full DRC's findings
//    that name U5, less the types the answer lists as not checked and the findings that name a pour.
// 2. A region round U5: the same, for every part whose box meets it.
// 3. What a scope can't name: a via (UNSUPPORTED_SCOPE, its hint says "later": B262), a net (the same), a
// pour
//    or a group (REF_KIND_NOT_ALLOWED), a refdes or ID the board hasn't (UNKNOWN_REF), a region no part meets
//    (EMPTY_SCOPE), more than Session::k_maxScopeParts parts (SCOPE_TOO_BIG). A pad's ID names its part; a
//    refdes and a part's ID name it once.
// 4. A check reads only: the fingerprint is unchanged, and checks on and off give the same next drawn ID,
// also
//    with IDs of the right length that Boost's parser refuses (KiCad would draw a random ID for them: B447).
// 5. (long) The estimated courtyard overlaps every DRC report carries, at load on every corpus board: how
// many,
//    before and after B600's rule (M5-T13), and how long finding them takes (printed; M5-T8b's review).
//
// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcJudge.hpp"
#include "ScopedDrcOracle.hpp"
#include "TestBoards.hpp"
#include "perfboard/analysis/EstimatedOverlaps.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"
#include "perfboard/model/Overlap.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::oracle {
namespace {

using kernel::DrcScope;
using kernel::ItemRef;
using kernel::ScopedDrcAnswer;
using kernel::Session;

kernel::SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

std::filesystem::path OneAirMax()
{
    return test_boards::FindTestBoard("One-Air-Max").path;
}

kicad::FootprintInfo Part(const Session& session, const std::string& refdes)
{
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto found = std::ranges::find(parts, refdes, &kicad::FootprintInfo::refdes);
    if (found == parts.end()) {
        throw std::runtime_error("the board has no " + refdes);
    }
    return *found;
}

DrcScope Items(std::vector<ItemRef> items)
{
    return {.kind = DrcScope::Kind::k_Items, .items = std::move(items), .region = {}};
}

ItemRef Refdes(const std::string& refdes)
{
    return {.kind = ItemRef::Kind::k_Refdes, .value = refdes};
}

ItemRef Uuid(const std::string& id)
{
    return {.kind = ItemRef::Kind::k_Uuid, .value = id};
}

// Puts `refdes`'s anchor on `onto`'s: their courtyards and copper meet.
void PutOn(Session& session, const std::string& refdes, const std::string& onto)
{
    const kicad::FootprintInfo part = Part(session, refdes);
    kernel::PlaceAt place;
    place.item = Uuid(part.id);
    place.position = Part(session, onto).placement.anchor;
    place.rotation = part.placement.angle;
    kernel::Transaction transaction;
    transaction.intent = "test: put " + refdes + " on " + onto;
    transaction.ops.push_back({.opId = "put", .rationale = {}, .sources = {}, .kind = place});
    ASSERT_TRUE(session.Apply(transaction).isCommitted) << refdes;
}

// The answer, judged by a full DRC now with the parts' refdes as the scope: no difference, no scoped finding
// the full DRC lacks, unconnected items equal per net. Returns how many findings were compared.
std::int64_t ExpectSameAsFullDrc(Session& session, const ScopedDrcAnswer& answer,
                                 const std::set<std::string>& refdes)
{
    EXPECT_FALSE(answer.error.has_value()) << answer.error.value_or(kernel::ErrorInfo{}).message;
    EXPECT_TRUE(answer.check.drc.failure.empty()) << answer.check.drc.failure;
    const DrcResult full = session.RunDrc();
    EXPECT_TRUE(full.failure.empty()) << full.failure;
    // A check of parts names no re-netted item, and keeps no dangling track it doesn't name.
    const EditScope scope{.parts = refdes,
                          .reNetted = {},
                          .dangling = {},
                          .place = {answer.check.placeScope.begin(), answer.check.placeScope.end()}};
    const Judgement judgement = JudgeScoped(session, scope, answer.check, full);
    for (const LineDifference& difference : judgement.differences) {
        ADD_FAILURE() << (difference.isInFullOnly ? "missed: " : "not in the full DRC: ") << difference.line;
    }
    for (const std::string& line : judgement.outsideNotInFull) {
        ADD_FAILURE() << "a scoped finding the full DRC hasn't: " << line;
    }
    EXPECT_TRUE(judgement.isUnconnectedEqual);
    // Every scoped finding names a part of the scope, or is unconnected on one of its nets.
    const std::set<std::string> nets(answer.check.touchedNets.begin(), answer.check.touchedNets.end());
    for (const Finding& finding : answer.check.drc.violations) {
        const bool isNamed = std::ranges::any_of(finding.items, [&](const auto& item) {
            return refdes.contains(item.refdes) || scope.place.contains(item.id);
        });
        const bool isOnNet = finding.type == "unconnected_items" && !finding.items.empty() &&
                             nets.contains(finding.items.front().net);
        EXPECT_TRUE(isNamed || isOnNet) << FindingLine(finding);
    }
    // What it lists covers every type KiCad has, each once.
    std::vector<std::string> listed = answer.check.checkedTypes;
    for (const kicad::TypeNotChecked& type : answer.check.typesNotChecked) {
        listed.push_back(type.type);
    }
    std::ranges::sort(listed);
    EXPECT_EQ(listed, session.GetDrcTypesConst());
    EXPECT_FALSE(answer.check.typesNotChecked.empty());
    return std::accumulate(judgement.comparedByType.begin(), judgement.comparedByType.end(), std::int64_t{0},
                           [](const std::int64_t sum, const auto& type) { return sum + type.second; });
}

TEST(ScopedDrcScopeTest, OneAirMaxU5EqualsTheFullDrcsFindingsThatNameIt)
{
    Session session(OneAirMax(), Options());
    const std::string u5 = Part(session, "U5").id;
    const kicad::BoardFingerprint loaded = session.ComputeFingerprint();
    const ScopedDrcAnswer atLoad = session.RunScopedDrc(Items({Refdes("U5")}));
    EXPECT_EQ(atLoad.scopePartIds, std::vector<std::string>{u5});
    EXPECT_EQ(session.ComputeFingerprint(), loaded); // it reads only
    const std::int64_t comparedAtLoad = ExpectSameAsFullDrc(session, atLoad, {"U5"});

    PutOn(session, "U5", "U2");
    const ScopedDrcAnswer put = session.RunScopedDrc(Items({Refdes("U5")}));
    EXPECT_EQ(put.revision, 1U);
    const std::int64_t comparedPut = ExpectSameAsFullDrc(session, put, {"U5"});
    EXPECT_GT(comparedPut, 0) << "U5 on U2 gave nothing to compare: the test would pass on its own";
    std::cout << std::format("[ scope ] One-Air-Max U5: {} findings compared at load, {} with U5 on U2; {} "
                             "types checked, {} not\n",
                             comparedAtLoad, comparedPut, put.check.checkedTypes.size(),
                             put.check.typesNotChecked.size());
}

TEST(ScopedDrcScopeTest, ARegionChecksEveryPartWhoseBoxMeetsIt)
{
    Session session(OneAirMax(), Options());
    PutOn(session, "U5", "U2");
    const kicad::PointNm at = Part(session, "U5").placement.anchor;
    const core::Nm half(1'000'000);
    const DrcScope region{.kind = DrcScope::Kind::k_Region,
                          .items = {},
                          .region = {{at.x - half, at.y - half}, {at.x + half, at.y + half}}};
    const ScopedDrcAnswer answer = session.RunScopedDrc(region);
    ASSERT_FALSE(answer.error.has_value()) << answer.error.value_or(kernel::ErrorInfo{}).message;
    std::set<std::string> refdes;
    for (const kicad::FootprintInfo& part : session.ListFootprints()) {
        if (std::ranges::binary_search(answer.scopePartIds, part.id)) {
            refdes.insert(part.refdes);
        }
    }
    EXPECT_EQ(refdes.size(), answer.scopePartIds.size()) << "a refdes twice: the judge names parts by refdes";
    EXPECT_TRUE(refdes.contains("U5"));
    EXPECT_TRUE(refdes.contains("U2"));
    EXPECT_GT(ExpectSameAsFullDrc(session, answer, refdes), 0);
}

TEST(ScopedDrcScopeTest, WhatAScopeCantNameIsRefused)
{
    Session session(OneAirMax(), Options());
    const DrcResult full = session.RunDrc();
    ASSERT_TRUE(full.failure.empty()) << full.failure;
    // A via: a drill finding names one item, with no part (One-Air-Max's vias are below the board's drill).
    std::string via;
    std::string pad; // an item of a part that isn't the part itself
    const std::string u5 = Part(session, "U5").id;
    std::set<std::string> partIds;
    for (const kicad::FootprintInfo& part : session.ListFootprints()) {
        partIds.insert(part.id);
    }
    for (const Finding& finding : full.violations) {
        for (const auto& item : finding.items) {
            if (via.empty() && finding.type == "drill_out_of_range" && item.refdes.empty() &&
                !session.GetPourIdsConst().contains(item.id)) {
                via = item.id;
            }
            if (pad.empty() && !item.refdes.empty() && !partIds.contains(item.id)) {
                pad = item.id;
            }
        }
    }
    ASSERT_FALSE(via.empty());
    ASSERT_FALSE(pad.empty());
    const auto refusal = [&session](const DrcScope& scope) {
        return session.RunScopedDrc(scope).error.value_or(kernel::ErrorInfo{});
    };
    const kernel::ErrorInfo onVia = refusal(Items({Uuid(via)}));
    EXPECT_EQ(onVia.code, kernel::error_code::k_unsupportedScope);
    EXPECT_NE(onVia.hint.find("later"), std::string::npos) << onVia.hint;
    const kernel::ErrorInfo onNet = refusal(Items({{.kind = ItemRef::Kind::k_Net, .value = "GND"}}));
    EXPECT_EQ(onNet.code, kernel::error_code::k_unsupportedScope);
    EXPECT_NE(onNet.hint.find("later"), std::string::npos) << onNet.hint;
    EXPECT_EQ(refusal(Items({Uuid(*session.GetPourIdsConst().begin())})).code,
              kernel::error_code::k_refKindNotAllowed);
    EXPECT_EQ(refusal(Items({{.kind = ItemRef::Kind::k_Group, .value = "power"}})).code,
              kernel::error_code::k_refKindNotAllowed);
    EXPECT_EQ(refusal(Items({Refdes("U999")})).code, kernel::error_code::k_unknownRef);
    EXPECT_EQ(refusal(Items({Uuid("not-an-id")})).code, kernel::error_code::k_unknownRef);
    EXPECT_EQ(refusal(Items({Uuid("00000000-0000-0000-0000-000000000001")})).code,
              kernel::error_code::k_unknownRef);
    const DrcScope farAway{.kind = DrcScope::Kind::k_Region,
                           .items = {},
                           .region = {{core::Nm(-900'000'000), core::Nm(-900'000'000)},
                                      {core::Nm(-899'000'000), core::Nm(-899'000'000)}}};
    EXPECT_EQ(refusal(farAway).code, kernel::error_code::k_emptyScope);
    // One-Air-Max has 210 parts: the whole board is past the cap; the cap itself is taken.
    const DrcScope everything{.kind = DrcScope::Kind::k_Region,
                              .items = {},
                              .region = {{core::Nm(-900'000'000), core::Nm(-900'000'000)},
                                         {core::Nm(900'000'000), core::Nm(900'000'000)}}};
    EXPECT_EQ(refusal(everything).code, kernel::error_code::k_scopeTooBig);
    std::vector<ItemRef> most;
    most.reserve(Session::k_maxScopeParts);
    for (const kicad::FootprintInfo& part : session.ListFootprints()) {
        if (most.size() < Session::k_maxScopeParts) {
            most.push_back(Uuid(part.id));
        }
    }
    EXPECT_FALSE(session.RunScopedDrc(Items(most)).error.has_value());

    // A pad names its part; the part named three ways is checked once.
    const ScopedDrcAnswer named = session.RunScopedDrc(Items({Uuid(pad), Refdes("U5"), Uuid(u5)}));
    ASSERT_FALSE(named.error.has_value());
    EXPECT_TRUE(std::ranges::binary_search(named.scopePartIds, u5));
    EXPECT_LE(named.scopePartIds.size(), 2U);
}

// A check of parts draws no KiCad ID on the board thread (B447), also for a malformed ID (KiCad would make a
// random one of it): the next drawn ID after the same edit is the same with checks or without.
TEST(ScopedDrcScopeTest, ChecksOfPartsDrawNoKicadId)
{
    const auto nextIdAfter = [](const bool withChecks) {
        Session session(test_boards::FindTestBoard("ecc83-pp").path, Options());
        if (withChecks) {
            for (const std::string_view refdes : {"C1", "R1", "U1"}) {
                EXPECT_FALSE(session.RunScopedDrc(Items({Refdes(std::string(refdes))})).error.has_value());
            }
            // Each is refused before KiCad sees it: too short; 36 characters KIID::SniffTest takes but
            // Boost's parser refuses (all dashes, all hex digits, dashes in other places).
            for (const std::string& malformed :
                 {std::string("not-an-id"), std::string(36, '-'), std::string(36, 'a'),
                  std::string("0123456-789ab-cdef-0123-456789abcdef")}) {
                EXPECT_EQ(
                    session.RunScopedDrc(Items({Uuid(malformed)})).error.value_or(kernel::ErrorInfo{}).code,
                    kernel::error_code::k_unknownRef)
                    << malformed;
            }
        }
        PutOn(session, "C1", "C2");
        return kicad::DrawKicadItemId();
    };
    EXPECT_EQ(nextIdAfter(true), nextIdAfter(false));
}

// The estimated overlaps as M5-T8b found them, before B600's rule: every pair on one side whose courtyard
// boxes share area, at least one of them estimated, each pair once. For the table only.
std::int64_t CountOverlapsWithEveryEstimate(const model::Board& model)
{
    std::int64_t count = 0;
    for (std::uint32_t a = 0; a < model.PartCount(); ++a) {
        for (std::uint32_t b = a + 1; b < model.PartCount(); ++b) {
            const model::PartIndex first{a};
            const model::PartIndex second{b};
            if ((model.IsCourtyardEstimated(first) || model.IsCourtyardEstimated(second)) &&
                model.IsBottom(first) == model.IsBottom(second) &&
                model::OverlapAreaNm2(model::CourtyardBox(model, first), model::CourtyardBox(model, second)) >
                    0) {
                ++count;
            }
        }
    }
    return count;
}

// M5-T8b's review, M5-T13 (B600): is the estimated-overlap warning noisy on real boards? Every corpus board
// as loaded: how many parts have an estimated courtyard and how many of them B600's rule leaves out (no pad,
// or one plated through pad), the overlaps every full report's estimated_count gives, the same count before
// the rule, and the time (shown, never judged). It fails if the rule adds an overlap, or an estimate can't be
// made.
TEST(ScopedDrcScopeLong, EstimatedOverlapsAtLoad)
{
    const std::vector<test_boards::TestBoard> boards =
        test_boards::LoadTestBoards({"core", "extended", "stress", "edge"});
    for (const test_boards::TestBoard& board : boards) {
        const Session session(board.path, Options());
        const model::Board& model = session.GetModelConst();
        const auto start = std::chrono::steady_clock::now();
        const std::vector<analysis::EstimatedOverlap> overlaps = analysis::FindEstimatedOverlaps(model);
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::int64_t estimated = 0;
        std::int64_t leftOut = 0;
        for (std::uint32_t part = 0; part < model.PartCount(); ++part) {
            const bool isEstimated = model.IsCourtyardEstimated(model::PartIndex{part});
            estimated += isEstimated ? 1 : 0;
            leftOut += analysis::IsLeftOutOfEstimatedOverlaps(model, model::PartIndex{part}) ? 1 : 0;
        }
        const std::int64_t before = CountOverlapsWithEveryEstimate(model);
        std::cout << std::format("[ estimated ] {}: {} parts, {} with an estimated courtyard ({} left out by "
                                 "B600's rule), overlaps {} (before B600's rule {}), {:.2f} ms\n",
                                 board.path.stem().string(), model.PartCount(), estimated, leftOut,
                                 overlaps.size(), before, ms);
        EXPECT_LE(static_cast<std::int64_t>(overlaps.size()), before) << board.path.stem().string();
    }
}

} // namespace
} // namespace perfboard::oracle
