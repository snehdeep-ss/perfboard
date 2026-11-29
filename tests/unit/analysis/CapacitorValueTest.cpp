// analysis CapacitorValue (D1-T9): value texts read as farads, as engineers and libraries write them, and the
// bulk threshold.

#include "perfboard/analysis/CapacitorValue.hpp"

#include <gtest/gtest.h>

namespace {

using perfboard::analysis::CapacitanceFarads;
using perfboard::analysis::IsBulk;

TEST(CapacitorValueTest, ValueTextsAreReadAsFarads)
{
    EXPECT_DOUBLE_EQ(CapacitanceFarads("100nF").value_or(-1.0), 100e-9);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("0.1uF").value_or(-1.0), 0.1e-6);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("4u7").value_or(-1.0), 4.7e-6);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("4,7uF").value_or(-1.0), 4.7e-6);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("10\xC2\xB5"
                                       "F 25V")
                         .value_or(-1.0),
                     10e-6); // micro sign
    EXPECT_DOUBLE_EQ(CapacitanceFarads("2.2\xCE\xBC"
                                       "F")
                         .value_or(-1.0),
                     2.2e-6); // Greek mu
    EXPECT_DOUBLE_EQ(CapacitanceFarads("10 uF").value_or(-1.0), 10e-6);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("22u/16V").value_or(-1.0), 22e-6);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("1p5").value_or(-1.0), 1.5e-12);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("4.7nF").value_or(-1.0), 4.7e-9);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("1F").value_or(-1.0), 1.0);
    // Footprint-style texts, token by token.
    EXPECT_DOUBLE_EQ(CapacitanceFarads("CC1206_100NF_50V_10%_X7R").value_or(-1.0), 100e-9);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("CTEB_2.2UF_35V").value_or(-1.0), 2.2e-6);
    EXPECT_DOUBLE_EQ(CapacitanceFarads("C_22u_25V_0805").value_or(-1.0), 22e-6);
    EXPECT_FALSE(CapacitanceFarads("100").has_value()); // a bare number: pF or µF?
    EXPECT_FALSE(CapacitanceFarads("DNP").has_value());
    EXPECT_FALSE(CapacitanceFarads("").has_value());
    EXPECT_FALSE(CapacitanceFarads("1234567890123456uF").has_value()); // too many digits to be a value
}

TEST(CapacitorValueTest, TenMicrofaradsIsBulkWhateverTheRounding)
{
    EXPECT_TRUE(IsBulk(CapacitanceFarads("10uF").value_or(0.0)));
    EXPECT_TRUE(IsBulk(CapacitanceFarads("22uF").value_or(0.0)));
    EXPECT_FALSE(IsBulk(CapacitanceFarads("4u7").value_or(0.0)));
}

} // namespace
