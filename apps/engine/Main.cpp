// perfboard-engine: entry point. Wiring and argument parsing only (docs/STRUCTURE.md).
//
//   perfboard-engine hello <board.kicad_pcb> [--no-drc | --drc-items] [--refill] [--currents <file.json>]
//       Loads a board with no windows, counts what's on it, checks how many connections are unrouted,
//       runs a full DRC, and prints a short JSON summary with timings (milestone M0). --drc-items (M5-T5)
//       adds every DRC finding with all its items, for scripts/drc-crosscheck.sh --items. --refill (M5-T10)
//       refills every copper pour first, in memory only (scripts/drc-crosscheck.sh --refill). --currents
//       (M5-T17) gives nets' currents, each with its source, for the too-thin check (HelloTooThin.hpp).
//   perfboard-engine run <board.kicad_pcb> <requests.jsonl> [--save-copy <new.kicad_pcb>]
//   [--count-time-limits] [--loom-via-prices <plan>,<search mm>]
//   [--loom-pass-prices <pass mm>,<take-out mm>,<memory mm>] [--loom-trace <file>] [--loom-cross-check]
//   [--loom-no-pour-joins]
//       Opens a session on the board and runs one request per line (apply, undo, optimize_placement, route,
//       fingerprint, journal, footprints; kernel/JsonCodec.hpp); prints one JSON result per line. Blank lines
//       and lines starting with '#' are skipped. `route` runs the Freerouting that scripts/get-freerouting.sh
//       put in build/tools/ (found from this program's own folder, build/<type>/bin).
//   perfboard-engine replay <board.kicad_pcb> <file.jsonl> [--score] [--save-copy <new.kicad_pcb>]
//       Re-runs the last journal line in the file (e.g. the output of `run`) on a fresh load and prints
//       {"replay": {"fingerprint_match": ...}}. If it matches: --score prints the placement's score
//       ({"placement": ...}, kernel/PlacementScore.hpp: our model's terms and the fixed parts moved, D1-T17).
//   --count-time-limits (run; M7-T12b): Loom also counts the times KiCad's router stopped a step at a
//       clock limit, in the route line's "loom" ("limits_fired"), for check runs: it costs 6-13 % of Loom's
//       time.
//   --loom-via-prices (run; M7-T12i): Loom's two via prices for this run, for the tuning round and tests:
//       the global plan's (hundredths of a grid cell, 0 to 100000) and our own search's (whole mm of track,
//       0 to 1000), as "900,6". Without it Loom's own prices hold (kernel::LoomPrices).
//   --loom-pass-prices (run; M7b-T12): the three prices of Loom's passes for this run, for the tuning round
//       and tests, each in whole mm of track (0 to 1000): going through another net's piece (times the pass
//       number), more for each earlier take-out of that net, and more for each earlier take-out in that place
//       (the memory of crowded places; 0: it costs nothing), as "5,5,5". Without it Loom's own prices hold
//       (kernel::LoomPrices). It goes with --loom-via-prices: each sets its own prices.
//   --loom-trace (run; M7b-T2): Loom writes a trace of each route to <file> (kernel/LoomTrace.hpp: one JSON
//       line per event: the route, each stage, each try of our search and each piece our exact check
//       refused, each try of the fallback, what was left with a look at it on an empty board, KiCad's own
//       list of what is left; the kernel's README lists the events). The file is emptied first; it may not
//       be the board or the request file, or a file with other text in it (refused, exit 1). The trace never
//       changes a route, but one: a route cut short by its time_budget_ms can stop at another place (the
//       trace's work takes time, as a slower machine would). It never costs a route: if the file can't be
//       written, the trace stops (said on stderr) and the route goes on.
//   --loom-cross-check (run; M7b-T7): after each Loom route, every piece of it is given to KiCad's router's
//       own collision check (kicad/LoomCrossCheck.hpp), and the route line's "loom" gets "cross_check": the
//       pieces checked, the differences and each one with what it hit. For tests, count sheets and check
//       runs.
//   --loom-no-pour-joins (run; L1-V2): Loom lays no power or ground join (kernel::SessionOptions::
//       isJoiningPours off): every route is the route before the via fix. For check runs that compare the
//       two.
//   --save-copy (run, replay; D1-T17, BACKLOG B20): at the end, writes the board as a NEW KiCad board file
//       with a copy of its project (kicad/BoardWriter.hpp), only under the build folder (two folders up from
//       this program's own) and never over a file; prints {"saved_copy": "<path>"}.
//   perfboard-engine serve --board-root <dir> [--listen <address>] [--max-message-mb N]
//                        [--max-journal-entries N]   (per session; default 20000, 0: no limit, max 100000000)
//                        [--max-journal-mb N]   (L1-F2: each session's undo memory in MB of 1,000,000 bytes;
//                                                default 600, 0: no limit, max 1000000)
//                        [--loom-cross-check]
//       Serves the gRPC API (proto/perfboard/engine/v2, src/perfboard/api/README.md) until SIGTERM or
//       SIGINT, then exits 0 (or 4 if a job did not end within 30 s of the signal: B601). Opens only
//       boards inside <dir>. Address: unix:<absolute path> (default: engine.sock in the engine's data folder,
//       ~/.local/share/perfboard/engine, or $PERFBOARD_ENGINE_DATA) or 127.0.0.1:<port>; nothing else (local
//       only). It refuses a socket path another live engine listens on (exit 1, B450).
//       --loom-cross-check (M7b-T9): as run's, for every session; the route report's LoomCounts then has
//       "cross_check" (the pieces and the differences, counted). For count sheets, not for timed runs.
//       M8b-T8: a schematic session starts the schematic worker, perfboard-schematic, from this program's own
//       folder (`serve-pipe`, one per session; its standard error goes to this program's).
//   perfboard-engine --version
//       L1-T10: prints, in plain lines, perfboard's version, the engine's commit, the KiCad it is built on
//       (by name and commit), the board file versions it reads and writes, and where its source is published
//       (api::VersionLines; every SessionInfo's engine_facts holds the same). Starts no KiCad: the same lines
//       on every run and machine.
// Everything goes to stdout; the engine writes no file but --save-copy's and --loom-trace's (redirect stdout
// to keep it).
// `serve` creates only its socket file and removes it on exit.
//
// Exit codes: 0 ok, 1 error (message on stderr), 2 bad command line, 3 a request line was malformed or
// the replay did not match, 4 serve: a job did not end within 30 s of SIGTERM or SIGINT, so the engine ended
// without it (api::k_exitJobStuckAtStop).
//
// License: GPL-3.0-or-later (links KiCad).

#include "BuildStamp.hpp"
#include "Hello.hpp"
#include "perfboard/api/BoardThread.hpp"
#include "perfboard/api/EngineFacts.hpp"
#include "perfboard/api/EngineServer.hpp"
#include "perfboard/api/EngineService.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/PlacementScore.hpp"
#include "perfboard/kernel/RequestRunner.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardWriter.hpp"
#include "perfboard/kicad/HeadlessProgram.hpp"
#include "perfboard/kicad/KicadFacts.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"

#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <istream>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace kernel = perfboard::kernel;

constexpr const char* k_usage =
    "usage: perfboard-engine hello <board.kicad_pcb> [--no-drc | --drc-items] [--refill]\n"
    "                              [--currents <file.json>]\n"
    "       perfboard-engine run <board.kicad_pcb> <requests.jsonl> [--save-copy <new.kicad_pcb>]\n"
    "                            [--count-time-limits] [--loom-via-prices <plan>,<search mm>]\n"
    "                            [--loom-pass-prices <pass mm>,<take-out mm>,<memory mm>]\n"
    "                            [--loom-trace <file>] [--loom-cross-check] [--loom-no-pour-joins]\n"
    "       perfboard-engine replay <board.kicad_pcb> <file.jsonl> [--score] [--save-copy <new.kicad_pcb>]\n"
    "       perfboard-engine serve --board-root <dir> [--listen <address>] [--max-message-mb N]\n"
    "                              [--max-journal-entries N] [--max-journal-mb N] [--loom-cross-check]\n"
    "       perfboard-engine --version\n";

struct CommandLine
{
    std::string command; // "hello", "run", "replay" or "serve"
    std::string boardPath;
    std::string filePath;              // run, replay
    bool shouldRunDrc = true;          // hello: not with --no-drc
    bool shouldListDrcItems = false;   // hello: --drc-items
    bool shouldRefill = false;         // hello: --refill (M5-T10)
    std::string currentsFile;          // hello: --currents's file (M5-T17; empty: none)
    std::string saveCopy;              // run, replay: --save-copy's file (empty: none)
    bool shouldScore = false;          // replay: --score
    bool isCountingTimeLimits = false; // run: --count-time-limits
    kernel::LoomPrices loomPrices;     // run: --loom-via-prices and --loom-pass-prices
    bool hasLoomPrices = false;        // --loom-via-prices was given (once at most)
    bool hasLoomPassPrices = false;    // --loom-pass-prices was given (once at most)
    std::string loomTrace;             // run: --loom-trace's file (empty: none)
    bool isCrossCheckingLoom = false;  // run, serve: --loom-cross-check
    bool isJoiningPours = true;        // run: not with --loom-no-pour-joins
    // serve
    std::string boardRoot;
    std::string listen;
    int maxMessageMb = 64;
    std::uint64_t maxJournalEntries = 0; // serve: per session (0: no limit); run and replay: always 0
    std::uint64_t maxJournalBytes = 0;   // serve: per session (L1-F2; 0: no limit); run and replay: always 0
};

// `count` whole numbers split by commas, each from 0 to `max`; nothing if the text isn't that.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): how many, then how big
std::optional<std::vector<std::int64_t>> ParseNumbers(const std::string_view text, const std::size_t count,
                                                      const std::int64_t max)
{
    std::vector<std::int64_t> numbers;
    std::string_view rest = text;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t comma = rest.find(',');
        const bool isLast = i + 1 == count;
        if (isLast != (comma == std::string_view::npos)) {
            return std::nullopt; // a comma too few or too many
        }
        const std::string_view one = rest.substr(0, comma);
        std::int64_t number = 0;
        const auto [end, error] = std::from_chars(one.data(), one.data() + one.size(), number);
        if (error != std::errc() || end != one.data() + one.size() || number < 0 || number > max) {
            return std::nullopt;
        }
        numbers.push_back(number);
        rest = isLast ? std::string_view() : rest.substr(comma + 1);
    }
    return numbers;
}

// --loom-via-prices' value, "<plan>,<search mm>" (the file's header), into `prices`; false if it isn't that.
bool ParseLoomViaPrices(const std::string_view text, kernel::LoomPrices& prices)
{
    constexpr std::int64_t k_maxPlanVia = 100'000;
    constexpr std::int64_t k_maxSearchViaMm = 1'000;
    const std::optional<std::vector<std::int64_t>> numbers = ParseNumbers(text, 2, k_maxPlanVia);
    if (!numbers || (*numbers)[1] > k_maxSearchViaMm) {
        return false;
    }
    prices.planVia = (*numbers)[0];
    prices.searchViaNm = (*numbers)[1] * perfboard::core::k_nmPerMm;
    return true;
}

// --loom-pass-prices' value, "<pass mm>,<take-out mm>,<memory mm>" (the file's header), into `prices`; false
// if it isn't that.
bool ParseLoomPassPrices(const std::string_view text, kernel::LoomPrices& prices)
{
    constexpr std::int64_t k_maxPassPriceMm = 1'000;
    const std::optional<std::vector<std::int64_t>> numbers = ParseNumbers(text, 3, k_maxPassPriceMm);
    if (!numbers) {
        return false;
    }
    prices.passNm = (*numbers)[0] * perfboard::core::k_nmPerMm;
    prices.takeOutNm = (*numbers)[1] * perfboard::core::k_nmPerMm;
    prices.memoryNm = (*numbers)[2] * perfboard::core::k_nmPerMm;
    return true;
}

// One of run's two price switches (--loom-via-prices, --loom-pass-prices) into line.loomPrices; false if its
// value is wrong or it was given before. Each sets only its own prices, so the two go together.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the switch's name, then its value
bool ParseLoomPriceOption(const std::string_view name, const std::string_view value, CommandLine& line)
{
    const bool isVia = name == "--loom-via-prices";
    bool& isGiven = isVia ? line.hasLoomPrices : line.hasLoomPassPrices;
    if (isGiven) {
        return false;
    }
    isGiven = true;
    return isVia ? ParseLoomViaPrices(value, line.loomPrices) : ParseLoomPassPrices(value, line.loomPrices);
}

// serve's default address: a socket in the engine's own folder, the one HeadlessProgram already uses for
// KiCad's settings (not $XDG_RUNTIME_DIR; PERFBOARD_ENGINE_DATA moves it, B450). Without HOME or that
// variable (empty counts as unset, as EngineDataFolder() reads it), none: --listen must be given.
std::string DefaultListen()
{
    // NOLINTBEGIN(concurrency-mt-unsafe): read once, before any thread
    const char* named = std::getenv("PERFBOARD_ENGINE_DATA");
    const bool hasFolder = std::getenv("HOME") != nullptr || (named != nullptr && *named != '\0');
    // NOLINTEND(concurrency-mt-unsafe)
    return hasFolder ? "unix:" + (perfboard::kicad::EngineDataFolder() / "engine.sock").string()
                     : std::string();
}

// `value` as a whole number from 0 to `max`; nothing if it isn't one.
std::optional<std::uint64_t> WholeNumber(const std::string_view value, const std::uint64_t max)
{
    std::uint64_t number = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc() || end != value.data() + value.size() || number > max) {
        return std::nullopt;
    }
    return number;
}

// One of serve's options with a value: its name and the value after it.
struct ServeOption
{
    std::string_view name;
    std::string_view value;
};

// `option` into `line`; false if its name is unknown or its value is wrong.
bool ReadServeOption(const ServeOption& option, CommandLine& line)
{
    const auto [name, value] = option;
    if (name == "--board-root") {
        line.boardRoot = value;
    } else if (name == "--listen") {
        line.listen = value;
    } else if (name == "--max-message-mb") {
        const std::optional<std::uint64_t> megabytes = WholeNumber(value, 1024);
        if (!megabytes || *megabytes < 1) {
            return false;
        }
        line.maxMessageMb = static_cast<int>(*megabytes);
    } else if (name == "--max-journal-entries") {
        const std::optional<std::uint64_t> entries =
            WholeNumber(value, perfboard::api::k_maxJournalEntriesLimit);
        if (!entries) {
            return false;
        }
        line.maxJournalEntries = *entries;
    } else if (name == "--max-journal-mb") {
        const std::optional<std::uint64_t> megabytes =
            WholeNumber(value, perfboard::api::k_maxJournalMbLimit);
        if (!megabytes) {
            return false;
        }
        line.maxJournalBytes = *megabytes * 1'000'000;
    } else {
        return false;
    }
    return true;
}

// serve's options; nothing if one is wrong. The default address is a socket in the engine's own folder.
std::optional<CommandLine> ParseServe(const std::span<char*> args)
{
    CommandLine line;
    line.command = "serve";
    line.maxJournalEntries = perfboard::api::k_defaultMaxJournalEntries;
    line.maxJournalBytes = kernel::k_defaultMaxJournalBytes;
    line.listen = DefaultListen();
    // The one switch with no value, once, anywhere; the rest are pairs of a name and its value.
    std::vector<std::string_view> rest;
    for (const char* arg : args.subspan(2)) {
        if (std::string_view(arg) == "--loom-cross-check" && !line.isCrossCheckingLoom) {
            line.isCrossCheckingLoom = true;
        } else {
            rest.emplace_back(arg);
        }
    }
    if (rest.size() % 2 != 0) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < rest.size(); i += 2) {
        if (!ReadServeOption({.name = rest[i], .value = rest[i + 1]}, line)) {
            return std::nullopt;
        }
    }
    if (line.boardRoot.empty() || !perfboard::api::IsLocalAddress(line.listen)) {
        return std::nullopt;
    }
    return line;
}

// run's and replay's options (after the file) into `line`. False if one is wrong.
bool ParseFileOptions(const std::span<char*> args, CommandLine& line)
{
    for (std::size_t i = 4; i < args.size(); ++i) {
        const std::string_view name(args[i]);
        if (name == "--save-copy" && i + 1 < args.size() && line.saveCopy.empty()) {
            line.saveCopy = args[++i];
        } else if (name == "--score" && line.command == "replay" && !line.shouldScore) {
            line.shouldScore = true;
        } else if (name == "--count-time-limits" && line.command == "run" && !line.isCountingTimeLimits) {
            line.isCountingTimeLimits = true;
        } else if (name == "--loom-cross-check" && line.command == "run" && !line.isCrossCheckingLoom) {
            line.isCrossCheckingLoom = true;
        } else if (name == "--loom-no-pour-joins" && line.command == "run" && line.isJoiningPours) {
            line.isJoiningPours = false;
        } else if ((name == "--loom-via-prices" || name == "--loom-pass-prices") && line.command == "run" &&
                   i + 1 < args.size()) {
            if (!ParseLoomPriceOption(name, args[++i], line)) {
                return false;
            }
        } else if (name == "--loom-trace" && line.command == "run" && i + 1 < args.size() &&
                   line.loomTrace.empty()) {
            line.loomTrace = args[++i];
            if (line.loomTrace.empty()) {
                return false;
            }
        } else {
            return false;
        }
    }
    return true;
}

// Returns nothing if the command line is wrong.
std::optional<CommandLine> ParseCommandLine(const std::span<char*> args)
{
    if (args.size() >= 2 && std::string_view(args[1]) == "serve") {
        return ParseServe(args);
    }
    if (args.size() < 3) {
        return std::nullopt;
    }
    CommandLine line;
    line.command = args[1];
    line.boardPath = args[2];
    if (line.command == "hello") {
        for (std::size_t k = 3; k < args.size(); ++k) {
            const std::string_view arg(args[k]);
            if (arg == "--no-drc") {
                line.shouldRunDrc = false;
            } else if (arg == "--drc-items") {
                line.shouldListDrcItems = true;
            } else if (arg == "--refill") {
                line.shouldRefill = true;
            } else if (arg == "--currents" && k + 1 < args.size() && line.currentsFile.empty()) {
                line.currentsFile = args[++k];
            } else {
                return std::nullopt;
            }
        }
        // Items with no DRC mean nothing, so the two together are refused.
        return (line.shouldRunDrc || !line.shouldListDrcItems) ? std::optional(line) : std::nullopt;
    }
    if ((line.command == "run" || line.command == "replay") && args.size() >= 4) {
        line.filePath = args[3];
        return ParseFileOptions(args, line) ? std::optional(line) : std::nullopt;
    }
    return std::nullopt;
}

// The build folder: two folders up from this program's own (build/<type>/bin). Empty if the program's path
// can't be read.
std::filesystem::path BuildFolder()
{
    std::error_code error;
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::filesystem::path() : self.parent_path().parent_path().parent_path();
}

// Where scripts/get-freerouting.sh puts Freerouting: build/tools/. Empty if the program's path can't be read
// (the route step then answers ROUTER_UNAVAILABLE).
std::filesystem::path DefaultRouterLauncher()
{
    const std::filesystem::path build = BuildFolder();
    return build.empty() ? build : perfboard::kicad::FreeroutingIn(build / "tools");
}

// M8b-T8: the schematic worker, beside this program in bin/ (empty if the program's path can't be read: a
// schematic OpenSession then answers SCHEMATIC_WORKER_UNAVAILABLE).
std::filesystem::path DefaultSchematicWorker()
{
    std::error_code error;
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::filesystem::path() : self.parent_path() / "perfboard-schematic";
}

std::string SavedCopyLine(const std::string& target)
{
    return nlohmann::json{{"saved_copy", target}}.dump();
}

// The build this engine came from, for the journal header (BuildStamp.hpp).
kernel::SessionOptions BuildInfo()
{
    kernel::SessionOptions options{perfboard::engine_app::BuildEngineCommit(),
                                   perfboard::engine_app::BuildKicadCommit(), false};
    options.routerLauncher = DefaultRouterLauncher();
    return options;
}

// What this engine is (L1-T10): the build stamp and its KiCad's facts, for --version and every SessionInfo.
perfboard::api::EngineFacts BuildFacts()
{
    return {.version = perfboard::engine_app::BuildVersion(),
            .engineCommit = perfboard::engine_app::BuildEngineCommit(),
            .kicadCommit = perfboard::engine_app::BuildKicadCommit(),
            .sourceAddress = perfboard::engine_app::BuildSourceAddress(),
            .kicad = perfboard::kicad::ReadKicadFacts()};
}

std::ifstream OpenInput(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_IoError, "can't read " + path);
    }
    return in;
}

// Reads one line, keeping at most `maxBytes` + 1 bytes of it (the rest is skipped), so a huge line can't
// fill memory; the codec then reports it as too long. False at the end of the input.
bool ReadLine(std::istream& in, std::string& line, const std::size_t maxBytes)
{
    line.clear();
    char c = 0;
    bool isAny = false;
    while (in.get(c) && c != '\n') {
        isAny = true;
        if (line.size() <= maxBytes) {
            line.push_back(c);
        }
    }
    return isAny || c == '\n';
}

void PrintLine(const std::string& line)
{
    static_cast<void>(std::fputs((line + "\n").c_str(), stdout));
}

int RunRequests(const CommandLine& command)
{
    std::ifstream in = OpenInput(command.filePath);
    kernel::SessionOptions options = BuildInfo();
    options.isCountingTimeLimits = command.isCountingTimeLimits;
    options.loomPrices = command.loomPrices;
    options.loomTracePath = command.loomTrace;
    options.isCrossCheckingLoom = command.isCrossCheckingLoom;
    options.isJoiningPours = command.isJoiningPours;
    kernel::Session session(command.boardPath, options);
    bool isAnyBad = false;
    std::string line;
    for (int number = 1; ReadLine(in, line, kernel::k_maxLineBytes); ++number) {
        if (line.find_first_not_of(" \t\r") == std::string::npos || line.front() == '#') {
            continue;
        }
        const kernel::ParsedRequest parsed = kernel::ParseRequestLine(line);
        if (!parsed.request) {
            isAnyBad = true;
            PrintLine(
                kernel::ErrorLine("BAD_REQUEST", "line " + std::to_string(number) + ": " + parsed.error));
            continue;
        }
        PrintLine(kernel::AnswerRequest(session, *parsed.request));
    }
    if (!command.saveCopy.empty()) {
        session.SaveCopy(command.saveCopy);
        PrintLine(SavedCopyLine(command.saveCopy));
    }
    return isAnyBad ? 3 : 0;
}

int Replay(const CommandLine& command)
{
    std::ifstream in = OpenInput(command.filePath);
    // The LAST journal line counts. If it is broken, say so: never fall back to an older journal.
    std::optional<kernel::ParsedJournal> last;
    std::string line;
    while (ReadLine(in, line, kernel::k_maxJournalLineBytes)) {
        kernel::ParsedJournal parsed = kernel::ParseJournalLine(line);
        if (parsed.isJournalLine) {
            last = std::move(parsed);
        }
    }
    if (!last) {
        throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_InvalidArgument,
                                               "no journal line in " + command.filePath);
    }
    if (!last->loaded) {
        PrintLine(kernel::ErrorLine("BAD_JOURNAL", "the last journal line is broken: " + last->error));
        return 3;
    }
    const kernel::LoadedJournal& journal = *last->loaded;
    std::optional<std::string> score;
    bool isSaved = false;
    const auto atEnd = [&](kernel::Session& session, const kernel::ReplayResult& result) {
        if (!kernel::IsReplayMatch(result, journal.atHead)) {
            return; // nothing scored or saved from a board that doesn't match the journal
        }
        if (command.shouldScore) {
            score = kernel::PlacementScoreLine(
                kernel::ScorePlacement(session.GetModelConst(), session.GetModelAsOpenedConst()));
        }
        if (!command.saveCopy.empty()) {
            session.SaveCopy(command.saveCopy);
            isSaved = true;
        }
    };
    const kernel::ReplayResult replay =
        kernel::Session::Replay(command.boardPath, journal.header, journal.journal, atEnd);
    PrintLine(kernel::ReplayLine(replay, journal.atHead));
    if (score) {
        PrintLine(*score);
    }
    if (isSaved) {
        PrintLine(SavedCopyLine(command.saveCopy));
    }
    return kernel::IsReplayMatch(replay, journal.atHead) ? 0 : 3;
}

// Set by SIGTERM / SIGINT; the server loop checks it (a lock-free atomic is safe in a signal handler).
std::atomic<bool> g_stopRequested{false}; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): a
                                          // signal handler can only reach a global
static_assert(std::atomic<bool>::is_always_lock_free);

extern "C" void OnStopSignal(int /*signal*/)
{
    g_stopRequested.store(true);
}

int Serve(const CommandLine& options)
{
    const kernel::SessionOptions build = BuildInfo();
    perfboard::api::BoardThread board;
    perfboard::api::EngineService service(
        board, {options.boardRoot, BuildFacts(), static_cast<std::size_t>(options.maxMessageMb) << 20U,
                options.maxJournalEntries, build.routerLauncher, options.isCrossCheckingLoom,
                DefaultSchematicWorker(), options.maxJournalBytes});
    struct sigaction onStop
    {
    };
    onStop.sa_handler = OnStopSignal;
    onStop.sa_flags = SA_RESTART;
    sigemptyset(&onStop.sa_mask);
    sigaction(SIGTERM, &onStop, nullptr);
    sigaction(SIGINT, &onStop, nullptr);
    perfboard::api::Serve(service, board, {options.listen, options.maxMessageMb}, g_stopRequested);
    return 0;
}

// --version (L1-T10): the engine's facts in plain lines (api::VersionLines).
int PrintVersion()
{
    for (const std::string& line : perfboard::api::VersionLines(BuildFacts())) {
        PrintLine(line);
    }
    static_cast<void>(std::fflush(stdout));
    return 0;
}

// hello, run, serve or replay, once KiCad has started; the exit code.
int RunCommand(const CommandLine& command)
{
    if (command.command == "hello") {
        PrintLine(perfboard::engine_app::RunHello(command.boardPath,
                                                  {.shouldRunDrc = command.shouldRunDrc,
                                                   .shouldListDrcItems = command.shouldListDrcItems,
                                                   .shouldRefill = command.shouldRefill,
                                                   .currentsFile = command.currentsFile})
                      .dump(2));
        return 0;
    }
    if (command.command == "run") {
        return RunRequests(command);
    }
    return command.command == "serve" ? Serve(command) : Replay(command);
}

void PrintError(const std::string_view code, const std::string_view message)
{
    static_cast<void>(std::fputs(std::format("error ({}): {}\n", code, message).c_str(), stderr));
}

} // namespace

int main(int argc, char** argv)
{
    // No exception may leave main (docs/CODING_STANDARD.md §3.3, Zone C). The kicad library turns
    // KiCad's own errors into EngineException, so main needs no KiCad headers.
    try {
        const std::span<char*> args(argv, static_cast<std::size_t>(argc));
        if (args.size() == 2 && std::string_view(args[1]) == "--version") {
            return PrintVersion(); // before KiCad starts: it needs none
        }
        std::optional<CommandLine> options = ParseCommandLine(args);
        if (!options) {
            static_cast<void>(std::fputs(k_usage, stderr));
            return 2;
        }

        if (!options->saveCopy.empty()) { // told before a long run, not after
            options->saveCopy = perfboard::kicad::CheckCopyPlace(options->saveCopy, BuildFolder()).string();
        }
        if (!options->loomTrace.empty()) { // emptied, and told now if it can't be written
            const std::vector<std::filesystem::path> inputs{options->boardPath, options->filePath};
            if (const std::optional<std::string> problem =
                    kernel::TraceFileProblem(options->loomTrace, inputs)) {
                throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_InvalidArgument,
                                                       *problem);
            }
            if (!std::ofstream(options->loomTrace, std::ios::trunc)) {
                throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_IoError,
                                                       "can't write Loom's trace to " + options->loomTrace);
            }
        }
        const auto start = std::chrono::steady_clock::now();
        const perfboard::kicad::HeadlessProgram program(argc, argv);
        const std::chrono::duration<double, std::milli> initTime = std::chrono::steady_clock::now() - start;
        static_cast<void>(
            std::fputs(std::format("engine init: {:.1f} ms\n", initTime.count()).c_str(), stderr));

        const int exitCode = RunCommand(*options);
        static_cast<void>(std::fflush(stdout));
        return exitCode;
    } catch (const perfboard::core::EngineException& error) {
        PrintError(perfboard::core::ToString(error.GetCode()), error.what());
    } catch (const std::exception& error) {
        PrintError("internal", error.what());
    } catch (...) {
        PrintError("internal", "unknown exception");
    }
    return 1;
}
