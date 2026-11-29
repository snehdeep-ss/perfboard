// JsonReader: strict reading of one JSON value, for the codecs (JsonCodec, JournalJson).
//
// Every read checks the type and the range, and an object may only hold the keys the caller allows.
// Any problem throws core::EngineException (k_InvalidArgument) with the path to the bad value, e.g.
// "ops[2].place_at.rotation_ddeg: expected a whole number from -2147483648 to 2147483647". The codecs
// catch it and turn it into an error result, so bad input never crashes the engine.
//
// Internal to perfboard_kernel: it includes nlohmann/json (KiCad's bundled copy, SYSTEM), which no
// public kernel header exposes.

#pragma once

#include "perfboard/core/EngineException.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::kernel {

// Parses one line of JSON. Nothing on failure, with `error` set: not JSON, or an object with the same key
// twice (nlohmann would keep the last; protobuf's JSON parser rejects it, and so do we, so
// {"allow_partial": false, "allow_partial": true} can't silently mean a partial apply).
inline std::optional<nlohmann::json> ParseStrictJson(const std::string_view line, std::string& error)
{
    std::vector<std::set<std::string>> keysPerObject; // the keys seen so far in each open object
    bool isDuplicate = false;
    const nlohmann::json::parser_callback_t onEvent =
        [&](const int /* depth */, const nlohmann::json::parse_event_t event, nlohmann::json& parsed) {
            using Event = nlohmann::json::parse_event_t;
            if (event == Event::object_start) {
                keysPerObject.emplace_back();
            } else if (event == Event::object_end && !keysPerObject.empty()) {
                keysPerObject.pop_back();
            } else if (event == Event::key && !keysPerObject.empty()) {
                const auto& key = parsed.get_ref<const std::string&>();
                if (!keysPerObject.back().insert(key).second) {
                    if (!isDuplicate) {
                        error = "the key '" + key + "' appears twice in one object";
                    }
                    isDuplicate = true;
                }
            }
            return true;
        };
    nlohmann::json json = nlohmann::json::parse(line, onEvent, /* allow_exceptions */ false);
    if (json.is_discarded()) {
        error = "not valid JSON";
        return std::nullopt;
    }
    if (isDuplicate) {
        return std::nullopt;
    }
    return json;
}

// One output line. Text KiCad gave us that isn't valid UTF-8 is replaced (U+FFFD), never a throw.
inline std::string DumpLine(const nlohmann::json& json)
{
    return json.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

class JsonReader
{
public:
    JsonReader(const nlohmann::json& value, std::string path) : m_value(&value), m_path(std::move(path)) {}

    [[nodiscard]] const std::string& GetPath() const noexcept { return m_path; }

    // The value must be an object whose keys are all in `allowed`.
    void ExpectObject(const std::initializer_list<std::string_view> allowed) const
    {
        ExpectObject(std::span<const std::string_view>(allowed.begin(), allowed.size()));
    }

    void ExpectObject(const std::span<const std::string_view> allowed) const
    {
        if (!m_value->is_object()) {
            Fail("expected an object");
        }
        for (const auto& [key, unused] : m_value->items()) {
            if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) {
                Fail("unknown field '" + key + "'");
            }
        }
    }

    [[nodiscard]] bool Has(const std::string_view key) const { return m_value->contains(key); }

    [[nodiscard]] JsonReader Child(const std::string_view key) const
    {
        if (!Has(key)) {
            Fail("missing field '" + std::string(key) + "'");
        }
        return {m_value->at(key), Join(key)};
    }

    // Exactly one of `keys` must be present; returns it.
    [[nodiscard]] std::string OnlyOneOf(const std::initializer_list<std::string_view> keys) const
    {
        return OnlyOneOf(std::span<const std::string_view>(keys.begin(), keys.size()));
    }

    [[nodiscard]] std::string OnlyOneOf(const std::span<const std::string_view> keys) const
    {
        std::string found;
        for (const std::string_view key : keys) {
            if (Has(key)) {
                if (!found.empty()) {
                    Fail("'" + found + "' and '" + std::string(key) + "' can't both be set");
                }
                found = key;
            }
        }
        if (found.empty()) {
            Fail("needs one of its fields set");
        }
        return found;
    }

    [[nodiscard]] std::string String(const std::string_view key, const std::size_t maxBytes,
                                     const std::string& fallback = "") const
    {
        if (!Has(key)) {
            return fallback;
        }
        return Child(key).AsString(maxBytes);
    }

    // Exactly `digits` hex digits under `key` (e.g. 64 for a SHA-256), as text.
    [[nodiscard]] std::string Hex(const std::string_view key, const std::size_t digits) const
    {
        std::string hex = String(key, digits);
        if (hex.size() != digits || !std::ranges::all_of(hex, [](const char c) {
                return std::isxdigit(static_cast<unsigned char>(c)) != 0;
            })) {
            Child(key).Fail("expected " + std::to_string(digits) + " hex digits");
        }
        return hex;
    }

    // 16 hex digits under `key`, as a number.
    [[nodiscard]] std::uint64_t Hex64(const std::string_view key) const
    {
        return std::stoull(Hex(key, 16), nullptr, 16); // 16 hex digits always fit
    }

    // The strings listed under `key` (none if missing): at most `maxItems`, each at most `maxBytes` (how
    // many, then how long each, as Array and String take them).
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    [[nodiscard]] std::vector<std::string> Strings(const std::string_view key, const std::size_t maxItems,
                                                   const std::size_t maxBytes) const
    {
        std::vector<std::string> texts;
        for (const JsonReader& text : Array(key, maxItems)) {
            texts.push_back(text.AsString(maxBytes));
        }
        return texts;
    }

    // This value as a string of at most `maxBytes` (e.g. an item of a list of strings).
    [[nodiscard]] std::string AsString(const std::size_t maxBytes) const
    {
        if (!m_value->is_string()) {
            Fail("expected a string");
        }
        const auto& text = m_value->get_ref<const std::string&>();
        if (text.size() > maxBytes) {
            Fail("longer than " + std::to_string(maxBytes) + " bytes");
        }
        return text;
    }

    [[nodiscard]] bool Bool(const std::string_view key, const bool fallback) const
    {
        if (!Has(key)) {
            return fallback;
        }
        const JsonReader child = Child(key);
        if (!child.m_value->is_boolean()) {
            child.Fail("expected true or false");
        }
        return child.m_value->get<bool>();
    }

    // A whole number in [min, max]; required unless `fallback` is given.
    template <typename TInt>
    [[nodiscard]] TInt Integer(const std::string_view key,
                               const std::optional<TInt> fallback = std::nullopt) const
    {
        if (!Has(key) && fallback) {
            return *fallback;
        }
        const JsonReader child = Child(key);
        return child.AsInteger<TInt>();
    }

    template <typename TInt> [[nodiscard]] TInt AsInteger() const
    {
        constexpr auto k_min = std::numeric_limits<TInt>::min();
        constexpr auto k_max = std::numeric_limits<TInt>::max();
        const auto range = [] { return " from " + std::to_string(k_min) + " to " + std::to_string(k_max); };
        if (m_value->is_number_unsigned()) {
            const auto value = m_value->get<std::uint64_t>();
            if (value <= static_cast<std::uint64_t>(k_max)) {
                return static_cast<TInt>(value);
            }
        } else if (m_value->is_number_integer()) {
            const auto value = m_value->get<std::int64_t>();
            if constexpr (std::numeric_limits<TInt>::is_signed) {
                if (value >= static_cast<std::int64_t>(k_min) && value <= static_cast<std::int64_t>(k_max)) {
                    return static_cast<TInt>(value);
                }
            } else if (value >= 0) {
                return static_cast<TInt>(value);
            }
        }
        Fail("expected a whole number" + range());
    }

    // Any finite number (whole numbers too).
    [[nodiscard]] double Double(const std::string_view key) const
    {
        const JsonReader child = Child(key);
        if (!child.m_value->is_number() || !std::isfinite(child.m_value->get<double>())) {
            child.Fail("expected a number");
        }
        return child.m_value->get<double>();
    }

    // The keys of this object, in name order, at most `maxKeys` of them.
    [[nodiscard]] std::vector<std::string> Keys(const std::size_t maxKeys) const
    {
        if (!m_value->is_object()) {
            Fail("expected an object");
        }
        if (m_value->size() > maxKeys) {
            Fail("more than " + std::to_string(maxKeys) + " keys");
        }
        std::vector<std::string> keys;
        for (const auto& [key, value] : m_value->items()) {
            keys.push_back(key);
        }
        return keys;
    }

    // The array under `key` (empty if missing), at most `maxItems` long.
    [[nodiscard]] std::vector<JsonReader> Array(const std::string_view key, const std::size_t maxItems) const
    {
        std::vector<JsonReader> items;
        if (!Has(key)) {
            return items;
        }
        const JsonReader child = Child(key);
        if (!child.m_value->is_array()) {
            child.Fail("expected a list");
        }
        if (child.m_value->size() > maxItems) {
            child.Fail("more than " + std::to_string(maxItems) + " items");
        }
        for (std::size_t i = 0; i < child.m_value->size(); ++i) {
            items.emplace_back((*child.m_value)[i], child.m_path + "[" + std::to_string(i) + "]");
        }
        return items;
    }

    [[noreturn]] void Fail(const std::string& problem) const
    {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    (m_path.empty() ? std::string() : m_path + ": ") + problem);
    }

private:
    [[nodiscard]] std::string Join(const std::string_view key) const
    {
        return m_path.empty() ? std::string(key) : m_path + "." + std::string(key);
    }

    const nlohmann::json* m_value; // never null; owned by the caller
    std::string m_path;
};

} // namespace perfboard::kernel
