#include "perfboard/model/Board.hpp"

#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace perfboard::model {

namespace {

Point ToPoint(const std::int32_t xNm, const std::int32_t yNm) noexcept
{
    return {core::Nm(xNm), core::Nm(yNm)};
}

template <typename T> std::size_t Bytes(const std::vector<T>& values) noexcept
{
    return values.capacity() * sizeof(T);
}

std::size_t Bytes(const std::vector<std::string>& texts) noexcept
{
    std::size_t bytes = texts.capacity() * sizeof(std::string);
    for (const std::string& text : texts) {
        bytes += text.capacity() > std::string().capacity() ? text.capacity() + 1 : 0; // only heap-held text
    }
    return bytes;
}

std::size_t Bytes(const std::vector<std::vector<Point>>& rings) noexcept
{
    std::size_t bytes = rings.capacity() * sizeof(std::vector<Point>);
    for (const std::vector<Point>& ring : rings) {
        bytes += ring.capacity() * sizeof(Point);
    }
    return bytes;
}

} // namespace

std::size_t Board::GetSearchBytes() const noexcept
{
    return Bytes(m_partXNm) + Bytes(m_partYNm) + Bytes(m_partDdeg) + Bytes(m_partFlags) +
           Bytes(m_partFirstPad) + Bytes(m_partPadCount) + Bytes(m_partFirstHole) + Bytes(m_partHoleCount) +
           Bytes(m_partLibCourtyard) + Bytes(m_padXNm) + Bytes(m_padYNm) + Bytes(m_padNet) +
           Bytes(m_padPart) + Bytes(m_holeLibBox) + Bytes(m_netFirst) + Bytes(m_netPads) +
           Bytes(m_partNetFirst) + Bytes(m_partNets);
}

std::size_t Board::GetTotalBytes() const noexcept
{
    return sizeof(Board) + GetSearchBytes() + Bytes(m_partExactPose) + Bytes(m_partReachNm) +
           Bytes(m_partsById) + Bytes(m_partsByRefdes) + Bytes(m_design.partIds) +
           Bytes(m_design.partRefdes) + Bytes(m_design.partNames) + Bytes(m_design.partSheets) +
           Bytes(m_design.partValues) + Bytes(m_design.partLibIds) + Bytes(m_design.padPinNames) +
           Bytes(m_design.padPinTypes) + Bytes(m_design.padNumbers) + Bytes(m_design.netNames) +
           Bytes(m_design.netHasZone) + Bytes(m_outlineRings) + Bytes(m_holeIsPlated);
}

std::optional<PartIndex> Board::FindPart(const std::string_view id) const noexcept
{
    const auto byId = [this](const std::uint32_t part) -> std::string_view { return m_design.partIds[part]; };
    const auto found = std::ranges::lower_bound(m_partsById, id, {}, byId);
    if (found == m_partsById.end() || byId(*found) != id) {
        return std::nullopt;
    }
    return PartIndex{*found};
}

std::span<const std::uint32_t> Board::FindPartsByRefdes(const std::string_view refdes) const noexcept
{
    const auto byRefdes = [this](const std::uint32_t part) -> std::string_view {
        return m_design.partRefdes[part];
    };
    const auto [first, last] = std::ranges::equal_range(m_partsByRefdes, refdes, {}, byRefdes);
    return {first, last};
}

std::optional<PartIndex> Board::FindPartByName(const std::string_view name) const noexcept
{
    const auto found = std::ranges::find(m_design.partNames, name);
    if (found == m_design.partNames.end()) {
        return std::nullopt;
    }
    return PartIndex{static_cast<std::uint32_t>(found - m_design.partNames.begin())};
}

SearchPose Board::GetPose(const PartIndex part) const noexcept
{
    return {ToPoint(m_partXNm[part.value], m_partYNm[part.value]), core::Ddeg(m_partDdeg[part.value])};
}

const ExactPose& Board::GetExactPoseConst(const PartIndex part) const noexcept
{
    return m_partExactPose[part.value];
}

bool Board::IsBottom(const PartIndex part) const noexcept
{
    return (m_partFlags[part.value] & k_bottom) != 0;
}

bool Board::IsLocked(const PartIndex part) const noexcept
{
    return (m_partFlags[part.value] & k_locked) != 0;
}

bool Board::IsCourtyardEstimated(const PartIndex part) const noexcept
{
    return (m_partFlags[part.value] & k_estimatedCourtyard) != 0;
}

CourtyardSource Board::GetCourtyardSource(const PartIndex part) const noexcept
{
    if (!IsCourtyardEstimated(part)) {
        return CourtyardSource::k_Kicad;
    }
    return (m_partFlags[part.value] & k_courtyardFromFab) != 0 ? CourtyardSource::k_FabLines
                                                               : CourtyardSource::k_Pads;
}

bool Board::IsLockedByGroup(const PartIndex part) const noexcept
{
    return (m_partFlags[part.value] & k_lockedByGroup) != 0;
}

bool Board::HasEdgeCuts(const PartIndex part) const noexcept
{
    return (m_partFlags[part.value] & k_hasEdgeCuts) != 0;
}

core::Nm Board::GetReach(const PartIndex part) const noexcept
{
    return core::Nm(m_partReachNm[part.value]);
}

Box Board::GetLibCourtyard(const PartIndex part) const noexcept
{
    return m_partLibCourtyard[part.value];
}

bool Board::IsAngleOffGrid(const PartIndex part) const noexcept
{
    return (m_partFlags[part.value] & k_angleOffGrid) != 0;
}

PadIndex Board::GetFirstPad(const PartIndex part) const noexcept
{
    return {m_partFirstPad[part.value]};
}

std::uint32_t Board::GetPadCount(const PartIndex part) const noexcept
{
    return m_partPadCount[part.value];
}

HoleIndex Board::GetFirstHole(const PartIndex part) const noexcept
{
    return {m_partFirstHole[part.value]};
}

std::uint32_t Board::GetHoleCount(const PartIndex part) const noexcept
{
    return m_partHoleCount[part.value];
}

Box Board::GetHoleLibBox(const HoleIndex hole) const noexcept
{
    return m_holeLibBox[hole.value];
}

bool Board::IsHolePlated(const HoleIndex hole) const noexcept
{
    return m_holeIsPlated[hole.value] != 0;
}

Point Board::GetLibPosition(const PadIndex pad) const noexcept
{
    return ToPoint(m_padXNm[pad.value], m_padYNm[pad.value]);
}

std::optional<NetIndex> Board::GetNet(const PadIndex pad) const noexcept
{
    const std::int32_t net = m_padNet[pad.value];
    return net < 0 ? std::nullopt : std::optional(NetIndex{static_cast<std::uint32_t>(net)});
}

PartIndex Board::GetPart(const PadIndex pad) const noexcept
{
    return {m_padPart[pad.value]};
}

Point Board::GetBoardPosition(const PadIndex pad) const noexcept
{
    return ApplyExact(GetLibPosition(pad), m_partExactPose[m_padPart[pad.value]]);
}

std::span<const std::uint32_t> Board::GetNetPads(const NetIndex net) const noexcept
{
    return std::span(m_netPads).subspan(m_netFirst[net.value],
                                        m_netFirst[net.value + 1] - m_netFirst[net.value]);
}

std::span<const std::uint32_t> Board::GetPartNets(const PartIndex part) const noexcept
{
    return std::span(m_partNets)
        .subspan(m_partNetFirst[part.value], m_partNetFirst[part.value + 1] - m_partNetFirst[part.value]);
}

} // namespace perfboard::model
