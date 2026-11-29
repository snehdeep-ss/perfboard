// EnginePgm: KiCad's global "program" object, in a version with no windows.
//
// KiCad's core expects exactly one program object (reached through Pgm()). The desktop apps
// provide a full one; this one only does what a program without windows needs. It is the same
// approach KiCad's own qa_drc_benchmark tool uses. HeadlessProgram creates and owns it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <pgm_base.h>

namespace perfboard::kicad {

class EnginePgm final : public PGM_BASE
{
public:
    // KiCad's name (it overrides a KiCad virtual). macOS "open file" events: not used here.
    void MacOpenFile(const wxString& /*fileName*/) override {}
};

} // namespace perfboard::kicad
