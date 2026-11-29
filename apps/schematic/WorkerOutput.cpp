// The schematic worker's output (split from Main.cpp, B884). See WorkerOutput.hpp.
//
// License: GPL-3.0-or-later (links KiCad).

#include "WorkerOutput.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"

#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>

namespace perfboard::schematic_worker {

using core::EngineException;
using core::ErrorCode;

void Print(FILE* stream, const std::string& text)
{
    static_cast<void>(std::fputs(text.c_str(), stream));
}

// Refuses a file that exists already: the worker never writes over one.
void CheckNewFile(const std::filesystem::path& file)
{
    if (std::filesystem::exists(file)) {
        throw EngineException(ErrorCode::k_Conflict,
                              "the file exists already (never written over): " + file.string());
    }
}

// Writes `text` as a NEW file: never over one.
void WriteNewFile(const std::filesystem::path& file, const std::string& text)
{
    CheckNewFile(file);
    std::ofstream out(file, std::ios::binary);
    out << text;
    out.close();
    if (!out) {
        throw EngineException(ErrorCode::k_IoError, "can't write " + file.string());
    }
}

void PrintError(const std::string_view code, const std::string_view message)
{
    Print(stderr, std::format("error ({}): {}\n", code, message));
}

} // namespace perfboard::schematic_worker
