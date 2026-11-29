// core::NaturalLess (moved here from api::AiViews in M4-T5): refdes in the AI views, pad numbers in the board
// model.

#include "perfboard/core/NaturalOrder.hpp"

#include <gtest/gtest.h>

namespace {

using perfboard::core::NaturalLess;

TEST(NaturalOrderTest, NumbersCompareAsNumbers)
{
    EXPECT_TRUE(NaturalLess("R2", "R10"));
    EXPECT_FALSE(NaturalLess("R10", "R2"));
    EXPECT_TRUE(NaturalLess("C9", "R1"));
    EXPECT_TRUE(NaturalLess("R", "R1"));
    EXPECT_TRUE(NaturalLess("U1A", "U1B"));
    EXPECT_TRUE(NaturalLess("U1", "U1A"));
    EXPECT_TRUE(NaturalLess("R01", "R1")); // same number: by text, so the order is total
    EXPECT_FALSE(NaturalLess("R1", "R01"));
    EXPECT_FALSE(NaturalLess("R1", "R1"));
    EXPECT_TRUE(NaturalLess("R99999999999999999999", "R100000000000000000000")); // longer than 64 bits
}

TEST(NaturalOrderTest, PadNumbersSortAsPeopleExpect)
{
    EXPECT_TRUE(NaturalLess("2", "10"));
    EXPECT_TRUE(NaturalLess("A1", "A10"));
    EXPECT_TRUE(NaturalLess("A10", "B1")); // BGA rows first, then columns
    EXPECT_TRUE(NaturalLess("", "1"));     // a pad with no number first
    EXPECT_FALSE(NaturalLess("1", ""));
    EXPECT_TRUE(
        NaturalLess("9", "EP")); // an exposed pad after the numbered ones (digits sort before letters)
}

} // namespace
