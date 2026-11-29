// License: GPL-3.0-or-later (links KiCad).

#include "BenchOptions.hpp"

#include "EditBench.hpp"
#include "perfboard/solvers/PlacementJob.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace perfboard::bench {

namespace {

// The largest --gap-um: the job's own cap (10 mm).
constexpr std::int64_t k_maxBenchGapUm = perfboard::solvers::k_maxGapNm.GetValue() / 1'000;

// Parses a whole number >= minimum. Returns nothing if `text` isn't one.
std::optional<std::int64_t> ParseCount(const std::string_view text, const std::int64_t minimum)
{
    std::int64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size() || value < minimum) {
        return std::nullopt;
    }
    return value;
}

// A flag (no value after it): true if `name` is one, set in `options`.
bool ParseFlag(const std::string_view name, BenchOptions& options)
{
    if (name == "--model") {
        options.isModel = true;
    } else if (name == "--search") {
        options.isSearch = true;
    } else if (name == "--global-route") {
        options.isGlobalRoute = true;
    } else if (name == "--scramble") {
        options.search.isScrambled = true;
        options.hasSearchOption = true;
    } else if (name == "--movable-off-board") {
        options.search.isOffBoardOnly = true;
        options.hasSearchOption = true;
    } else if (name == "--decoupling") {
        options.search.hasDecoupling = true;
        options.hasSearchOption = true;
    } else if (name == "--requests") {
        options.isRequests = true;
    } else if (name == "--heap") {
        options.requests.isHeap = true;
        options.hasRequestOption = true;
    } else if (name == "--move-connectors") {
        options.requests.shouldMoveConnectors = true;
        options.hasRequestOption = true;
    } else {
        return false;
    }
    return true;
}

// An option with a whole number after it, set in `options`; false if `name` isn't one or `value` is bad.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the option, then its value, as on the command line
bool ParseNumber(const std::string_view name, const std::string_view value, BenchOptions& options)
{
    const auto set = [value](const std::int64_t minimum, auto& field) {
        const std::optional<std::int64_t> count = ParseCount(value, minimum);
        if (count) {
            field = static_cast<std::remove_reference_t<decltype(field)>>(*count);
        }
        return count.has_value();
    };
    if (name == "--soak") {
        const std::optional<std::int64_t> pairs = ParseCount(value, k_soakGrowthFromPair + 1);
        options.soakPairs = pairs;
        return pairs.has_value();
    }
    const bool isTiming = name == "--runs" || name == "--warmup" || name == "--edits";
    options.hasTimingOption = options.hasTimingOption || isTiming;
    options.hasSearchOption = options.hasSearchOption || name == "--seed" || name == "--seeds" ||
                              name == "--moves" || name == "--threads" || name == "--gap-um";
    options.hasThreadsOption = options.hasThreadsOption || name == "--threads";
    return (name == "--runs" && set(1, options.runs)) || (name == "--warmup" && set(0, options.warmupRuns)) ||
           (name == "--edits" && set(0, options.edits)) ||
           (name == "--seed" && set(0, options.search.seed)) ||
           (name == "--moves" && set(1, options.search.moves)) ||
           (name == "--gap-um" && ParseCount(value, 0).value_or(-1) <= k_maxBenchGapUm &&
            set(0, options.search.gapUm)) ||
           // the range first: a big count must not wrap around
           (name == "--seeds" && ParseCount(value, 1).value_or(0) <= perfboard::solvers::k_maxSeeds &&
            set(1, options.search.seeds)) ||
           (name == "--threads" && ParseCount(value, 0).value_or(-1) <= k_maxSearchThreads &&
            set(0, options.search.threads));
}

// --fixed REF,REF,... and --edge REF:SIDE (RequestMaker checks the names).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the option, then its value, as on the command line
void ParseRequestText(const std::string_view name, const std::string_view value, RequestOptions& requests)
{
    if (name == "--edge") {
        requests.edge = std::string(value);
        return;
    }
    std::size_t from = 0;
    while (from <= value.size()) {
        const std::size_t comma = std::min(value.find(',', from), value.size());
        requests.fixed.emplace_back(value.substr(from, comma - from));
        from = comma + 1;
    }
}

// Whether `options` asks for one mode at a time, each with its own options only.
bool IsOneMode(const BenchOptions& options, const std::size_t argCount)
{
    const int modes = (options.isModel ? 1 : 0) + (options.renderFolder ? 1 : 0) +
                      (options.isSearch ? 1 : 0) + (options.soakPairs ? 1 : 0) +
                      (options.isRequests ? 1 : 0) + (options.isGlobalRoute ? 1 : 0);
    const bool isTimingRun = modes == 0;
    const bool isMixed = modes > 1 || ((options.isModel || options.isGlobalRoute) && argCount > 3) ||
                         (options.renderFolder && argCount > 4) ||
                         (options.hasSearchOption && !options.isSearch && !options.isRequests) ||
                         (options.hasRequestOption && !options.isRequests) ||
                         (options.hasThreadsOption && options.isRequests) ||
                         (options.search.hasDecoupling && options.isRequests) ||
                         (options.hasTimingOption && !isTimingRun);
    return !isMixed;
}

std::string JoinArgs(const std::span<char*> args)
{
    std::string line;
    for (const char* arg : args) {
        line += (line.empty() ? "" : " ") + std::string(arg);
    }
    return line;
}

} // namespace

std::optional<BenchOptions> ParseCommandLine(const std::span<char*> args)
{
    if (args.size() < 2) {
        return std::nullopt;
    }
    BenchOptions options;
    options.boardPath = args[1];
    for (std::size_t i = 2; i < args.size(); ++i) {
        const std::string_view name(args[i]);
        if (ParseFlag(name, options)) {
            continue;
        }
        if (i + 1 >= args.size()) {
            return std::nullopt;
        }
        const std::string_view value(args[++i]);
        if (name == "--render") {
            options.renderFolder = std::string(value); // a folder, not a count
        } else if (name == "--movable-sheet") {
            options.search.movableSheet = std::string(value);
            options.hasSearchOption = true;
        } else if (name == "--fixed" || name == "--edge") {
            ParseRequestText(name, value, options.requests);
            options.hasRequestOption = true;
        } else if (!ParseNumber(name, value, options)) {
            return std::nullopt;
        }
    }
    if (!IsOneMode(options, args.size())) {
        return std::nullopt;
    }
    options.requests.commandLine = JoinArgs(args);
    return options;
}

void PrintUsage()
{
    static_cast<void>(std::fputs(
        "usage: perfboard-bench <board.kicad_pcb> [--runs N>=1] [--warmup W>=0] [--edits E>=0]\n"
        "       perfboard-bench <board.kicad_pcb> --soak P>1000\n"
        "       perfboard-bench <board.kicad_pcb> --model\n"
        "       perfboard-bench <board.kicad_pcb> --global-route\n"
        "       perfboard-bench <board.kicad_pcb> --render <folder>\n"
        "       perfboard-bench <board.kicad_pcb> --search [--seed S] [--seeds 1..256] [--moves M] "
        "[--threads 0..256] [--scramble] [--gap-um 0..10000]\n"
        "                                          [--movable-sheet <sheet> | --movable-off-board] "
        "[--decoupling]\n"
        "       perfboard-bench <board.kicad_pcb> --requests [--heap | --scramble] [--move-connectors] "
        "[--fixed REF,REF] [--edge REF:SIDE]\n"
        "                                          [--seed S] [--seeds N] [--moves M] [--gap-um 0..10000] "
        "[--movable-sheet <sheet> | --movable-off-board]\n",
        stderr));
}

} // namespace perfboard::bench
