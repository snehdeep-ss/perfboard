// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ModelBuilder.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/DesignReader.hpp"
#include "perfboard/kicad/FootprintRead.hpp"
#include "perfboard/kicad/ModelOrder.hpp"
#include "perfboard/kicad/OpenFacts.hpp"
#include "perfboard/kicad/PartFrame.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <board.h>
#include <chrono>
#include <cstddef>
#include <footprint.h>
#include <format>
#include <geometry/shape_poly_set.h>
#include <kiid.h>
#include <map>
#include <netinfo.h>
#include <optional>
#include <pad.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

std::string Text(const wxString& text)
{
    return text.utf8_string();
}

// Nets by name, net 0 (no net) left out: the names in order, and each KiCad net code's model index.
struct SortedNets
{
    std::vector<std::string> names;
    std::map<int, std::uint32_t> indexOfCode;
};

SortedNets SortNets(const BOARD& board)
{
    std::vector<std::pair<std::string, int>> nets;
    for (const NETINFO_ITEM* net : board.GetNetInfo()) {
        if (net->GetNetCode() > 0) {
            nets.emplace_back(Text(net->GetNetname()), net->GetNetCode());
        }
    }
    std::ranges::sort(nets);
    SortedNets sorted;
    sorted.names.reserve(nets.size());
    for (const auto& [name, code] : nets) {
        sorted.indexOfCode[code] = static_cast<std::uint32_t>(sorted.names.size());
        sorted.names.push_back(name);
    }
    return sorted;
}

// 1 if the model's courtyard box for this part disagrees with KiCad's own: at multiples of 90° (scale 1, on
// the 0.1° grid) it must be equal; at odd angles it must hold KiCad's box. Parts with a scale, an off-grid
// angle or no KiCad courtyard aren't checked (the search form doesn't scale; there is nothing to compare).
std::int64_t CourtyardMismatch(const FOOTPRINT& footprint, const model::Board& model,
                               const model::PartIndex part)
{
    const SHAPE_POLY_SET& courtyard = footprint.GetCourtyard(footprint.IsFlipped() ? B_CrtYd : F_CrtYd);
    const model::ExactPose& pose = model.GetExactPoseConst(part);
    if (courtyard.OutlineCount() == 0 || model.IsAngleOffGrid(part) || pose.scaleX != 1.0 ||
        pose.scaleY != 1.0) {
        return 0;
    }
    // KiCad's box from the outline's corners (its BBox() also adds the line width KiCad gives the outline).
    model::Box theirs{ToModelPoint(courtyard.COutline(0).CPoint(0)),
                      ToModelPoint(courtyard.COutline(0).CPoint(0))};
    for (int i = 0; i < courtyard.OutlineCount(); ++i) {
        const SHAPE_LINE_CHAIN& outline = courtyard.COutline(i);
        for (int k = 0; k < outline.PointCount(); ++k) {
            const model::Point p = ToModelPoint(outline.CPoint(k));
            theirs = {{std::min(theirs.min.x, p.x), std::min(theirs.min.y, p.y)},
                      {std::max(theirs.max.x, p.x), std::max(theirs.max.y, p.y)}};
        }
    }
    const model::Box ours = model::BoxAt(model.GetLibCourtyard(part), model.GetPose(part));
    if (model.GetPose(part).angle.GetValue() % 900 == 0) {
        return ours == theirs ? 0 : 1;
    }
    const bool holds = ours.min.x <= theirs.min.x && ours.min.y <= theirs.min.y &&
                       ours.max.x >= theirs.max.x && ours.max.y >= theirs.max.y;
    return holds ? 0 : 1;
}

// The footprint draws on the board edge: KiCad builds the board outline from its Edge.Cuts shapes too
// (BuildBoardPolygonOutlines, convert_shape_list_to_polygon.cpp).
bool HasEdgeCuts(const FOOTPRINT& footprint)
{
    return std::ranges::any_of(footprint.GraphicalItems(), [](const BOARD_ITEM* item) {
        return item->Type() == PCB_SHAPE_T && item->GetLayer() == Edge_Cuts;
    });
}

// What a refresh reads too (not the cold value and library ID: ReadPartAtLoad). The fab body only for a part
// with no courtyard (the builder needs it only there).
model::PartInput ReadPart(const FOOTPRINT& footprint)
{
    model::PartInput part;
    part.id = Text(footprint.m_Uuid.AsString());
    part.refdes = Text(footprint.GetReference());
    part.pose = PoseOf(footprint);
    part.isBottom = footprint.IsFlipped();
    part.isLocked = footprint.IsLocked();
    part.courtyard = LibCourtyard(footprint, part.pose);
    part.isLockedByGroup = IsLockedByGroup(footprint);
    part.reach = ReachNm(footprint);
    part.sheet = Text(footprint.GetSheetname());
    part.hasEdgeCuts = HasEdgeCuts(footprint);
    part.fabBody = part.courtyard ? std::nullopt : LibFabBody(footprint, part.pose);
    return part;
}

model::PartInput ReadPartAtLoad(const FOOTPRINT& footprint)
{
    model::PartInput part = ReadPart(footprint);
    part.value = Text(footprint.GetValue());
    part.libId = std::string(footprint.GetFPID().Format().c_str());
    return part;
}

// A pad as the builder takes it. Its copper only for a part with no courtyard (the builder needs it only
// there); its hole area for every pad with a drilled hole (D1-T13b: an obstacle on both sides).
model::PadInput ReadPad(const PAD& pad, const model::PartInput& part, const model::PartIndex index,
                        const std::optional<model::NetIndex> net)
{
    model::PadInput input{index, ToModelPoint(pad.GetLibraryPosition()), net,
                          part.courtyard ? std::nullopt
                                         : std::optional(ReadCopper(pad, part.pose, false).box)};
    if (pad.HasHole()) {
        input.libHole = ReadHoleArea(pad, part.pose);
        input.isPlatedHole = pad.GetAttribute() == PAD_ATTRIB::PTH;
    }
    return input;
}

model::PadInput ReadPadAtLoad(const PAD& pad, const model::PartInput& part, const model::PartIndex index,
                              const std::optional<model::NetIndex> net)
{
    model::PadInput input = ReadPad(pad, part, index, net);
    input.pinName = Text(pad.GetPinFunction());
    input.pinType = Text(pad.GetPinType());
    input.number = Text(pad.GetNumber());
    return input;
}

// The nets a copper zone of the board is on. Left out: rule areas, teardrops (KiCad keeps each one as a
// copper zone on its track's net, so they would mark signal nets: RoyalBlue54L has 263 of them on 63 nets)
// and a footprint's own zones.
std::vector<model::NetIndex> ZoneNets(const BOARD& board, const std::map<int, std::uint32_t>& indexOfCode)
{
    std::vector<model::NetIndex> nets;
    for (const ZONE* zone : board.Zones()) {
        const auto code = indexOfCode.find(zone->GetNetCode());
        if (!zone->GetIsRuleArea() && !zone->IsTeardropArea() && zone->IsOnCopperLayer() &&
            code != indexOfCode.end()) {
            nets.push_back({code->second});
        }
    }
    return nets;
}

// The board outline as KiCad builds it: each polygon's outer ring, then its holes, in KiCad's order (its arcs
// already short lines). A ring of fewer than 3 points has no inside and is left out. Empty: no closed
// outline.
std::vector<std::vector<model::Point>> OutlineRings(BOARD& board)
{
    SHAPE_POLY_SET outlines;
    // Not inferred: a board without a closed outline has none (KiCad's own fallback would guess a box).
    if (!board.GetBoardPolygonOutlines(outlines, /* aInferOutlineIfNecessary */ false)) {
        return {};
    }
    std::vector<std::vector<model::Point>> rings;
    const auto add = [&rings](const SHAPE_LINE_CHAIN& chain) {
        if (chain.PointCount() < 3) {
            return;
        }
        std::vector<model::Point>& ring = rings.emplace_back();
        ring.reserve(static_cast<std::size_t>(chain.PointCount()));
        for (int k = 0; k < chain.PointCount(); ++k) {
            ring.push_back(ToModelPoint(chain.CPoint(k)));
        }
    };
    for (int i = 0; i < outlines.OutlineCount(); ++i) {
        add(outlines.COutline(i));
        for (int h = 0; h < outlines.HoleCount(i); ++h) {
            add(outlines.CHole(i, h));
        }
    }
    return rings;
}

// L1-F3 (B612): the model keeps parts by their ID (model::Board::FindPart; BoardBuilder refuses a repeat), so
// two parts with one ID can't be modelled, and no ID is changed to make them (nothing is repaired). `sorted`
// is in ID order (SortedFootprints), so parts that share an ID are next to each other. Throws
// SharedPartIdsError (k_Conflict), naming them as the other shared-ID answers do (SharedIdItemsText).
void CheckPartIdsAreTheirOwn(const std::vector<FOOTPRINT*>& sorted)
{
    std::vector<SharedIdItem> shared;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const bool isShared = (i > 0 && sorted[i - 1]->m_Uuid == sorted[i]->m_Uuid) ||
                              (i + 1 < sorted.size() && sorted[i + 1]->m_Uuid == sorted[i]->m_Uuid);
        if (isShared) {
            shared.push_back({SharedIdItem::Kind::k_Footprint, Text(sorted[i]->m_Uuid.AsString()),
                              Text(sorted[i]->GetReference()), sorted[i]->m_Uuid == niluuid});
        }
    }
    if (!shared.empty()) {
        throw SharedPartIdsError(
            "not opened: two or more parts share one ID (" + SharedIdItemsText(shared) +
            "), and perfboard keeps parts by their ID, so it can't open this board as it "
            "is; nothing changed");
    }
}

} // namespace

ModelBuildResult BuildModel(BOARD& board)
{
    const auto start = std::chrono::steady_clock::now();
    const std::vector<FOOTPRINT*> footprints = SortedFootprints(board);
    CheckPartIdsAreTheirOwn(footprints);
    SortedNets nets = SortNets(board);
    const std::map<int, std::uint32_t> indexOfCode = std::move(nets.indexOfCode);
    model::BoardBuilder builder(std::move(nets.names));
    std::vector<const PAD*> padsInModelOrder;
    for (const FOOTPRINT* footprint : footprints) {
        const model::PartInput input = ReadPartAtLoad(*footprint);
        const model::PartIndex part = builder.AddPart(input);
        for (const PAD* pad : SortedPads(*footprint)) {
            const auto code = indexOfCode.find(pad->GetNetCode());
            builder.AddPad(ReadPadAtLoad(
                *pad, input, part,
                code == indexOfCode.end() ? std::nullopt : std::optional(model::NetIndex{code->second})));
            padsInModelOrder.push_back(pad);
        }
    }
    builder.MarkNetsWithZones(ZoneNets(board, indexOfCode));
    builder.SetOutline(OutlineRings(board));
    ReadDesign(board, footprints, indexOfCode, builder);
    ModelBuildResult result;
    result.model = builder.Build();
    for (std::uint32_t i = 0; i < padsInModelOrder.size(); ++i) {
        const PAD& pad = *padsInModelOrder[i];
        if (result.model.GetBoardPosition({i}) != ToModelPoint(pad.GetPosition())) {
            ++result.padMismatches;
        }
        const std::optional<model::NetIndex> net = result.model.GetNet({i});
        const std::string_view ours =
            net ? std::string_view(result.model.GetDesignConst().netNames[net->value]) : "";
        if (ours != (pad.GetNetCode() > 0 ? Text(pad.GetNetname()) : std::string())) {
            ++result.netMismatches;
        }
    }
    for (std::uint32_t p = 0; p < footprints.size(); ++p) {
        result.courtyardMismatches += CourtyardMismatch(*footprints[p], result.model, {p});
    }
    result.buildMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return result;
}

void RefreshParts(BOARD& board, model::Board& model, const std::span<const std::string> footprintIds)
{
    std::vector<model::PadInput> pads;
    bool isOutlineMoved = false;
    for (const std::string& id : footprintIds) {
        const std::optional<model::PartIndex> part = model.FindPart(id);
        const auto* footprint = dynamic_cast<const FOOTPRINT*>(
            board.ResolveItem(KIID(wxString::FromUTF8(id)), /* aAllowNullptrReturn */ true));
        if (!part || footprint == nullptr) {
            throw core::EngineException(core::ErrorCode::k_NotFound,
                                        "model refresh: no footprint with ID " + id);
        }
        const std::vector<const PAD*> sorted = SortedPads(*footprint);
        if (sorted.size() != model.GetPadCount(*part)) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "model refresh: footprint " + id + " has another number of pads now");
        }
        const model::PartInput input = ReadPart(*footprint);
        pads.clear();
        for (std::uint32_t i = 0; i < sorted.size(); ++i) {
            const std::optional<model::NetIndex> net = model.GetNet({model.GetFirstPad(*part).value + i});
            const std::string_view ours =
                net ? std::string_view(model.GetDesignConst().netNames[net->value]) : "";
            const std::string theirs =
                sorted[i]->GetNetCode() > 0 ? Text(sorted[i]->GetNetname()) : std::string();
            if (ours != theirs) {
                throw core::EngineException(
                    core::ErrorCode::k_Internal,
                    std::format("model refresh: a commit moved a pad of {} from net '{}' to '{}'", id, ours,
                                theirs));
            }
            pads.push_back(ReadPad(*sorted[i], input, *part, net));
        }
        isOutlineMoved = isOutlineMoved || input.hasEdgeCuts || model.HasEdgeCuts(*part);
        model::BoardBuilder::RefreshPart(model, *part, input, pads);
    }
    if (isOutlineMoved) {
        model::BoardBuilder::RefreshOutline(model, OutlineRings(board));
    }
}

} // namespace perfboard::kicad
