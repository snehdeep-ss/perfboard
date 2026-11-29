// What the journal's writer (SchematicJournalWrite.cpp) and its reader (SchematicJournalRead.cpp) share: the
// JSON type, the format's name and the words both sides use. Used by those two files only (not API); the
// split by meaning is BACKLOG B864's (M8b2-T7).

#pragma once

#include "perfboard/schematic/SchematicJournal.hpp"

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace perfboard::schematic::journal_detail {

using Json = nlohmann::ordered_json; // keys in the order written: the fixed order

inline constexpr std::string_view k_format = "perfboard-schematic-journal";

// "ok", "rejected", "skipped".
[[nodiscard]] std::string_view StatusWord(SchOpResult::Status status) noexcept;
// "empty", "opened".
[[nodiscard]] std::string_view StartWord(JournalStart::Kind kind) noexcept;
// The transaction inside an apply entry, in TransactionJson.hpp's form with every key written.
[[nodiscard]] Json TransactionToJson(const SchematicTransaction& transaction);

} // namespace perfboard::schematic::journal_detail
