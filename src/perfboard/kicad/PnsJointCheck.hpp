// PnsJointCheck (internal, M7-T12p): checks, each time a DetailRouter is made, that taking a via out of
// KiCad's push-and-shove router's copy of the board splits the layers it joined (KiCad patch 0011, BACKLOG
// B344).
//
// Why: the router keeps a "joint" for each place where copper of one net meets, over a range of layers.
// Before the patch, taking a through via out of the root copy split its joint by layer, and then could merge
// it back into one: it did whenever a track was linked before the via, as on any drawn route. The router then
// called an F.Cu track and a B.Cu track that met at the gone via joined: Loom counted an open connection as
// routed, and its clean-up of loose copper left both track ends dangling (M7-T12g). DetailRouter::Restore
// (the fallback's try not kept) takes single vias out, so a KiCad upgrade that loses the patch must fail
// loudly, not quietly.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

namespace perfboard::kicad {

// Twice, on a scratch copy of the router's own each time (a root node, no board, its own net): one through
// via over layers 0 and 1 and a track on each layer ending on it, the via linked after both tracks, then
// between them (a via linked first never showed the bug). The via is taken out; each layer must then have its
// own joint there, holding its one track. Throws core::EngineException k_Internal if not (patch 0011 missing
// or broken). Changes nothing the router uses: it takes one KiCad item ID and a few router serial numbers,
// the same count every time, so routes don't change. Not timed alone (its test: under 1 ms).
void CheckViaRemovalSplitsJoint();

} // namespace perfboard::kicad
