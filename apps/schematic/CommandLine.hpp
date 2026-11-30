// The schematic worker's command line (split from Main.cpp by meaning, BACKLOG B884, M8b2-T7): its usage
// text, what a command line says, and the parser. Main.cpp's top comment says what each command does.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace perfboard::schematic_worker {

inline constexpr const char* k_usage =
    "usage:\n"
    "  perfboard-schematic netlist <root.kicad_sch> [--out <file>] [--kicad-netlist <file>]\n"
    "  perfboard-schematic save-copy <root.kicad_sch> <new folder> [--kicad-target <release>] "
    "[--accept-loss]\n"
    "  perfboard-schematic erc <root.kicad_sch> [--out <file>]\n"
    "  perfboard-schematic run <new | project folder | root.kicad_sch> <requests.jsonl> [--journal <file>]\n"
    "                          [--save-copy <new folder>] [--check-overlaps]\n"
    "  perfboard-schematic replay <journal> [--journal <file>] [--save-copy <new folder>]\n"
    "  perfboard-schematic readability <root.kicad_sch> [--signal-nets <file>] [--overlaps]\n"
    "  perfboard-schematic serve-pipe\n";

struct CommandLine
{
    std::string command; // "netlist", "save-copy", "erc", "run", "replay", "readability" or "serve-pipe"
    std::filesystem::path
        rootSheet;                 // run: "new", the project's folder or its root sheet; replay: the journal
    std::filesystem::path outFile; // netlist: the canonical text's file; erc: the JSON's; empty: stdout
    std::filesystem::path kicadNetlistFile; // netlist: KiCad's own text too; empty: not written
    std::filesystem::path newFolder;        // save-copy; run, replay: --save-copy's (empty: none)
    std::filesystem::path requests;         // run
    std::filesystem::path journalFile;      // run, replay: --journal's (empty: none)
    int answerFd = -1;                      // serve-pipe: the copy of the standard output for the answers
    std::filesystem::path signalNetsFile;   // readability: --signal-nets (empty: none)
    bool withOverlaps = false;              // readability: --overlaps
    bool isOverlapChecked = false;          // run: --check-overlaps
    std::string kicadTarget;                // save-copy: --kicad-target (M8b3-T6; empty: the newest format)
    bool shouldAcceptLoss = false;          // save-copy: --accept-loss (only with --kicad-target)
};

// The command line read, or nullopt when it is not one of the commands' forms (the caller prints k_usage).
[[nodiscard]] std::optional<CommandLine> ParseCommandLine(std::span<char*> args);

} // namespace perfboard::schematic_worker
