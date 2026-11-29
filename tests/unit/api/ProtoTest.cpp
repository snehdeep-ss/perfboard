// The M3 changes to proto/perfboard/engine/v2/perfboard_engine.proto (M3-T3), checked on the generated code.
// This program links perfboard_api_proto and no KiCad.

#include "perfboard/engine/v2/perfboard_engine.pb.h"

#include <gtest/gtest.h>
#include <string>

namespace {

namespace pb = perfboard::engine::v2; // not `api`: that is our own namespace (M3-T4)

// proto3 `optional`: "not set" and 0 are different (M3-Q6). 0 means "expect revision 0".
TEST(ProtoTest, ExpectRevisionUnsetDiffersFromZero)
{
    const pb::Transaction unset;
    EXPECT_FALSE(unset.has_expect_revision());

    pb::Transaction zero;
    zero.set_expect_revision(0);
    EXPECT_TRUE(zero.has_expect_revision());

    // It survives the wire, both ways.
    pb::Transaction parsedZero;
    ASSERT_TRUE(parsedZero.ParseFromString(zero.SerializeAsString()));
    EXPECT_TRUE(parsedZero.has_expect_revision());
    EXPECT_EQ(parsedZero.expect_revision(), 0U);
    pb::Transaction parsedUnset;
    ASSERT_TRUE(parsedUnset.ParseFromString(unset.SerializeAsString()));
    EXPECT_FALSE(parsedUnset.has_expect_revision());
}

// `atomic` (default false = partial: the unsafe choice) is now `allow_partial`: unset = all-or-nothing.
TEST(ProtoTest, AllowPartialDefaultsToFalse)
{
    const pb::Transaction transaction;
    EXPECT_FALSE(transaction.allow_partial());
    const pb::SchematicTransaction schematic;
    EXPECT_FALSE(schematic.allow_partial());
}

TEST(ProtoTest, ApplyResultWithTransactionErrorRoundTrips)
{
    pb::ApplyResult result;
    result.set_new_revision(3);
    result.set_committed(false);
    pb::ErrorInfo* error = result.mutable_transaction_error();
    error->set_code("STALE_REVISION");
    error->set_message("the branch is at revision 3, not 2");
    error->set_hint("read the head with GetSessionInfo and try again");
    result.add_stale_zone_ids("zone-1");
    result.set_nets_not_restored(2);
    result.set_duration_us(4321);

    pb::ApplyResult parsed;
    ASSERT_TRUE(parsed.ParseFromString(result.SerializeAsString()));
    ASSERT_TRUE(parsed.has_transaction_error());
    EXPECT_EQ(parsed.transaction_error().code(), "STALE_REVISION");
    EXPECT_EQ(parsed.transaction_error().hint(), "read the head with GetSessionInfo and try again");
    ASSERT_EQ(parsed.stale_zone_ids_size(), 1);
    EXPECT_EQ(parsed.stale_zone_ids(0), "zone-1");
    EXPECT_EQ(parsed.duration_us(), 4321);
    EXPECT_EQ(parsed.nets_not_restored(), 2);
    EXPECT_EQ(parsed.new_revision(), 3U);

    // A committed result has no transaction error.
    EXPECT_FALSE(pb::ApplyResult().has_transaction_error());
}

// The DRC counts are optional: "no DRC at this revision" is not "0 errors".
TEST(ProtoTest, DrcCountsUnsetDifferFromZero)
{
    pb::DesignMetrics metrics;
    EXPECT_FALSE(metrics.has_drc_errors());
    metrics.set_drc_errors(0);
    EXPECT_TRUE(metrics.has_drc_errors());
}

} // namespace
