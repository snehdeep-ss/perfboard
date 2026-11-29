// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicKiface.hpp"

#include <eeschema_settings.h>
#include <kiway.h>
#include <pgm_base.h>
#include <settings/settings_manager.h>
#include <symbol_editor_settings.h>

namespace perfboard::kicad_sch {

SchematicKiface::SchematicKiface() : KIFACE_BASE("eeschema", KIWAY::FACE_SCH)
{
}

bool SchematicKiface::OnKifaceStart(PGM_BASE* program, const int ctlBits, KIWAY* /*kiway*/)
{
    // The settings manager owns each settings object once it is registered; this kiface keeps only a pointer
    // to its own (OnKifaceEnd forgets it).
    // NOLINTBEGIN(cppcoreguidelines-owning-memory): KiCad's API takes ownership of raw pointers.
    InitSettings(new EESCHEMA_SETTINGS);
    program->GetSettingsManager().RegisterSettings(new SYMBOL_EDITOR_SETTINGS);
    // NOLINTEND(cppcoreguidelines-owning-memory)
    // After the symbol editor's: migrating an old config file reads into both (eeschema.cpp:885-888).
    program->GetSettingsManager().RegisterSettings(KifaceSettings());
    return start_common(ctlBits);
}

void SchematicKiface::OnKifaceEnd()
{
    // The settings manager frees the settings; don't leave a pointer to them behind.
    InitSettings(nullptr);
    end_common();
}

wxWindow* SchematicKiface::CreateKiWindow(wxWindow* /*parent*/, int /*classId*/, KIWAY* /*kiway*/,
                                          int /*ctlBits*/)
{
    return nullptr; // the worker never opens windows
}

void* SchematicKiface::IfaceOrAddress(int /*dataId*/)
{
    return nullptr;
}

} // namespace perfboard::kicad_sch

// KiCad declares this global function (kiface_base.h) and calls it from its core code. It must live in the
// global namespace, so this is where the worker's kiface is created. Only programs made with
// perfboard_add_kicad_sch_program() link it; the board half has its own (kicad/EngineKiface.cpp).
KIFACE_BASE& Kiface()
{
    static perfboard::kicad_sch::SchematicKiface s_kiface;
    return s_kiface;
}
