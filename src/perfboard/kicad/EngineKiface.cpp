// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/EngineKiface.hpp"

namespace perfboard::kicad {

EngineKiface::EngineKiface() : KIFACE_BASE("perfboard_engine", KIWAY::FACE_PCB)
{
}

bool EngineKiface::OnKifaceStart(PGM_BASE* /*program*/, int /*ctlBits*/, KIWAY* /*kiway*/)
{
    return true;
}

void EngineKiface::OnKifaceEnd()
{
}

wxWindow* EngineKiface::CreateKiWindow(wxWindow* /*parent*/, int /*classId*/, KIWAY* /*kiway*/,
                                       int /*ctlBits*/)
{
    return nullptr; // the engine never opens windows
}

void* EngineKiface::IfaceOrAddress(int /*dataId*/)
{
    return nullptr;
}

} // namespace perfboard::kicad

// KiCad declares this global function (kiface_base.h) and calls it from its core code.
// It must live in the global namespace, so this is where the engine's kiface is created.
KIFACE_BASE& Kiface()
{
    static perfboard::kicad::EngineKiface s_kiface;
    return s_kiface;
}
