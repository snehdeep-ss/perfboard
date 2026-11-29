// KeptFindingsJudge (M5-T9) on hand-made findings, no board: the review's case of two findings with one key.
// Before [A, B], after [B]: the truth is "A resolved". The set must say so, and the judge must refuse the
// answer a pairing by position gives ("A changed into B", "B resolved"), with its own pairing, so a set that
// paired by position can't pass. (No real board of the judged run has such a case: the probe build that put
// the old pairing back in the set passed there; this test is what catches it.)
//
// License: GPL-3.0-or-later (links KiCad).

#include "KeptFindingsJudge.hpp"

#include "perfboard/kernel/FindingSet.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::oracle {
namespace {

Finding Clearance(std::string message, const std::int64_t xNm)
{
    Finding finding;
    finding.type = "clearance";
    finding.message = std::move(message);
    finding.isError = true;
    finding.xNm = xNm;
    finding.items = {{.id = "pad3", .refdes = "R3", .net = "", .partId = "p3"},
                     {.id = "t1", .refdes = "", .net = "", .partId = ""}};
    return finding;
}

DrcResult Full(std::vector<Finding> findings)
{
    DrcResult full;
    full.violations = std::move(findings);
    return full;
}

TEST(KeptFindingsJudgeTest, ADuplicateKeyIsResolvedNotChanged)
{
    const Finding a = Clearance("actual 0.05", 1);
    const Finding b = Clearance("actual 0.10", 2);
    const DrcResult before = Full({a, b});
    const DrcResult after = Full({b});
    kernel::FindingSet set;
    set.Reset(before, 0, {});
    const kernel::FindingSet kept = set;
    kicad::ScopedDrcResult check;
    check.drc.violations = {b};
    const kernel::FindingScope scope{.partIds = {"p3"}, .itemIds = {}, .danglingIds = {}, .nets = {}};
    const kernel::EditFindings edit = set.Update(scope, check);
    const KeptJudgement judged = JudgeKeptFindings(kept, edit, set, before, after, {}, {});
    EXPECT_EQ(judged.Problems(), 0) << (judged.listProblems.empty() ? "" : judged.listProblems.front());
    ASSERT_EQ(edit.resolved.size(), 1U);
    EXPECT_EQ(edit.resolved[0].message, "actual 0.05");

    // What a pairing by position gives: the judge refuses it.
    kernel::EditFindings byPosition = edit;
    byPosition.changed = {b};
    byPosition.resolved = {b};
    EXPECT_GT(JudgeKeptFindings(kept, byPosition, set, before, after, {}, {}).listProblems.size(), 0U);
}

} // namespace
} // namespace perfboard::oracle
