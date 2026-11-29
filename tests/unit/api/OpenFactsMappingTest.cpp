// L1-T4: the open's facts into OpenFacts (api::ToProto): BGA-class parts named as the views name them and
// sorted in natural order (IC5 before IC13), and a read that failed (api::OpenFactsNotRead). L1-F3: the
// parts, tracks, arcs and vias whose ID is not their own, each kind as itself, in the facts' order; and which
// refusal at load reads as shared IDs. The whole open over gRPC is SessionsTest's (tests/integration/api).

#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard;
namespace pb = engine::v2;

// Three parts, IC14, IC5 and IC13, in that order; nothing else matters here.
model::Board ThreeChips()
{
    model::BoardBuilder builder({"N"});
    std::int64_t x = 0;
    for (const char* refdes : {"IC14", "IC5", "IC13"}) {
        model::PartInput part;
        part.id = std::string("id-") + refdes;
        part.refdes = refdes;
        part.pose = {{core::Nm(x), core::Nm(0)}, 0.0, 1.0, 1.0};
        part.courtyard = model::Box{{core::Nm(-1'000'000), core::Nm(-1'000'000)},
                                    {core::Nm(1'000'000), core::Nm(1'000'000)}};
        static_cast<void>(builder.AddPart(part));
        x += 10'000'000;
    }
    return builder.Build();
}

TEST(OpenFactsMappingTest, GridPartsAreNamedAsTheViewsDoInNaturalOrder)
{
    kicad::OpenFacts facts;
    facts.projectFile = "b.kicad_pro";
    for (const char* refdes : {"IC14", "IC5", "IC13"}) {
        facts.gridParts.push_back({std::string("id-") + refdes, 96, {56, 46}});
    }
    const pb::OpenFacts out = api::ToProto(facts, ThreeChips());
    std::vector<std::string> names;
    for (const pb::GridPart& part : out.grid_parts()) {
        names.push_back(part.part());
        EXPECT_EQ(part.pads(), 96U);
        EXPECT_EQ(part.pads_under(), 56U);
        EXPECT_EQ(part.nets_under(), 46U);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"IC5", "IC13", "IC14"}));
    EXPECT_EQ(out.project_file(), "b.kicad_pro");
    EXPECT_FALSE(out.has_read_error());
}

TEST(OpenFactsMappingTest, ItemsWhoseIdIsNotTheirOwnKeepTheirKindNameAndOrder)
{
    using Kind = kicad::SharedIdItem::Kind;
    constexpr const char* k_zeroId = "00000000-0000-0000-0000-000000000000";
    kicad::OpenFacts facts;
    facts.sharedIdItems = {{Kind::k_Footprint, "id-1", "R2", false},
                           {Kind::k_Footprint, "id-1", "R1", false},
                           {Kind::k_Track, k_zeroId, "GND", true},
                           {Kind::k_Arc, "id-2", "", false},
                           {Kind::k_Via, "id-2", "+5V", false}};
    const pb::OpenFacts out = api::ToProto(facts, ThreeChips());
    ASSERT_EQ(out.shared_id_items_size(), 5);
    const std::vector<pb::SharedIdItem::Kind> kinds{pb::SharedIdItem::KIND_PART, pb::SharedIdItem::KIND_PART,
                                                    pb::SharedIdItem::KIND_TRACK, pb::SharedIdItem::KIND_ARC,
                                                    pb::SharedIdItem::KIND_VIA};
    for (int i = 0; i < out.shared_id_items_size(); ++i) {
        const kicad::SharedIdItem& in = facts.sharedIdItems[static_cast<std::size_t>(i)];
        const pb::SharedIdItem& item = out.shared_id_items(i);
        EXPECT_EQ(item.kind(), kinds[static_cast<std::size_t>(i)]) << i;
        EXPECT_EQ(item.id(), in.id) << i;
        EXPECT_EQ(item.name(), in.name) << i;
        EXPECT_EQ(item.is_zero_id(), in.isZeroId) << i;
    }
}

// L1-F3: only the model's refusal of parts that share an ID reads as SHARED_ITEM_IDS at load, with KiCad's
// fix; another conflict at load (any k_Conflict) stays BOARD_LOAD_FAILED and never tells the user to repair.
TEST(OpenFactsMappingTest, OnlyPartsThatShareAnIdReadAsSharedIdsAtLoad)
{
    const api::LoadRefusal shared =
        api::ToLoadRefusal(std::make_exception_ptr(kicad::SharedPartIdsError("not opened: two parts")));
    EXPECT_TRUE(shared.isSharedPartIds);
    EXPECT_EQ(shared.error.code, kernel::error_code::k_sharedItemIds);
    EXPECT_EQ(shared.error.message, "not opened: two parts");
    EXPECT_EQ(shared.error.hint, kicad::k_sharedIdsFix);
    const api::LoadRefusal other = api::ToLoadRefusal(
        std::make_exception_ptr(core::EngineException(core::ErrorCode::k_Conflict, "another conflict")));
    EXPECT_FALSE(other.isSharedPartIds);
    EXPECT_EQ(other.error.code, api::error_code::k_boardLoadFailed);
    EXPECT_EQ(other.error.hint.find("Repair Board"), std::string::npos);
}

TEST(OpenFactsMappingTest, AFailedReadIsSaidAndCarriesNothingElse)
{
    const pb::OpenFacts out = api::OpenFactsNotRead("KiCad threw");
    ASSERT_TRUE(out.has_read_error());
    EXPECT_EQ(out.read_error().code(), api::error_code::k_openFactsFailed);
    EXPECT_NE(out.read_error().message().find("KiCad threw"), std::string::npos);
    EXPECT_EQ(out.project_file(), "");
    EXPECT_EQ(out.grid_parts_size(), 0);
    EXPECT_EQ(out.shared_id_items_size(), 0);
}

} // namespace
