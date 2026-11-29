// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/RoutingReader.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/LayerLimits.hpp"
#include "perfboard/kicad/ModelOrder.hpp"
#include "perfboard/kicad/OwnKicadThread.hpp"
#include "perfboard/kicad/PartFrame.hpp"
#include "perfboard/kicad/PnsHeadless.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <board.h>
#include <board_design_settings.h>
#include <cstdint>
#include <footprint.h>
#include <ki_exception.h>
#include <lset.h>
#include <pad.h>
#include <pns_node.h>
#include <span>
#include <utility>
#include <vector>

namespace perfboard::kicad {

namespace {

// The pad's copper layers among `copper` (the board's), as a mask of KiCad's layer numbers.
std::uint64_t CopperLayerMask(const PAD& pad, const LSET& copper)
{
    std::uint64_t mask = 0;
    for (const PCB_LAYER_ID layer : LSET(pad.GetLayerSet() & copper).Seq()) {
        mask |= std::uint64_t{1} << static_cast<unsigned>(layer);
    }
    return mask;
}

// Each pad's copper box in its part's frame and its copper layers, in the model's pad order (each part's
// pads together, so a part's pose is read once).
void ReadPads(const std::vector<const PAD*>& pads, const LSET& copper, model::RoutingFacts& facts)
{
    facts.padLibCopper.reserve(pads.size());
    facts.padCopperLayers.reserve(pads.size());
    const FOOTPRINT* part = nullptr;
    model::ExactPose pose;
    for (const PAD* pad : pads) {
        if (pad->GetParentFootprint() != part) {
            part = pad->GetParentFootprint();
            pose = PoseOf(*part);
        }
        facts.padLibCopper.push_back(ReadCopper(*pad, pose, false).box);
        facts.padCopperLayers.push_back(CopperLayerMask(*pad, copper));
    }
}

model::BoardMinimums Minimums(const BOARD_DESIGN_SETTINGS& settings)
{
    model::BoardMinimums least;
    least.clearance = core::Nm(settings.m_MinClearance);
    least.trackWidth = core::Nm(settings.m_TrackMinWidth);
    least.viaDiameter = core::Nm(settings.m_ViasMinSize);
    least.throughDrill = core::Nm(settings.m_MinThroughDrill);
    least.holeClearance = core::Nm(settings.m_HoleClearance);
    least.holeToHole = core::Nm(settings.m_HoleToHoleMin);
    least.copperEdgeClearance = core::Nm(settings.m_CopperEdgeClearance);
    return least;
}

} // namespace

model::RoutingFacts ReadRouting(BOARD& board, const model::Board& model)
{
    const std::vector<const PAD*> pads = PadsInModelOrder(board);
    PB_ASSERT_ALWAYS(pads.size() == model.PadCount(), "ReadRouting: the model isn't this board's");
    model::RoutingFacts facts;
    const LSET boardCopper = board.GetEnabledLayers() & LSET::AllCuMask();
    ReadPads(pads, boardCopper, facts);
    std::vector<PCB_LAYER_ID> layers;
    for (const PCB_LAYER_ID layer : boardCopper.CuStack()) {
        layers.push_back(layer);
        model::CopperLayer copper;
        copper.number = static_cast<std::int32_t>(layer);
        copper.name = CopperLayerName(copper.number);
        copper.isClosedToTracks = board.GetLayerType(layer) == LT_POWER;
        facts.copperLayers.push_back(copper);
    }
    facts.minimums = Minimums(board.GetDesignSettings());

    const NetClassSizes netClassSizes(board.GetDesignSettings());
    ScreenFreeIface iface;
    iface.SetBoard(&board);
    PNS::NODE world;
    try {
        iface.SyncWorld(&world);
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad's router failed to copy the board: " + KicadErrorText(error));
    }
    facts.netSizes.reserve(model.NetCount() * layers.size());
    for (std::uint32_t net = 0; net < model.NetCount(); ++net) {
        PNS::ITEM* start = nullptr; // the net's first pad PNS has an item for
        for (const std::uint32_t pad : model.GetNetPads({net})) {
            start = world.FindItemByParent(pads[pad]);
            if (start != nullptr) {
                break;
            }
        }
        for (const PCB_LAYER_ID layer : layers) {
            facts.netSizes.push_back(ImportedSizes(iface, start, layer));
        }
    }
    LayerLimits limits = ReadLayerLimits(board, model, facts); // after the sizes: the stand-ins take them
    facts.netTrackLayers = std::move(limits.netTrackLayers);
    facts.netCanHaveVias = std::move(limits.netCanHaveVias);
    facts.placeRules = std::move(limits.placeRules);
    facts.rulesFile = limits.rulesFile;
    model::CheckRoutingFacts(facts, model);
    return facts;
}

model::RoutingFacts ReadRoutingApart(BOARD& board, const model::Board& model)
{
    model::RoutingFacts facts;
    RunOnOwnKicadThread([&] { facts = ReadRouting(board, model); }); // its IDs drawn there, not here (B447)
    return facts;
}

} // namespace perfboard::kicad
