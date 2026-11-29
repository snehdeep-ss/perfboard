// PnsDrawing (internal, M7-T4, M7-T11): how DetailRouter draws one connection with KiCad's push-and-shove
// router (PNS): free (its first pad, the given layers in turn, straight for the end pad) or planned (the
// global router's start layer, waypoints and vias). DetailRouter.hpp says what each does and why; this file
// holds the PNS steps, so the class (making PNS's copy, the checks, reading the copper back) and the drawing
// read apart.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/PnsHeadless.hpp"

#include <layer_ids.h>
#include <pns_item.h>
#include <pns_node.h>
#include <pns_router.h>
#include <vector>

class PAD;

namespace perfboard::kicad {

// The two pads of a joined pair, as PNS's root copy holds them (a branch shares the root's items).
struct JoinedPads
{
    PNS::ITEM* from = nullptr;
    PNS::ITEM* to = nullptr;
};

// The two board pads of one connection: from, then to.
struct PadPair
{
    const PAD* from = nullptr;
    const PAD* to = nullptr;
};

// A connection with no plan: from its first pad, on `layers` in order, toward the named end (ADR-0020,
// point 2). A pair found joined, or drawn and joined, goes into `joined`, which every later route must keep
// joined (point 5).
[[nodiscard]] DrawTry DrawFree(PNS::ROUTER& router, ScreenFreeIface& iface, const PadPair& pads,
                               const std::vector<PCB_LAYER_ID>& layers, std::vector<JoinedPads>& joined);

// A planned connection (M7-T11): `connection`'s layer, waypoints and snap reach, already checked by Draw.
// `joined` as for DrawFree. M7-T12f: a try that followed its plan to the end but stopped within k_nearEnd of
// its end pad comes back marked DrawTry::isStuckNearEnd.
[[nodiscard]] DrawTry DrawPlanned(PNS::ROUTER& router, ScreenFreeIface& iface, const PadPair& pads,
                                  const DrawConnection& connection, std::vector<JoinedPads>& joined);

} // namespace perfboard::kicad
