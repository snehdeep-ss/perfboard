// DrcMapping (M5-T8b): RunDrc's scope into the kernel's, and what a DRC covered into its CheckReport. The
// whole call over gRPC is ScopedDrcApiTest's (tests/integration/api); here the mapping alone, on a hand-made
// answer and a hand-made model board.

#include "perfboard/api/DrcMapping.hpp"

#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace perfboard;
namespace pb = engine::v2;

model::Point Mm(const double x, const double y)
{
    return {core::Nm(static_cast<std::int64_t>(x * 1e6)), core::Nm(static_cast<std::int64_t>(y * 1e6))};
}

// R1 and R2 with no courtyard of their own, two pads each, 1 mm apart (their estimated courtyards overlap);
// U1 far away with KiCad's courtyard.
model::Board ThreeParts()
{
    model::BoardBuilder builder({"N"});
    const auto add = [&builder](const std::string& refdes, const double x, const bool hasCourtyard) {
        model::PartInput part;
        part.id = "id-" + refdes;
        part.refdes = refdes;
        part.pose = {Mm(x, 0), 0.0, 1.0, 1.0};
        part.courtyard =
            hasCourtyard ? std::optional<model::Box>(model::Box{Mm(-1, -1), Mm(1, 1)}) : std::nullopt;
        const model::PartIndex index = builder.AddPart(part);
        for (const char* number :
             {"1", "2"}) { // two pads: B600 leaves a part of one pad and no courtyard out
            model::PadInput pad{index, Mm(0, 0), std::nullopt, model::Box{Mm(-1, -1), Mm(1, 1)}};
            pad.number = number;
            static_cast<void>(builder.AddPad(pad));
        }
    };
    add("R1", 10, false);
    add("R2", 11, false);
    add("U1", 50, true);
    return builder.Build();
}

TEST(DrcMappingTest, AFullScopeIsNoScopeAndAnItemsOrRegionScopeIsChecked)
{
    pb::RunDrcRequest request;
    auto scope = api::ToDrcScope(request);
    ASSERT_TRUE(std::holds_alternative<std::optional<kernel::DrcScope>>(scope));
    EXPECT_FALSE(std::get<std::optional<kernel::DrcScope>>(scope).has_value()); // unset: full
    request.set_full(true);
    EXPECT_FALSE(std::get<std::optional<kernel::DrcScope>>(api::ToDrcScope(request)).has_value());

    request.mutable_items()->add_items()->set_refdes("U5");
    request.mutable_items()->add_items()->set_uuid("abc");
    scope = api::ToDrcScope(request);
    const std::optional<kernel::DrcScope> named = std::get<std::optional<kernel::DrcScope>>(scope);
    ASSERT_TRUE(named.has_value());
    const kernel::DrcScope items = named.value_or(kernel::DrcScope{});
    EXPECT_EQ(items.kind, kernel::DrcScope::Kind::k_Items);
    ASSERT_EQ(items.items.size(), 2U);
    EXPECT_EQ(items.items[0], (kernel::ItemRef{.kind = kernel::ItemRef::Kind::k_Refdes, .value = "U5"}));
    EXPECT_EQ(items.items[1], (kernel::ItemRef{.kind = kernel::ItemRef::Kind::k_Uuid, .value = "abc"}));

    request.mutable_region()->mutable_min()->set_x_nm(-5);
    request.mutable_region()->mutable_max()->set_x_nm(7);
    request.mutable_region()->mutable_max()->set_y_nm(3);
    const std::optional<kernel::DrcScope> asked =
        std::get<std::optional<kernel::DrcScope>>(api::ToDrcScope(request));
    ASSERT_TRUE(asked.has_value());
    const kernel::DrcScope region = asked.value_or(kernel::DrcScope{});
    EXPECT_EQ(region.kind, kernel::DrcScope::Kind::k_Region);
    EXPECT_EQ(region.region, (model::Box{{core::Nm(-5), core::Nm(0)}, {core::Nm(7), core::Nm(3)}}));
}

TEST(DrcMappingTest, AScopeWithNoItemAnEmptyRefOrAnUpsideDownRegionIsRefused)
{
    pb::RunDrcRequest none;
    none.mutable_items();
    EXPECT_EQ(std::get<kernel::ErrorInfo>(api::ToDrcScope(none)).code, api::error_code::k_emptyQuery);
    pb::RunDrcRequest unset;
    unset.mutable_items()->add_items();
    EXPECT_EQ(std::get<kernel::ErrorInfo>(api::ToDrcScope(unset)).code, api::error_code::k_emptyRef);
    pb::RunDrcRequest upsideDown;
    upsideDown.mutable_region()->mutable_min()->set_y_nm(1);
    EXPECT_EQ(std::get<kernel::ErrorInfo>(api::ToDrcScope(upsideDown)).code, api::error_code::k_badRegion);
}

// Every reason reaches the client as its own enum value and in words.
TEST(DrcMappingTest, AScopedReportSaysWhatItCheckedAndWhatNotWithEachReason)
{
    const model::Board board = ThreeParts();
    kernel::ScopedDrcAnswer answer;
    answer.check.checkedTypes = {"clearance", "courtyards_overlap", "footprint_filters_mismatch"};
    answer.check.typesNotChecked = {
        {.type = "copper_edge_clearance", .reason = kicad::NotCheckedReason::k_BoardEdgeMoved},
        {.type = "isolated_copper", .reason = kicad::NotCheckedReason::k_PendingRefill},
        {.type = "length_out_of_range", .reason = kicad::NotCheckedReason::k_FromToRule},
        {.type = "skew_out_of_range", .reason = kicad::NotCheckedReason::k_RulesUnreadable},
        {.type = "schematic_parity", .reason = kicad::NotCheckedReason::k_NeedsSchematic},
        {.type = "solder_mask_bridge", .reason = kicad::NotCheckedReason::k_FullDrcOnly},
        {.type = "track_width", .reason = kicad::NotCheckedReason::k_NotShownYet}};
    answer.check.drc.ignoredTypes = {"footprint_filters_mismatch"};
    answer.check.placeScope = {"a", "b"};
    answer.scopePartIds = {"id-R2", "id-R1"};

    const pb::CheckReport report =
        api::ToScopedReport(answer, pb::CHECK_SCOPE_ITEMS, board, 0, /* areFillsStale */ false);
    EXPECT_EQ(report.scope(), pb::CHECK_SCOPE_ITEMS);
    // A type the board ignores is a disabled rule, not a checked one.
    EXPECT_EQ(std::vector<std::string>(report.checked_types().begin(), report.checked_types().end()),
              (std::vector<std::string>{"clearance", "courtyards_overlap"}));
    ASSERT_EQ(report.types_not_checked_size(), 7);
    // M5-T11: a type the proof hasn't shown yet is full DRC only for the client, with its own words.
    const std::vector<pb::NotCheckedReason> reasons{
        pb::NOT_CHECKED_REASON_BOARD_EDGE,      pb::NOT_CHECKED_REASON_PENDING_REFILL,
        pb::NOT_CHECKED_REASON_FROM_TO_RULE,    pb::NOT_CHECKED_REASON_RULES_UNREADABLE,
        pb::NOT_CHECKED_REASON_NEEDS_SCHEMATIC, pb::NOT_CHECKED_REASON_FULL_DRC_ONLY,
        pb::NOT_CHECKED_REASON_FULL_DRC_ONLY};
    for (int i = 0; i < report.types_not_checked_size(); ++i) {
        EXPECT_EQ(report.types_not_checked(i).type(),
                  answer.check.typesNotChecked[static_cast<std::size_t>(i)].type);
        EXPECT_EQ(report.types_not_checked(i).reason(), reasons[static_cast<std::size_t>(i)]);
        EXPECT_FALSE(report.types_not_checked(i).why().empty());
    }
    EXPECT_NE(report.types_not_checked(0).why().find("board edge"), std::string::npos);
    EXPECT_NE(report.types_not_checked(2).why().find("fromTo()"), std::string::npos);
    EXPECT_NE(report.types_not_checked(3).why().find("rules file"), std::string::npos);
    EXPECT_NE(report.types_not_checked(6).why().find("proof has not shown"), std::string::npos);
    EXPECT_EQ(std::vector<std::string>(report.scope_parts().begin(), report.scope_parts().end()),
              (std::vector<std::string>{"R1", "R2"}));
    EXPECT_TRUE(report.pour_findings_not_checked());
    EXPECT_EQ(report.place_view_items(), 2);
    EXPECT_EQ(report.estimated_count(), 1); // R1 on R2, both in the scope: the pair once
    EXPECT_EQ(report.findings_size(), 0);
    EXPECT_EQ(report.errors(), 0);
    EXPECT_EQ(report.warnings(), 0);
}

TEST(DrcMappingTest, AFullReportChecksEveryTypeButTheDisabledAndListsEveryEstimatedOverlap)
{
    const model::Board board = ThreeParts();
    kicad::BoardInspector::DrcResult result;
    result.ignoredTypes = {"silk_overlap"};
    const std::vector<std::string> all{"clearance", "silk_overlap", "unconnected_items"};
    const pb::CheckReport report = api::ToFullReport(result, {.allTypes = all, .schematicTypes = {}}, board,
                                                     0, /* areFillsStale */ false);
    EXPECT_EQ(report.scope(), pb::CHECK_SCOPE_FULL);
    EXPECT_EQ(std::vector<std::string>(report.checked_types().begin(), report.checked_types().end()),
              (std::vector<std::string>{"clearance", "unconnected_items"}));
    EXPECT_EQ(report.types_not_checked_size(), 0);
    EXPECT_FALSE(report.pour_findings_not_checked());
    EXPECT_EQ(report.scope_parts_size(), 0);
    ASSERT_EQ(report.estimated_findings_size(), 1);
    const pb::Finding& overlap = report.estimated_findings(0);
    EXPECT_EQ(overlap.id(), "est-1");
    EXPECT_EQ(overlap.checker(), "model");
    EXPECT_EQ(overlap.type(), "estimated_courtyards_overlap");
    EXPECT_EQ(overlap.severity(), pb::Finding::SEVERITY_WARNING);
    ASSERT_EQ(overlap.items_size(), 2);
    EXPECT_EQ(overlap.items(0).refdes(), "R1");
    EXPECT_EQ(overlap.items(1).refdes(), "R2");
    EXPECT_EQ(overlap.nets_size(), 2);
    EXPECT_NE(overlap.message().find("not a KiCad rule"), std::string::npos) << overlap.message();
    // Estimated boxes 8.75..11.25 and 9.75..12.25 mm: 1.5 x 2.5 mm shared, centred at (10.5, 0).
    EXPECT_DOUBLE_EQ(overlap.value(), 3.75);
    EXPECT_EQ(overlap.location().x_nm(), 10'500'000);
    EXPECT_EQ(overlap.location().y_nm(), 0);
    EXPECT_EQ(report.errors(), 0); // never an error, never counted
    EXPECT_EQ(report.warnings(), 0);
    EXPECT_EQ(report.counts_size(), 0);

    // A board with no part has no overlap.
    const pb::CheckReport none =
        api::ToFullReport(result, {.allTypes = {}, .schematicTypes = {}}, model::BoardBuilder({}).Build(), 0,
                          /* areFillsStale */ false);
    EXPECT_EQ(none.estimated_count(), 0);
}

// M5-T8b's review: the schematic parity check never runs (no schematic), so a full report never lists its
// types as checked; every type is in exactly one place (checked, disabled by the board, not checked with a
// reason).
TEST(DrcMappingTest, AFullReportPutsEveryTypeInExactlyOnePlaceAndNoParityTypeAsChecked)
{
    const model::Board board = ThreeParts();
    kicad::BoardInspector::DrcResult result;
    result.ignoredTypes = {"footprint_filters_mismatch", "silk_overlap"};
    const std::vector<std::string> all{"clearance", "footprint_filters_mismatch", "net_conflict",
                                       "silk_overlap", "unconnected_items"};
    const std::vector<std::string> parity{"footprint_filters_mismatch", "net_conflict"};
    const pb::CheckReport report = api::ToFullReport(result, {.allTypes = all, .schematicTypes = parity},
                                                     board, 0, /* areFillsStale */ false);
    EXPECT_EQ(std::vector<std::string>(report.checked_types().begin(), report.checked_types().end()),
              (std::vector<std::string>{"clearance", "unconnected_items"}));
    ASSERT_EQ(report.types_not_checked_size(), 1);
    EXPECT_EQ(report.types_not_checked(0).type(), "net_conflict");
    EXPECT_EQ(report.types_not_checked(0).reason(), pb::NOT_CHECKED_REASON_NEEDS_SCHEMATIC);
    EXPECT_NE(report.types_not_checked(0).why().find("schematic"), std::string::npos);
    std::multiset<std::string> places(report.checked_types().begin(), report.checked_types().end());
    places.insert(report.disabled_rules().begin(), report.disabled_rules().end());
    for (const pb::TypeNotChecked& type : report.types_not_checked()) {
        places.insert(type.type());
    }
    EXPECT_EQ(std::vector<std::string>(places.begin(), places.end()), all); // each once, none left out
}

// M5-T10 (the review's must-fix 1): ops, scoped_drc and refill_zones in one Apply. The check is of the ops'
// revision, made on its stale pours; the answer says that revision and those pours, not the refill's fresh
// ones (ApplyResult.pours), and the refill is in the answer too.
TEST(DrcMappingTest, AnEditCheckBeforeARefillInTheSameCallKeepsItsOwnRevisionAndPours)
{
    kernel::ApplyResult result;
    result.isCommitted = true;
    result.newRevision = 6;
    result.pours = {.hasPours = true, .filledAtRevision = 6, .staleSince = std::nullopt};
    result.refill = kernel::RefillReport{};
    kernel::EditCheck check;
    check.revision = 5;
    check.pours = {.hasPours = true, .filledAtRevision = 0, .staleSince = 5};
    check.findings.hasBase = true;
    result.check = check;
    pb::ApplyResult out = api::ToProto(result);
    api::AddEditCheck(result, true, ThreeParts(), out);
    EXPECT_TRUE(out.check().checked());
    EXPECT_EQ(out.check().revision(), 5U);
    EXPECT_TRUE(out.check().report().pours().stale());
    EXPECT_EQ(out.check().report().pours().stale_since_revision(), 5U);
    EXPECT_TRUE(out.check().has_base()); // about the ops' edit; the refill then reset the kept findings
    EXPECT_TRUE(out.has_refill());
    EXPECT_FALSE(out.pours().stale());
    EXPECT_EQ(out.new_revision(), 6U);
}

} // namespace
