// The schematic worker's read-only project commands (split from Main.cpp, B884). See ProjectCommands.hpp.
//
// License: GPL-3.0-or-later (links KiCad).

#include "ProjectCommands.hpp"

#include "WorkerOutput.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/SheetReadability.hpp"
#include "perfboard/schematic/ErcJson.hpp"
#include "perfboard/schematic/KicadNetlist.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/ReadabilityReport.hpp"

#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string>

namespace perfboard::schematic_worker {

namespace kicad_sch = perfboard::kicad_sch;
namespace schematic = perfboard::schematic;

namespace {

using core::EngineException;
using core::ErrorCode;

std::string ReadWholeFile(const std::filesystem::path& file)
{
    const std::ifstream in(file, std::ios::binary);
    if (!in) {
        throw EngineException(ErrorCode::k_NotFound, "can't read " + file.string());
    }
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace

void RunNetlist(const CommandLine& line)
{
    // Both output files are checked before anything is written, so a refusal leaves neither behind.
    for (const std::filesystem::path& file : {line.kicadNetlistFile, line.outFile}) {
        if (!file.empty()) {
            CheckNewFile(file);
        }
    }
    if (!line.kicadNetlistFile.empty() && !line.outFile.empty() &&
        std::filesystem::absolute(line.kicadNetlistFile) == std::filesystem::absolute(line.outFile)) {
        throw EngineException(ErrorCode::k_InvalidArgument, "--out and --kicad-netlist name the same file");
    }
    kicad_sch::SchematicLoader loader(line.rootSheet);
    const std::string kicadText = kicad_sch::ExportKicadNetlist(loader.GetSchematic());
    const std::string canonical =
        schematic::ToCanonicalText(schematic::MakeNetlist(schematic::ReadKicadNetlist(kicadText)));
    if (!line.kicadNetlistFile.empty()) {
        WriteNewFile(line.kicadNetlistFile, kicadText);
    }
    if (line.outFile.empty()) {
        Print(stdout, canonical);
    } else {
        WriteNewFile(line.outFile, canonical);
    }
}

void RunErcCommand(const CommandLine& line)
{
    if (!line.outFile.empty()) {
        CheckNewFile(line.outFile); // before the load, so a refusal costs nothing
    }
    kicad_sch::SchematicLoader loader(line.rootSheet);
    const std::string json = schematic::ToErcJson(kicad_sch::RunErc(loader));
    if (line.outFile.empty()) {
        Print(stdout, json);
    } else {
        WriteNewFile(line.outFile, json);
    }
}

void RunReadability(const CommandLine& line)
{
    kicad_sch::ReadabilityOptions options;
    if (!line.signalNetsFile.empty()) {
        options.signalNetPins = schematic::ReadSignalNetPins(ReadWholeFile(line.signalNetsFile));
    }
    options.withOverlaps = line.withOverlaps;
    kicad_sch::SchematicLoader loader(line.rootSheet);
    Print(stdout, kicad_sch::MeasureReadability(loader, options));
}

void RunSaveCopy(const CommandLine& line)
{
    kicad_sch::SchematicLoader loader(line.rootSheet);
    const kicad_sch::SavedCopy saved = kicad_sch::SaveSchematicCopy(loader, line.newFolder);
    Print(stdout, "saved: " + saved.folder.string() + "\n");
    for (const std::string& file : saved.files) {
        Print(stdout, "file: " + file + "\n");
    }
    Print(stdout,
          "note: the project's local settings (.kicad_prl: the editors' view state) are not copied\n");
    for (const kicad_sch::OlderSheet& older : saved.olderSheets) {
        Print(stdout,
              std::format("note: {} was written by KiCad file version {} (ours: {}); KiCad's load can "
                          "change an older file, so this first copy may differ from it in more than "
                          "its version (B516)\n",
                          older.file, older.fileVersion, saved.ourFileVersion));
    }
}

} // namespace perfboard::schematic_worker
