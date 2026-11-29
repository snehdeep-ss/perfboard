// CopperBuilder: makes a model::Copper (Copper.hpp) from plain data and checks every rule (M5-T15), as
// BoardBuilder does for the Board.
//
// A broken rule is a bug in the reader that feeds it (kicad::ReadCopper), never a user error:
// PB_ASSERT_ALWAYS stops the program, also in Release. So the reader turns what a user's file can hold into
// data that keeps the rules first (a stackup that lists no copper layer: KiCad's default, marked assumed; two
// zones with one ID: the second renamed). Rules: at least one copper layer in the stackup, each a copper
// layer's number with a name, none twice, in stack order (F.Cu first, B.Cu last), no thickness below 0 and
// none below the last layer; every item's layer one of the stackup's; a via's top layer above or at its
// bottom layer; widths, diameters and drills not below 0; net indices below `netCount`; zone IDs unique and
// not empty; a zone's fills on layers of the stackup, each layer once, each with a polygon; every polygon
// with an outline; every point within KiCad's 32-bit range.

#pragma once

#include "perfboard/model/Copper.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace perfboard::model {

// What the builder takes for an arc: the arc and its polyline.
struct ArcInput
{
    CopperArc arc;
    std::vector<Point> polyline;
};

// What the builder takes for a zone: the zone and its fill on each copper layer it has one on. A polygon is
// its outline, then its holes; each ring its points.
struct FillInput
{
    std::int32_t layer = 0;
    std::vector<std::vector<std::vector<Point>>> polygons;
};
struct ZoneInput
{
    CopperZone zone;
    std::vector<FillInput> fills;
};

class CopperBuilder
{
public:
    explicit CopperBuilder(std::size_t netCount) noexcept : m_netCount(netCount) {}

    void SetStackup(Stackup stackup);
    void AddSegment(const CopperSegment& segment);
    void AddArc(ArcInput arc);
    void AddVia(const CopperVia& via);
    void AddZone(ZoneInput zone);
    // See Copper::AreFillsStale (false unless set).
    void SetFillsStale(bool areFillsStale) noexcept { m_areFillsStale = areFillsStale; }

    // Puts every item in its order (the header's) and checks the rules. The builder is empty afterwards.
    [[nodiscard]] Copper Build();

private:
    // The zones, sorted by ID, with their fills, polygons, rings and points, into `copper`.
    void AddZones(Copper& copper);
    void CheckLayer(std::int32_t layer) const;
    void CheckNet(const std::optional<NetIndex>& net) const;

    std::size_t m_netCount = 0;
    Stackup m_stackup;
    std::vector<CopperSegment> m_segments;
    std::vector<ArcInput> m_arcs;
    std::vector<CopperVia> m_vias;
    bool m_areFillsStale = false;
    std::vector<ZoneInput> m_zones;
};

} // namespace perfboard::model
