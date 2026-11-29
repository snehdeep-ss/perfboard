#include "perfboard/model/Digest.hpp"

#include "perfboard/core/Hash.hpp"

#include <array>
#include <bit>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::model {

namespace {

// FNV-1a over a sequence of fields, each with its length, so ("ab", "c") and ("a", "bc") differ. Numbers go
// in as 8 bytes in the machine's order (little-endian on everything we build for); doubles by their bits.
class Hasher
{
public:
    template <typename T> void Add(const std::vector<T>& values) noexcept
    {
        AddValue(static_cast<std::int64_t>(values.size()));
        for (const T& value : values) {
            AddValue(value);
        }
    }
    void AddValue(const std::int64_t value) noexcept
    {
        for (const char byte : std::bit_cast<std::array<char, sizeof(value)>>(value)) {
            m_hash = core::Fnv1a64Step(m_hash, static_cast<std::uint8_t>(byte));
        }
    }
    void AddValue(const std::int32_t value) noexcept { AddValue(static_cast<std::int64_t>(value)); }
    void AddValue(const std::int16_t value) noexcept { AddValue(static_cast<std::int64_t>(value)); }
    void AddValue(const std::uint32_t value) noexcept { AddValue(static_cast<std::int64_t>(value)); }
    void AddValue(const std::uint8_t value) noexcept { AddValue(static_cast<std::int64_t>(value)); }
    void AddValue(const double value) noexcept { AddValue(std::bit_cast<std::int64_t>(value)); }
    void AddValue(const Point& p) noexcept
    {
        AddValue(p.x.GetValue());
        AddValue(p.y.GetValue());
    }
    void AddValue(const Box& b) noexcept
    {
        AddValue(b.min);
        AddValue(b.max);
    }
    void AddValue(const ExactPose& pose) noexcept
    {
        AddValue(pose.anchor);
        AddValue(pose.angleDegrees);
        AddValue(pose.scaleX);
        AddValue(pose.scaleY);
    }
    void AddValue(const std::optional<NetIndex>& net) noexcept
    {
        AddValue(net ? static_cast<std::int64_t>(net->value) : std::int64_t{-1});
    }
    void AddValue(const CompactPoint& p) noexcept
    {
        AddValue(p.xNm);
        AddValue(p.yNm);
    }
    void AddValue(const StackLayer& layer) noexcept
    {
        AddValue(layer.number);
        AddValue(layer.name);
        AddValue(layer.copperThickness.GetValue());
        AddValue(layer.dielectricBelow.GetValue());
    }
    void AddValue(const CopperSegment& segment) noexcept
    {
        AddValue(segment.start);
        AddValue(segment.end);
        AddValue(segment.width.GetValue());
        AddValue(segment.layer);
        AddValue(segment.net);
    }
    void AddValue(const CopperArc& arc) noexcept
    {
        AddValue(arc.start);
        AddValue(arc.mid);
        AddValue(arc.end);
        AddValue(arc.centre);
        AddValue(arc.width.GetValue());
        AddValue(arc.layer);
        AddValue(arc.net);
    }
    void AddValue(const CopperVia& via) noexcept
    {
        AddValue(via.at);
        AddValue(via.diameter.GetValue());
        AddValue(via.drill.GetValue());
        AddValue(via.topLayer);
        AddValue(via.bottomLayer);
        AddValue(static_cast<std::uint8_t>(via.kind));
        AddValue(via.net);
    }
    void AddValue(const CopperZone& zone) noexcept
    {
        AddValue(zone.id);
        AddValue(zone.name);
        AddValue(zone.net);
        AddValue(zone.priority);
        AddValue(static_cast<std::int64_t>(zone.isTeardrop));
        AddValue(static_cast<std::int64_t>(zone.isInPart));
    }
    void AddValue(const CopperFill& fill) noexcept
    {
        AddValue(fill.zone);
        AddValue(fill.layer);
        AddValue(fill.firstPolygon);
        AddValue(fill.polygonCount);
    }
    void AddValue(const FillPolygon& polygon) noexcept
    {
        AddValue(polygon.firstRing);
        AddValue(polygon.ringCount);
        AddValue(polygon.box);
    }
    void AddValue(const std::string& text) noexcept
    {
        AddValue(static_cast<std::int64_t>(text.size()));
        for (const char c : text) {
            m_hash = core::Fnv1a64Step(m_hash, static_cast<std::uint8_t>(c));
        }
    }
    [[nodiscard]] std::uint64_t Get() const noexcept { return m_hash; }

private:
    std::uint64_t m_hash = core::k_fnvOffsetBasis;
};

// The design data beyond IDs, refdes and net names (M4-T10).
void AddDesign(Hasher& h, const Design& design) noexcept
{
    h.Add(design.partSheets);
    h.Add(design.partValues);
    h.Add(design.partLibIds);
    h.Add(design.padPinNames);
    h.Add(design.padPinTypes);
    h.Add(design.padNumbers);
    h.Add(design.netHasZone);
    h.Add(design.netClassOfNet);
    h.AddValue(static_cast<std::int64_t>(design.netClasses.size()));
    for (const NetClass& netClass : design.netClasses) {
        h.AddValue(netClass.name);
        h.AddValue(netClass.clearance.value_or(core::Nm(-1)).GetValue());
        h.AddValue(netClass.trackWidth.value_or(core::Nm(-1)).GetValue());
    }
    h.AddValue(static_cast<std::int64_t>(design.groups.size()));
    for (const Group& group : design.groups) {
        h.AddValue(group.id);
        h.AddValue(group.name);
        h.AddValue(static_cast<std::int64_t>(group.isNamed));
        h.AddValue(static_cast<std::int64_t>(group.isLocked));
        h.Add(group.parts);
    }
    h.AddValue(static_cast<std::int64_t>(design.ruleAreas.size()));
    for (const RuleArea& area : design.ruleAreas) {
        h.AddValue(area.id);
        h.AddValue(area.name);
        h.AddValue(static_cast<std::int64_t>(area.isNamed));
        h.Add(area.layers);
        h.AddValue(static_cast<std::int64_t>(area.outlines.size()));
        for (const std::vector<Point>& outline : area.outlines) {
            h.Add(outline);
        }
        h.AddValue(area.box);
        for (const bool flag : {area.noFootprints, area.noPads, area.noTracks, area.noVias, area.noZoneFills,
                                area.isPlacementArea}) {
            h.AddValue(static_cast<std::int64_t>(flag));
        }
        h.AddValue(static_cast<std::int64_t>(area.source));
        h.AddValue(area.sourceName);
        h.Add(area.parts);
        h.AddValue(static_cast<std::int64_t>(area.arePartsKnown));
    }
}

} // namespace

std::uint64_t Digest(const Board& board) noexcept
{
    Hasher h;
    h.Add(board.m_partXNm);
    h.Add(board.m_partYNm);
    h.Add(board.m_partDdeg);
    h.Add(board.m_partFlags);
    h.Add(board.m_partFirstPad);
    h.Add(board.m_partPadCount);
    h.Add(board.m_partFirstHole);
    h.Add(board.m_partHoleCount);
    h.Add(board.m_partLibCourtyard);
    h.Add(board.m_partExactPose);
    h.Add(board.m_partReachNm);
    h.Add(board.m_padXNm);
    h.Add(board.m_padYNm);
    h.Add(board.m_padNet);
    h.Add(board.m_padPart);
    h.Add(board.m_holeLibBox);
    h.Add(board.m_netFirst);
    h.Add(board.m_netPads);
    h.Add(board.m_partNetFirst);
    h.Add(board.m_partNets);
    h.AddValue(static_cast<std::int64_t>(board.m_outline.has_value()));
    h.AddValue(board.m_outline.value_or(Box{}));
    h.AddValue(static_cast<std::int64_t>(board.m_outlineRings.size()));
    for (const std::vector<Point>& ring : board.m_outlineRings) {
        h.Add(ring);
    }
    h.Add(board.m_design.partIds);
    h.Add(board.m_design.partRefdes);
    h.Add(board.m_design.netNames);
    h.Add(board.m_design.partNames);
    AddDesign(h, board.m_design);
    return h.Get();
}

std::uint64_t CopperDigest(const Copper& copper) noexcept
{
    Hasher h;
    h.Add(copper.m_stackup.layers);
    h.AddValue(static_cast<std::int64_t>(copper.m_stackup.isAssumed));
    h.AddValue(copper.m_stackup.whyAssumed);
    h.Add(copper.m_segments);
    h.Add(copper.m_arcs);
    h.Add(copper.m_arcPolylineFirst);
    h.Add(copper.m_arcPolylines);
    h.Add(copper.m_vias);
    h.Add(copper.m_zones);
    h.Add(copper.m_fills);
    h.Add(copper.m_polygons);
    h.Add(copper.m_ringFirst);
    h.Add(copper.m_ringPoints);
    return h.Get();
}

} // namespace perfboard::model
