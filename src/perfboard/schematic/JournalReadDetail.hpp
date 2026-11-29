// The journal reader's plain JSON value readers (SchematicJournalReadValues.cpp), shared by its reader of the
// header and entries (SchematicJournalRead.cpp, and only it: not API). Split by meaning (BACKLOG B899,
// M8b2-T8). Each throws LineError with a plain-English reason naming `where`; the reader gives it back with
// its line number.

#pragma once

#include "perfboard/schematic/JournalJsonDetail.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic::journal_read {

using journal_detail::Json;

inline constexpr std::size_t k_sha256HexDigits = 64;

// Why a line is refused; caught per line and given back with its line number.
class LineError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

// The value of `key`, which the caller checked is there (ExactObject).
[[nodiscard]] const Json& Member(const Json& object, std::string_view key);
// `json` must be an object with exactly the keys `keys` (each once; the order is checked by the canonical
// form).
const Json& ExactObject(const Json& json, std::string_view where,
                        std::initializer_list<std::string_view> keys);
[[nodiscard]] std::string String(const Json& object, std::string_view key, std::string_view where);
[[nodiscard]] std::uint64_t Unsigned(const Json& object, std::string_view key, std::string_view where);
[[nodiscard]] const Json& Array(const Json& object, std::string_view key, std::string_view where);
[[nodiscard]] std::vector<std::string> Strings(const Json& object, std::string_view key,
                                               std::string_view where);
// Exactly `digits` digits of 0-9 and a-f.
[[nodiscard]] bool IsLowerHex(std::string_view text, std::size_t digits);
// An object of file name to sha256 (64 lowercase hex digits).
[[nodiscard]] std::map<std::string, std::string> Sha256Map(const Json& object, std::string_view key,
                                                           std::string_view where);

} // namespace perfboard::schematic::journal_read
