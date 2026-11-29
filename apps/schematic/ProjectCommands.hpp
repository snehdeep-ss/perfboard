// The schematic worker's commands on a project it opens read only: netlist, erc, readability, save-copy
// (split from Main.cpp by meaning, BACKLOG B884, M8b2-T7). Main.cpp's top comment says what each does. Each
// runs while KiCad runs (SchematicProgram) and throws core::EngineException on an error.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "CommandLine.hpp"

namespace perfboard::schematic_worker {

void RunNetlist(const CommandLine& line);
void RunErcCommand(const CommandLine& line);
void RunReadability(const CommandLine& line);
void RunSaveCopy(const CommandLine& line);

} // namespace perfboard::schematic_worker
