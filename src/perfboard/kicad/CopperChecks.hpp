// CopperChecks (M5-T15, B56): the copper read from a board (CopperReader.hpp) against KiCad's own answers,
// one item at a time, each disagreement counted (`hello`'s copper_mismatches; smoke fails unless 0, M5 exit
// check 21):
// - every track, arc and via of the board found in the copper, and none more; each length within 1 nm of
//   KiCad's (PCB_TRACK::GetLength; the model's own SegmentLength and ArcLengthNm);
// - a second path for what is only copied (model/Copper.hpp says which fields): per net (by name) and copper
//   layer, the sum of width times length read straight from KiCad's tracks and arcs, and per net the vias'
//   count, diameters and drills, against the copper's;
// - each arc's polyline equal, point by point, to KiCad's own (SHAPE_ARC::ConvertToPolyline at the board's
// max
//   error), its ends on the arc's circle and its middle points at the radius plus half KiCad's actual error
//   (shape_arc.cpp: the error is split on either side of the arc; on a small arc the actual error passes the
//   max error, as KiCad rounds the number of segments), each within 2 nm;
// - each via's copper layers (model::ViaLayers, from the stackup's order) equal to KiCad's;
// - each zone's fill on each layer: the same polygons and rings, every point equal to KiCad's, each polygon's
//   box equal to KiCad's box of its outline, and its area within 1 µm² or a millionth of KiCad's (KiCad sums
//   in floating point);
// - the stackup in use: the board's copper layers in KiCad's order, and every pair's height
//   (model::LayerDistance) equal to KiCad's BOARD_STACKUP::GetLayerDistance on it;
// - B56: every net's spanning tree over KiCad's copper islands (model::IslandSpanningTreeLength, on KiCad's
//   ratsnest clusters, with the copper's own track ends, vias and fill corners) against KiCad's ratsnest
//   length. A net with no zone must be equal. On a net with a zone, KiCad moves a line's end on a pour to the
//   pour's nearest corner (RN_NET::OptimizeRNEdges), which only shortens it: such a net is equal or longer in
//   the model ("explained"); shorter in the model is a mismatch. A routed net is one island (0 against 0), so
//   the trees bite on nets with two or more islands, counted apart (`netsWithIslands`).
// A cluster item the copper doesn't hold (a copper shape on a net, B647) takes KiCad's own anchors, and its
// net is counted apart.
//
// Reads only (it recomputes the ratsnest, as the board's own connectivity would). Use it on the board's
// thread.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <cstdint>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

struct CopperCheck
{
    // Each must be 0.
    std::int64_t itemMismatches = 0;   // tracks, arcs and vias of the board not found in the copper, or more
    std::int64_t lengthMismatches = 0; // tracks and arcs whose length is off KiCad's by more than 1 nm
    std::int64_t sumMismatches = 0;    // nets and layers whose sums read another way differ
    std::int64_t arcMismatches = 0;    // arcs whose polyline isn't KiCad's, or is off its circle
    std::int64_t viaLayerMismatches = 0;
    std::int64_t fillMismatches = 0;    // zones' fills on a layer that differ (or are missing)
    std::int64_t stackupMismatches = 0; // copper layers, and layer pairs whose height differs
    std::int64_t netMismatches = 0;     // nets with no zone whose tree differs; nets with one, shorter

    // What was compared.
    std::int64_t layerPairs = 0;
    std::int64_t netsChecked = 0;     // every net KiCad has a ratsnest for
    std::int64_t netsWithIslands = 0; // of them, nets with 2 or more copper islands (where a tree can differ)
    std::int64_t routedNets = 0;      // nets with tracks or vias and no zone
    std::int64_t routedNetsEqual = 0;
    std::int64_t zoneNets = 0; // nets with a copper zone (a pour, a teardrop or a part's own)
    std::int64_t zoneNetsEqual = 0;
    std::int64_t zoneNetsShorterInKicad = 0; // explained: KiCad moved a line's end along a pour
    std::int64_t netsWithOtherCopper = 0;    // nets with a copper shape the copper doesn't hold (B647)
    std::int64_t ringsBeyondFirst = 0;       // fill polygons' holes: 0 on KiCad's fractured fills
    std::int64_t zonesRenamed = 0;           // zones sharing an earlier zone's ID, kept as "<ID>#2" ...
    double largestArcOffNm = 0.0;            // the largest arc point's distance from where KiCad puts it

    // The first problems, for a person (at most 20).
    std::vector<std::string> problems;

    [[nodiscard]] std::int64_t Mismatches() const noexcept
    {
        return itemMismatches + lengthMismatches + sumMismatches + arcMismatches + viaLayerMismatches +
               fillMismatches + stackupMismatches + netMismatches;
    }
};

// `copper` read from this board (ReadCopper), `model` its model.
[[nodiscard]] CopperCheck CheckCopper(BOARD& board, const model::Board& model, const model::Copper& copper);

} // namespace perfboard::kicad
