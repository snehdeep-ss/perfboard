// EstimateWords (M5-T18): what each physics estimate says of itself, as data, so every answer carries it in
// fields of its own (the proto's AnalysisReport: estimate, heuristics, cant_know, sources) and nothing is
// lost in prose. One place for the words, taken from docs/design/physics-estimates.md (which has them in
// full, with the reasons); change both together. Plain C++: no KiCad.

#pragma once

#include "perfboard/calc/Cited.hpp"

#include <string_view>
#include <vector>

namespace perfboard::analysis {

struct EstimateWords
{
    std::string_view estimate; // what it estimates and how, in one line
    // M5-T19: the most that matters of what it can't know, one plain sentence of at most 220 bytes, for an
    // answer too short for every cant_know line (the MCP tool's default form). No internal row numbers here
    // or in any line of these words: a user reads them (the row numbers stay in physics-estimates.md).
    std::string_view limitsBrief;
    std::vector<std::string_view> heuristics; // our own choices, with no source behind them
    std::vector<std::string_view> cantKnow;   // what it does not see
    std::vector<calc::Source> sources;        // where its rules and numbers come from (page and quote)
};

// The power loops (M5-T14, PowerLoops.hpp).
[[nodiscard]] const EstimateWords& PowerLoopsWords();
// The return paths (M5-T16, ReturnPath.hpp).
[[nodiscard]] const EstimateWords& ReturnPathWords();
// The tracks too thin (M5-T17, TooThin.hpp). Its calculator's own sources come with each answer
// (TooThinResult::methodSources); these are the check's.
[[nodiscard]] const EstimateWords& TooThinWords();

} // namespace perfboard::analysis
