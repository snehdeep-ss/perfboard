// The journal reader's plain JSON value readers (JournalReadDetail.hpp). Split from SchematicJournalRead.cpp
// by meaning (BACKLOG B899, M8b2-T8).

#include "perfboard/schematic/JournalReadDetail.hpp"

#include <algorithm>
#include <format>

namespace perfboard::schematic::journal_read {

const Json& Member(const Json& object, const std::string_view key)
{
    return object.find(key).value();
}

// `json` must be an object with exactly the keys `keys` (each once; the order is checked by the canonical
// form).
const Json& ExactObject(const Json& json, const std::string_view where,
                        const std::initializer_list<std::string_view> keys)
{
    if (!json.is_object()) {
        throw LineError(std::format("{} is not a JSON object", where));
    }
    for (const auto& [key, value] : json.items()) {
        if (std::ranges::find(keys, std::string_view(key)) == keys.end()) {
            throw LineError(std::format(R"({} has an unknown key "{}")", where, key));
        }
    }
    for (const std::string_view key : keys) {
        if (!json.contains(key)) {
            throw LineError(std::format(R"({} has no "{}")", where, key));
        }
    }
    return json;
}

std::string String(const Json& object, const std::string_view key, const std::string_view where)
{
    const Json& value = Member(object, key);
    if (!value.is_string()) {
        throw LineError(std::format(R"({}'s "{}" is not a string)", where, key));
    }
    return value.get<std::string>();
}

std::uint64_t Unsigned(const Json& object, const std::string_view key, const std::string_view where)
{
    const Json& value = Member(object, key);
    if (!value.is_number_unsigned()) {
        throw LineError(std::format(R"({}'s "{}" is not a whole number of 0 or more)", where, key));
    }
    return value.get<std::uint64_t>();
}

const Json& Array(const Json& object, const std::string_view key, const std::string_view where)
{
    const Json& value = Member(object, key);
    if (!value.is_array()) {
        throw LineError(std::format(R"({}'s "{}" is not a list)", where, key));
    }
    return value;
}

std::vector<std::string> Strings(const Json& object, const std::string_view key, const std::string_view where)
{
    std::vector<std::string> strings;
    for (const Json& value : Array(object, key, where)) {
        if (!value.is_string()) {
            throw LineError(std::format(R"({}'s "{}" holds something that is not a string)", where, key));
        }
        strings.push_back(value.get<std::string>());
    }
    return strings;
}

bool IsLowerHex(const std::string_view text, const std::size_t digits)
{
    return text.size() == digits && std::ranges::all_of(text, [](const char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

// An object of file name to sha256 (64 lowercase hex digits).
std::map<std::string, std::string> Sha256Map(const Json& object, const std::string_view key,
                                             const std::string_view where)
{
    const Json& value = Member(object, key);
    if (!value.is_object()) {
        throw LineError(std::format(R"({}'s "{}" is not a JSON object)", where, key));
    }
    std::map<std::string, std::string> map;
    for (const auto& [name, sha256] : value.items()) {
        if (!sha256.is_string() || !IsLowerHex(sha256.get<std::string>(), k_sha256HexDigits)) {
            throw LineError(std::format(R"({}'s "{}": the sha256 of "{}" is not 64 lowercase hex digits)",
                                        where, key, name));
        }
        map.emplace(name, sha256.get<std::string>());
    }
    return map;
}

} // namespace perfboard::schematic::journal_read
