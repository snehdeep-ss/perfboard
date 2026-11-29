// Decoupling (D1-T9): which capacitor decouples which IC power pin, each with its reason.
//
// A decoupling capacitor here is a part whose refdes is C and a number, with 2 pads: one on a power net, one
// on a ground net (NetRoles), below k_bulkFarads by its value text (CapacitorValue.hpp). It is paired with an
// IC (refdes U or IC and a number, at least 3 pads) that has pins on both nets, in this order:
// 1. the ICs: those on the capacitor's own schematic sheet if any have pins on both nets, else all of them;
// 2. their supply pins on the power net: pins typed power (power_in, power_out) or named as power (VDD, VIN),
//    or every pin on the net if none is (so an EN pin tied to the rail doesn't count when a VDD pin is
//    there);
// 3. with the board as opened (the engineer's layout) and the capacitor wholly on it: the supply pin nearest
//    the capacitor there; it is a guess if that pin was more than k_farNm away (an odd spot for a decoupling
//    capacitor);
// 4. else (an unplaced design): the capacitors that share these pins are spread over them, the ICs in refdes
//    order, the pins in pin-number order (the 1st capacitor on the 1st pin, ...); a guess if more than one
//    pin could take it;
// 5. its ground pin: the IC's ground pin (typed power or named as ground, GND or VSS; every pin on the ground
//    net if none is: a strap pin tied to GND doesn't count when a GND pin is there) nearest that power pin in
//    the IC's own frame.
// Nothing here reads where parts are now: the pairs come from the netlist and the board as opened, fixed for
// the session, so the search, a heap or an undo never change them (D1-T10 pulls each capacitor to its pins).
// Bulk capacitors and capacitors no IC shares both nets with are listed unpaired. These are heuristics
// (refdes letters, value texts, pin names): every pair says why, and the AI can correct it (D1-T10).
//
// Plain C++ on the model: no KiCad.

#pragma once

#include "perfboard/analysis/CapacitorValue.hpp"
#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/model/Board.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::analysis {

// Farther than this from its pin on the board as opened, a pair is called a guess (a first guess: D1-T10
// measures).
inline constexpr core::Nm k_farNm{10'000'000}; // 10 mm

struct DecouplingPair
{
    model::PartIndex cap;
    model::PadIndex capPower;
    model::PadIndex capGround;
    model::PartIndex ic;
    model::PadIndex icPower;
    model::PadIndex icGround;
    model::NetIndex power;
    model::NetIndex ground;
    // Nothing chose it well: the spread had more than one pin to choose from, or the capacitor sat more than
    // k_farNm from the pin on the board as opened. The AI should check it (D1-T10 lets it give its own
    // pairs).
    bool isGuess = false;
    std::string reason;

    bool operator==(const DecouplingPair&) const = default;
};

struct UnpairedCap
{
    model::PartIndex cap;
    bool isBulk = false;
    std::string reason;

    bool operator==(const UnpairedCap&) const = default;
};

struct DecouplingResult
{
    std::vector<DecouplingPair> pairs; // in the capacitors' refdes order
    std::vector<UnpairedCap> unpaired; // in refdes order
};

// The refdes is `letters` and then a digit ("C12" for "C", not "CN1"). Also used by PowerLoops.
[[nodiscard]] bool HasRefdesLetters(std::string_view refdes, std::string_view letters) noexcept;

// Every part index, in the natural order of the parts' unique names (R2 before R10). Also used by PowerLoops.
[[nodiscard]] std::vector<std::uint32_t> PartsInNaturalOrder(const model::Board& board);

// `roles`: FindNetRoles(board), one per net. `asOpened`: the same board as it was opened (the same parts and
// pads), or null (then every pair comes from the spread).
[[nodiscard]] DecouplingResult FindDecoupling(const model::Board& board, std::span<const NetRoleInfo> roles,
                                              const model::Board* asOpened = nullptr);

} // namespace perfboard::analysis
