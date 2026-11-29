// analysis EstimateWords (M5-T18, B810; M5-T19): every estimate's words carry what an answer must say about
// itself: one line of what it estimates, what it can't know (in full, and in one brief sentence), and at
// least one source with its title, page and quote (a report with no source would ask the reader to trust a
// rule nobody can look up). No word holds an internal row number: a user reads them all.

#include "perfboard/analysis/EstimateWords.hpp"

#include <array>
#include <gtest/gtest.h>
#include <regex>
#include <string>
#include <string_view>

namespace {

using namespace perfboard;

TEST(EstimateWordsTest, EveryEstimateNamesItsSourcesWithPageAndQuote)
{
    const std::array<const analysis::EstimateWords*, 3> all = {
        &analysis::PowerLoopsWords(), &analysis::ReturnPathWords(), &analysis::TooThinWords()};
    for (const analysis::EstimateWords* words : all) {
        SCOPED_TRACE(words->estimate);
        EXPECT_FALSE(words->estimate.empty());
        EXPECT_FALSE(words->cantKnow.empty());
        ASSERT_FALSE(words->sources.empty());
        for (const calc::Source& source : words->sources) {
            EXPECT_FALSE(source.kind.empty()) << source.title;
            EXPECT_FALSE(source.title.empty());
            EXPECT_FALSE(source.locator.empty()) << source.title;
            EXPECT_FALSE(source.quote.empty()) << source.title;
        }
    }
}

bool HasRowNumber(const std::string_view text)
{
    static const std::regex rowNumber("B[0-9]{2,}");
    return std::regex_search(std::string(text), rowNumber);
}

// M5-T19: each estimate has a brief form of its limits (one sentence, at most 220 bytes), and no word of any
// estimate holds an internal row number (a user and their AI read every one of them).
TEST(EstimateWordsTest, EachHasABriefLimitAndNoWordHoldsARowNumber)
{
    const std::array<const analysis::EstimateWords*, 3> all = {
        &analysis::PowerLoopsWords(), &analysis::ReturnPathWords(), &analysis::TooThinWords()};
    for (const analysis::EstimateWords* words : all) {
        SCOPED_TRACE(words->estimate);
        EXPECT_FALSE(words->limitsBrief.empty());
        EXPECT_LE(words->limitsBrief.size(), 220U) << words->limitsBrief;
        EXPECT_FALSE(HasRowNumber(words->limitsBrief)) << words->limitsBrief;
        EXPECT_FALSE(HasRowNumber(words->estimate));
        for (const std::string_view line : words->heuristics) {
            EXPECT_FALSE(HasRowNumber(line)) << line;
        }
        for (const std::string_view line : words->cantKnow) {
            EXPECT_FALSE(HasRowNumber(line)) << line;
        }
    }
}

} // namespace
