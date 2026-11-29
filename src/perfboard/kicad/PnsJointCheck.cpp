// License: GPL-3.0-or-later (links KiCad).
//
// PnsJointCheck (M7-T12p): PnsJointCheck.hpp says what and why.

#include "perfboard/kicad/PnsJointCheck.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"

#include <array>
#include <cstdint>
#include <geometry/seg.h>
#include <math/vector2d.h>
#include <memory>
#include <netinfo.h>
#include <pns_joint.h>
#include <pns_layerset.h>
#include <pns_node.h>
#include <pns_segment.h>
#include <pns_via.h>
#include <string>
#include <utility>

namespace perfboard::kicad {

namespace {

constexpr int k_trackLengthNm = 1'000'000;
constexpr int k_trackWidthNm = 200'000;
constexpr int k_viaDiameterNm = 600'000;
constexpr int k_viaDrillNm = 300'000;
constexpr std::array<int, 2> k_layers{0, 1};

// Where the via comes among its two tracks when they are linked. Without the patch the layers merge again
// only when an item was linked before the via: a via linked first leaves, when it is unlinked, an empty joint
// with no layers, and nothing merges into that. A route links its first track, then the via, then the next
// track.
enum class ViaOrder : std::uint8_t {
    k_Last,
    k_Between,
};

// A track of `net` on `layer`, from `at` 1 mm away (each layer its own way, so only `at` is shared), added to
// `world`.
void AddTrack(PNS::NODE& world, const VECTOR2I& at, const int layer, NETINFO_ITEM& net)
{
    const VECTOR2I away = layer == k_layers[0] ? VECTOR2I(k_trackLengthNm, 0) : VECTOR2I(0, k_trackLengthNm);
    auto track = std::make_unique<PNS::SEGMENT>(SEG(at, at + away), &net);
    track->SetLayer(layer);
    track->SetWidth(k_trackWidthNm);
    const bool isAdded = world.Add(std::move(track));
    PB_ASSERT_ALWAYS(isAdded, "CheckViaRemovalSplitsJoint: KiCad's router refused a scratch track");
}

// What the joint on `layer` at `at` holds, if it isn't one track on that layer alone; empty if it is.
std::string WrongJoint(const PNS::NODE& world, const VECTOR2I& at, const int layer, NETINFO_ITEM& net)
{
    const PNS::JOINT* const joint = world.FindJoint(at, layer, &net);
    if (joint == nullptr) {
        return "no joint on layer " + std::to_string(layer);
    }
    const PNS_LAYER_RANGE layers = joint->Layers();
    if (layers.Start() != layer || layers.End() != layer || joint->LinkCount() != 1) {
        return "a joint over layers " + std::to_string(layers.Start()) + "-" + std::to_string(layers.End()) +
               " with " + std::to_string(joint->LinkCount()) + " items on layer " + std::to_string(layer);
    }
    return {};
}

// A scratch root node (no parent, as the router's copy of a board): a through via and a track on each of its
// layers, linked in `order`; then the via is taken out. What is wrong with the joints left at its place;
// empty if each layer has its own joint holding its one track.
std::string WrongAfterRemoval(const ViaOrder order, NETINFO_ITEM& net)
{
    PNS::NODE world;
    const VECTOR2I at(0, 0);
    auto via = std::make_unique<PNS::VIA>(at, PNS_LAYER_RANGE(k_layers[0], k_layers[1]), k_viaDiameterNm,
                                          k_viaDrillNm, &net);
    PNS::VIA* const viaInWorld = via.get();
    AddTrack(world, at, k_layers[0], net);
    if (order == ViaOrder::k_Between) {
        world.Add(std::move(via));
        AddTrack(world, at, k_layers[1], net);
    } else {
        AddTrack(world, at, k_layers[1], net);
        world.Add(std::move(via));
    }
    world.Remove(viaInWorld);
    for (const int layer : k_layers) {
        if (std::string wrong = WrongJoint(world, at, layer, net); !wrong.empty()) {
            return wrong;
        }
    }
    return {};
}

} // namespace

void CheckViaRemovalSplitsJoint()
{
    NETINFO_ITEM net(nullptr, wxT("perfboard-joint-check"), 1); // made first, so it outlives the nodes
    // Both orders are checked before any error, so one run without the patch shows each order that fails.
    std::string failed;
    for (const ViaOrder order : {ViaOrder::k_Last, ViaOrder::k_Between}) {
        const std::string wrong = WrongAfterRemoval(order, net);
        if (!wrong.empty()) {
            const std::string linked =
                order == ViaOrder::k_Last ? "linked last" : "linked between its tracks";
            failed.append(failed.empty() ? "" : "; ")
                .append("the via ")
                .append(linked)
                .append(": ")
                .append(wrong);
        }
    }
    if (!failed.empty()) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad's router left the layers of a removed via joined (" + failed +
                                        "): KiCad patch 0011 is missing or broken. Run scripts/bootstrap.sh, "
                                        "then scripts/build.sh");
    }
}

} // namespace perfboard::kicad
