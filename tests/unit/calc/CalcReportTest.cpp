// calc CalcReport (SK-T4): the refusal codes' API names.

#include "perfboard/calc/CalcReport.hpp"

#include <gtest/gtest.h>

namespace {

using perfboard::calc::CodeName;
using perfboard::calc::RefusalCode;

TEST(CalcReportTest, CodesHaveTheApisNames)
{
    EXPECT_EQ(CodeName(RefusalCode::k_NotImplemented), "NOT_IMPLEMENTED");
    EXPECT_EQ(CodeName(RefusalCode::k_UnsupportedCase), "UNSUPPORTED_CASE");
    EXPECT_EQ(CodeName(RefusalCode::k_SourceMissing), "SOURCE_MISSING");
    EXPECT_EQ(CodeName(RefusalCode::k_InvalidInput), "INVALID_INPUT");
    EXPECT_EQ(CodeName(RefusalCode::k_UnknownName), "UNKNOWN_NAME");
    EXPECT_EQ(CodeName(RefusalCode::k_RailLoop), "RAIL_LOOP");
}

} // namespace
