// The schematic worker's read-only project commands (split from Main.cpp, B884). See ProjectCommands.hpp.
//
// License: GPL-3.0-or-later (links KiCad).

#include "ProjectCommands.hpp"

#include "WorkerOutput.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/ProjectFolder.hpp"
#include "perfboard/kicad_sch/SchematicDowngrade.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/SheetReadability.hpp"
#include "perfboard/schematic/ErcJson.hpp"
#include "perfboard/schematic/KicadNetlist.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/PipeProtocol.hpp"
#include "perfboard/schematic/ReadabilityReport.hpp"

#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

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

namespace {

// The worker's lines for a saved copy: "saved:", each "file:", and the notes.
void PrintSaved(const std::filesystem::path& folder, const std::vector<std::string>& files,
                const kicad_sch::SavedCopy& saved)
{
    Print(stdout, "saved: " + folder.string() + "\n");
    for (const std::string& file : files) {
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

std::string_view KindWord(const schematic::SchDowngradeKind kind)
{
    switch (kind) {
    case schematic::SchDowngradeKind::k_Approximate:
        return "approximate";
    case schematic::SchDowngradeKind::k_LeaveOut:
        return "leave out";
    case schematic::SchDowngradeKind::k_Block:
        return "block";
    }
    return "block"; // not reached: every kind is handled above
}

// M8b3-T6: the copy for an older KiCad. The newest copy is saved into a temporary folder, KiCad's downgrade
// makes the release's files from it, and those are written into the new folder; a refusal writes nothing.
void SaveCopyForTarget(const CommandLine& line, kicad_sch::SchematicLoader& loader)
{
    if (std::filesystem::exists(line.newFolder)) {
        throw EngineException(ErrorCode::k_Conflict,
                              "the folder exists already (never written into): " + line.newFolder.string());
    }
    const kicad_sch::TemporaryFolder scratch;
    const std::filesystem::path newest = scratch.GetPathConst() / "newest";
    const kicad_sch::SavedCopy saved = kicad_sch::SaveSchematicCopy(loader, newest);
    const schematic::SchDowngrade downgrade = kicad_sch::DowngradeSchematicCopy(
        newest, saved.rootSheet.filename().string(), scratch.GetPathConst() / "older",
        {line.kicadTarget, line.shouldAcceptLoss});
    Print(stdout, std::format("target: {} (schematic file {})\n", downgrade.target, downgrade.fileVersion));
    for (const schematic::SchDowngradeChange& change : downgrade.changes) {
        Print(stdout, std::format("change: {} ({}, {}){}\n", change.feature, change.count,
                                  KindWord(change.kind), change.detail.empty() ? "" : ": " + change.detail));
    }
    if (downgrade.outcome != schematic::SchDowngradeOutcome::k_Written) {
        throw EngineException(ErrorCode::k_Conflict,
                              "nothing written for " + downgrade.target + ": " + downgrade.reason);
    }
    std::vector<std::string> files;
    for (const auto& [file, bytes] : downgrade.files) {
        const std::filesystem::path target = line.newFolder / file;
        std::filesystem::create_directories(target.parent_path());
        WriteNewFile(target, bytes);
        files.push_back(file);
    }
    PrintSaved(std::filesystem::absolute(line.newFolder), files, saved);
}

} // namespace

void RunSaveCopy(const CommandLine& line)
{
    kicad_sch::SchematicLoader loader(line.rootSheet);
    if (!line.kicadTarget.empty()) {
        SaveCopyForTarget(line, loader);
        return;
    }
    const kicad_sch::SavedCopy saved = kicad_sch::SaveSchematicCopy(loader, line.newFolder);
    PrintSaved(saved.folder, saved.files, saved);
}

} // namespace perfboard::schematic_worker
