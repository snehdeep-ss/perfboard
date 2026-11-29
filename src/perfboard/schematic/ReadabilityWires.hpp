// ReadabilityWires: the wire geometry of the readability score (M8b2-T3): crossings, and the wired pieces of
// a sheet (Readability.hpp). The same code counts our layout and a sheet KiCad loaded, so both fills are
// counted alike. It follows the spike's script (docs/research/schematic-readability-spike/readability.py:
// `crossings`, `wired_pieces` and the piece loop of `measure`) and KiCad's joins (the plan's T2.4: K1 points,
// K2 junctions).
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/Readability.hpp"

#include <cstdint>
#include <map>
#include <vector>

namespace perfboard::schematic {

// |dx| + |dy| of a wire (the script's wire length; a diagonal wire counts its two legs).
[[nodiscard]] std::int64_t ManhattanNm(const ScoredWire& wire) noexcept;

struct CrossingCount
{
    std::int64_t free = 0;         // R2's: no junction at the point
    std::int64_t withJunction = 0; // a junction sits exactly at the point (shown only)
};

// Every pair of wires that cross properly: the point is an inner point of both (never an end, never two wires
// along each other). Diagonal wires count too. The point is found exactly (whole numbers, no float).
[[nodiscard]] CrossingCount CountCrossings(const std::vector<ScoredWire>& wires,
                                           const std::vector<PointNm>& junctions);

// One set of wires joined by shared ends and by junctions (a junction joins every wire passing through it,
// ends included), with the pins on it: a pin is on it when one of its points is an end of one of its wires,
// or, with no wire ending there, a junction on one of its wires. Two pins that touch with no wire are on no
// piece.
struct WiredPiece
{
    std::map<PinRef, std::vector<PointNm>> pins; // each pin with its points on this piece
    std::int64_t wireNm = 0;                     // all the piece's wire (ManhattanNm)
    // Points where exactly two of its wires end, with no junction, not in one straight line.
    std::int64_t bends = 0;
};

// The pieces that hold at least one pin, in the order of their first wire. `pins`: each pin with every point
// it is drawn at.
[[nodiscard]] std::vector<WiredPiece> FindWiredPieces(const std::vector<ScoredWire>& wires,
                                                      const std::vector<PointNm>& junctions,
                                                      const std::map<PinRef, std::vector<PointNm>>& pins);

} // namespace perfboard::schematic
