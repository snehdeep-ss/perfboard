// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcCheckOptions.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::bench {

namespace {

std::vector<std::size_t> ParsePools(const std::string& text)
{
    std::vector<std::size_t> pools;
    for (std::size_t start = 0; start <= text.size();) {
        const std::size_t comma = std::min(text.find(',', start), text.size());
        const std::int64_t pool = std::stoll(text.substr(start, comma - start));
        if (pool < 1) {
            throw std::invalid_argument("a pool size is at least 1");
        }
        pools.push_back(static_cast<std::size_t>(pool));
        start = comma + 1;
    }
    return pools;
}

std::int64_t Count(const std::string_view name, const std::string& value)
{
    const std::int64_t count = std::stoll(value);
    if (count < 0) {
        throw std::invalid_argument(std::string(name) + " is at least 0");
    }
    return count;
}

} // namespace

ScopedDrcCheckOptions ParseScopedDrcCheckOptions(const std::span<char*> args)
{
    ScopedDrcCheckOptions options;
    options.board = args[1];
    for (std::size_t i = 2; i < args.size(); ++i) {
        const std::string_view name = args[i];
        if (name == "--speed-only") {
            options.isSpeedOnly = true;
            continue;
        }
        if (i + 1 >= args.size()) {
            throw std::invalid_argument("no value after " + std::string(name));
        }
        const std::string value = args[++i];
        if (name == "--edits") {
            options.edits = Count(name, value);
        } else if (name == "--five-part-edits") {
            options.fivePartEdits = Count(name, value);
        } else if (name == "--undos") {
            options.undos = Count(name, value);
        } else if (name == "--refills") {
            options.refills = Count(name, value);
        } else if (name == "--hostile-edits") {
            options.hostileEdits = Count(name, value);
        } else if (name == "--recorded") {
            options.recorded = value;
        } else if (name == "--start") {
            options.start = value;
        } else if (name == "--save-copy") {
            options.saveCopy = value;
        } else if (name == "--chain-edits") {
            options.chainEdits = Count(name, value);
        } else if (name == "--speed-edits") {
            options.speedEdits = Count(name, value);
        } else if (name == "--pools") {
            options.pools = ParsePools(value);
        } else if (name == "--seed") {
            options.seed = static_cast<std::uint64_t>(Count(name, value));
        } else {
            throw std::invalid_argument("unknown option " + std::string(name));
        }
    }
    if (!options.start.empty() && options.recorded.empty()) {
        throw std::invalid_argument("--start goes with --recorded");
    }
    return options;
}

} // namespace perfboard::bench
