// Cited numbers (SK, ADR-0018): every number a calculator reads comes with the document, page and line it
// came from, the proto's Source, CitedNumber and CitedLength. A calculation refuses an input whose source
// lacks a kind (one of k_sourceKinds), a title or a locator (CalcReport.hpp). The engine checks that a source
// is named, not that it says what is claimed: that is the harness's critic's job, with the document. Plain
// C++: no KiCad.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace perfboard::calc {

// Where a number came from (proto Source).
struct Source
{
    std::string kind;    // one of k_sourceKinds
    std::string title;   // "TI LM26420 (SNVS579L)"
    std::string locator; // "Table 3, p. 25": a page, section, table or spec field
    std::string quote;   // optional: the words read, or what a what-if is ("trying 4.1 V in")

    bool operator==(const Source&) const = default;
};

// A number and its source (proto CitedNumber). The unit is in the name of the field that holds it.
struct CitedNumber
{
    double value = 0.0;
    Source source;

    bool operator==(const CitedNumber&) const = default;
};

// A length and its source, in integer nanometres (proto CitedLength).
struct CitedLength
{
    std::int64_t valueNm = 0;
    Source source;

    bool operator==(const CitedLength&) const = default;
};

// The kinds a source may have (proto Source.kind): "calc" is a calculator run (title its method version,
// locator its calc_id), "user" a what-if or a choice of ours.
inline constexpr std::array<std::string_view, 9> k_sourceKinds = {
    "datasheet", "app_note", "standard", "paper", "measurement", "fab_rule", "calc", "user", "block_library",
};

} // namespace perfboard::calc
