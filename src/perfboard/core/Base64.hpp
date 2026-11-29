// Base64: bytes as plain text and back (RFC 4648, the standard alphabet, with '=' padding), for the schematic
// worker's pipe (M8b-T8): a picture or a saved file travels inside one JSON answer line, so the engine never
// reads a file the worker wrote.

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace perfboard::core {

// The bytes as Base64 text: 4 characters for every 3 bytes, '=' padded to a multiple of 4.
[[nodiscard]] std::string EncodeBase64(std::string_view bytes);

// The bytes of a Base64 text, or nothing if it is not one (a length that is not a multiple of 4, a
// character outside the alphabet, padding anywhere but at the end, or bits left over in the last group).
[[nodiscard]] std::optional<std::string> DecodeBase64(std::string_view text);

} // namespace perfboard::core
