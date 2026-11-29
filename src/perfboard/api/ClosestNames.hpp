// ClosestNames (D1-T15): the names nearest to one that wasn't found, for an error's hint ("no net 'VCC';
// closest: /VCC, VCC_3V3, VDD"). Nearest by edit distance (the fewest letters added, removed or changed),
// case ignored; ties in name order, so the same request always gets the same hint. BoardNetName (B837): a net
// name a user gives, in KiCad's form or as people read it; B848: two nets that read the same.
//
// No KiCad, no gRPC: plain C++ in perfboard_api.

#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::api {

// At most `count` of `names` (empty names skipped), nearest first.
[[nodiscard]] std::vector<std::string> ClosestNames(std::string_view name, std::span<const std::string> names,
                                                    std::size_t count);

// "a, b, c", for a hint.
[[nodiscard]] std::string JoinNames(const std::vector<std::string>& names);

// B837: the board's own name for a net a user names (`boardNames`: the board's net names, as KiCad keeps
// them): `given` itself when a net has exactly that name; else the one net whose name reads as `given` once
// unescaped (core::UnescapeKicadText: "Net-(U4-RXD2/RMIISEL)" names "Net-(U4-RXD2{slash}RMIISEL)"); else
// `given` unchanged, which then names no net (also when two nets read so: check NetsReadingAs first, B848).
// Every request that names a net by name goes through it, at the API's door.
[[nodiscard]] std::string BoardNetName(std::span<const std::string> boardNames, const std::string& given);

// B848: when no net is named exactly `given`, the nets whose name reads as `given` once unescaped, in the
// board's order; empty when a net has exactly that name. Two or more: `given` is ambiguous, and the request
// is refused (AMBIGUOUS_NET), never answered for the first of them.
[[nodiscard]] std::vector<std::string> NetsReadingAs(std::span<const std::string> boardNames,
                                                     const std::string& given);

// B848: the nets a client that shows names unescaped must keep in KiCad's form, in the board's order: those
// whose name reads like another net's (both "/A{slash}B" and "/A/B" read "/A/B"), and those whose name reads
// as another net's name in KiCad's form. The rest, shown unescaped, read apart from each other and from every
// name in KiCad's form, so each names one net when sent back (BoardNetName).
[[nodiscard]] std::vector<std::string> ReadAlikeNetNames(std::span<const std::string> boardNames);

// B848: UNKNOWN_NET's hint for `given`: how a net is named, and the `count` closest of the board's names,
// each once, in KiCad's form.
[[nodiscard]] std::string UnknownNetHint(std::string_view given, std::span<const std::string> boardNames,
                                         std::size_t count);

// B848: AMBIGUOUS_NET's message: `nets` (NetsReadingAs, two or more) all read as `given`, named in KiCad's
// form.
[[nodiscard]] std::string AmbiguousNetMessage(std::string_view given, const std::vector<std::string>& nets);
// B848: AMBIGUOUS_NET's hint: which form to send.
inline constexpr std::string_view k_ambiguousNetHint =
    "send one of these names exactly as written here, in KiCad's form: that form names one net";

} // namespace perfboard::api
