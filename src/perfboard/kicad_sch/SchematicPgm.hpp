// SchematicPgm: KiCad's global "program" object for the schematic worker, with no windows.
//
// KiCad's core expects exactly one program object (reached through Pgm()). This one only does what a program
// with no windows needs, as the board half's EnginePgm (KiCad's own test programs do the same).
// SchematicProgram creates and owns it.
//
// Internal: includes KiCad headers.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <pgm_base.h>

namespace perfboard::kicad_sch {

class SchematicPgm final : public PGM_BASE
{
public:
    // KiCad's name (it overrides a KiCad virtual). macOS "open file" events: not used here.
    void MacOpenFile(const wxString& /*fileName*/) override {}
};

} // namespace perfboard::kicad_sch
