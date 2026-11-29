// The schematic worker's output to its streams and new files (split from Main.cpp by meaning, BACKLOG B884,
// M8b2-T7).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>

namespace perfboard::schematic_worker {

// `text` written to `stream` whole, or core::EngineException (k_IoError).
void Print(FILE* stream, const std::string& text);
// core::EngineException (k_AlreadyExists) when `file` is there already: the worker never writes over a file.
void CheckNewFile(const std::filesystem::path& file);
// `text` into the new file `file` (CheckNewFile first).
void WriteNewFile(const std::filesystem::path& file, const std::string& text);
// The one error line on stderr: "error (<code>): <message>".
void PrintError(std::string_view code, std::string_view message);

} // namespace perfboard::schematic_worker
