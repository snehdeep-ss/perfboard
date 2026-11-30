// The schematic worker's command line (split from Main.cpp, B884). See CommandLine.hpp.
//
// License: GPL-3.0-or-later (links KiCad).

#include "CommandLine.hpp"

#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>

namespace perfboard::schematic_worker {

namespace {

// readability's options, from args[3] on, each at most once.
std::optional<CommandLine> ParseReadabilityOptions(const std::span<char*> args, CommandLine line)
{
    for (std::size_t i = 3; i < args.size(); ++i) {
        const std::string_view option = args[i];
        if (option == "--overlaps" && !line.withOverlaps) {
            line.withOverlaps = true;
            continue;
        }
        if (i + 1 >= args.size()) {
            return std::nullopt;
        }
        if (option != "--signal-nets" || !line.signalNetsFile.empty()) {
            return std::nullopt;
        }
        line.signalNetsFile = args[++i];
    }
    return line;
}

// run's and replay's options, from args[first] on: --journal and --save-copy, each at most once; run's
// --check-overlaps.
std::optional<CommandLine> ParseSessionOptions(const std::span<char*> args, const std::size_t first,
                                               CommandLine line)
{
    std::size_t i = first;
    while (i < args.size()) {
        const std::string_view option = args[i];
        if (option == "--check-overlaps" && line.command == "run" && !line.isOverlapChecked) {
            line.isOverlapChecked = true; // a flag: no value follows
            ++i;
            continue;
        }
        if (i + 1 >= args.size()) {
            return std::nullopt;
        }
        if (option == "--journal" && line.journalFile.empty()) {
            line.journalFile = args[i + 1];
        } else if (option == "--save-copy" && line.newFolder.empty()) {
            line.newFolder = args[i + 1];
        } else {
            return std::nullopt;
        }
        i += 2;
    }
    return line;
}

// save-copy's new folder (args[3]) and its options from args[4] on (M8b3-T6): --kicad-target <release> and
// --accept-loss, each at most once; --accept-loss only with --kicad-target.
std::optional<CommandLine> ParseSaveCopyOptions(const std::span<char*> args, CommandLine line)
{
    if (args.size() < 4) {
        return std::nullopt;
    }
    line.newFolder = args[3];
    for (std::size_t i = 4; i < args.size(); ++i) {
        const std::string_view option = args[i];
        if (option == "--accept-loss" && !line.shouldAcceptLoss) {
            line.shouldAcceptLoss = true;
        } else if (option == "--kicad-target" && line.kicadTarget.empty() && i + 1 < args.size()) {
            line.kicadTarget = args[++i];
        } else {
            return std::nullopt;
        }
    }
    if (line.shouldAcceptLoss && line.kicadTarget.empty()) {
        return std::nullopt;
    }
    return line;
}

} // namespace

std::optional<CommandLine> ParseCommandLine(const std::span<char*> args)
{
    if (args.size() == 2 && std::string_view(args[1]) == "serve-pipe") {
        CommandLine line;
        line.command = args[1];
        return line;
    }
    if (args.size() < 3) {
        return std::nullopt;
    }
    CommandLine line;
    line.command = args[1];
    line.rootSheet = args[2];
    if (line.command == "run") {
        if (args.size() < 4) {
            return std::nullopt;
        }
        line.requests = args[3];
        return ParseSessionOptions(args, 4, line);
    }
    if (line.command == "replay") {
        return ParseSessionOptions(args, 3, line);
    }
    if (line.command == "readability") {
        return ParseReadabilityOptions(args, line);
    }
    if (line.command == "save-copy") {
        return ParseSaveCopyOptions(args, line);
    }
    const bool isErc = line.command == "erc";
    if (line.command != "netlist" && !isErc) {
        return std::nullopt;
    }
    for (std::size_t i = 3; i < args.size(); i += 2) {
        const std::string_view option = args[i];
        if (i + 1 >= args.size()) {
            return std::nullopt;
        }
        if (option == "--out" && line.outFile.empty()) {
            line.outFile = args[i + 1];
        } else if (option == "--kicad-netlist" && !isErc && line.kicadNetlistFile.empty()) {
            line.kicadNetlistFile = args[i + 1];
        } else {
            return std::nullopt;
        }
    }
    return line;
}

} // namespace perfboard::schematic_worker
