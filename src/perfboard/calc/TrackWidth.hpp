// TrackWidth (SK-T6): how wide a track must be to carry a current with a given temperature rise, or how much
// a track of a given width rises: Brooks and Adam's fit of IPC-2152's charts ("Trace Currents and
// Temperatures Revisited", 2015), ΔT = k × I² × W^-1.15 × Th^b, with I in A, W and Th in mils, ΔT in °C.
// Outer layers at any copper thickness: k 215.3 and b -1.0 (Eq. 3-2, p. 11). Inner layers at 2 oz only:
// k 300 and b -1.52 (Table 3-1, p. 15); the other inner weights wait (BACKLOG B225). Plain C++: no KiCad.

#pragma once

#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/Cited.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace perfboard::calc {

inline constexpr std::string_view k_trackWidthVersion = "track_width/1";

// proto TrackWidthRequest.
struct TrackWidthRequest
{
    enum class Layer : std::uint8_t {
        k_Unspecified, // not set
        k_Outer,       // a top or bottom layer, in the air
        k_Inner,       // inside the board
    };

    Layer layer = Layer::k_Unspecified;
    std::optional<CitedNumber> currentMa;
    std::optional<CitedLength> copperThickness; // the fab's finished copper
    // The proto's oneof `given`, so exactly one of the two: the rise gives the width, the width gives the
    // rise.
    std::optional<CitedNumber> temperatureRiseC;
    std::optional<CitedLength> width;
};

// proto TrackWidthResult.
struct TrackWidthResult
{
    std::int64_t widthNm = 0; // rounded up to the next nm, at least 1; the given width when one was given
    double temperatureRiseC = 0.0; // the given rise when one was given

    bool operator==(const TrackWidthResult&) const = default;
};

// The width or the rise, with the working and the paper's warnings. Refused: an inner layer whose copper
// isn't 2 oz (UNSUPPORTED_CASE, B225); beyond InputChecks (INVALID_INPUT), a layer not set, neither or both
// of the rise and the width, and a current, thickness, rise or width not above 0.
[[nodiscard]] CalcOutcome<TrackWidthResult> CalculateTrackWidth(const TrackWidthRequest& request);

} // namespace perfboard::calc
