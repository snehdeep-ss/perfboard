// SchematicKiface: KiCad's "kiface" object for the schematic editor, in a version with no windows.
//
// KiCad's core reaches it through the global function Kiface(), defined in SchematicKiface.cpp. One process
// has one Kiface(), and KiCad's schematic code reads its settings as the schematic editor's
// (EESCHEMA_SETTINGS: the painter, field placement, the CLI loader; the M8b plan's K11). That is one reason
// the schematic half lives in its own program (ADR-0030).
//
// OnKifaceStart registers the settings in eeschema's own order (eeschema/eeschema.cpp:875-890):
// EESCHEMA_SETTINGS as this kiface's settings, then SYMBOL_EDITOR_SETTINGS, then the kiface's settings with
// the settings manager. It makes no job handler and keeps no KIWAY: the worker calls KiCad's code directly.
//
// Internal: includes KiCad headers.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <kiface_base.h>

namespace perfboard::kicad_sch {

class SchematicKiface final : public KIFACE_BASE
{
public:
    SchematicKiface();

    // KiCad's names below (they override KiCad virtuals).
    bool OnKifaceStart(PGM_BASE* program, int ctlBits, KIWAY* kiway) override;
    void OnKifaceEnd() override;
    wxWindow* CreateKiWindow(wxWindow* parent, int classId, KIWAY* kiway, int ctlBits) override;
    void* IfaceOrAddress(int dataId) override;
};

} // namespace perfboard::kicad_sch
