// EngineKiface: KiCad's "kiface" object for the board editor, in a version with no windows.
//
// In the desktop app a kiface is the plug-in that creates the board editor's windows. KiCad's
// core code reaches it through the global function Kiface(), defined in EngineKiface.cpp.
// The engine never creates windows, so every window call here returns nothing.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <kiface_base.h>

namespace perfboard::kicad {

class EngineKiface final : public KIFACE_BASE
{
public:
    EngineKiface();

    // KiCad's names below (they override KiCad virtuals).
    bool OnKifaceStart(PGM_BASE* program, int ctlBits, KIWAY* kiway) override;
    void OnKifaceEnd() override;
    wxWindow* CreateKiWindow(wxWindow* parent, int classId, KIWAY* kiway, int ctlBits) override;
    void* IfaceOrAddress(int dataId) override;
};

} // namespace perfboard::kicad
