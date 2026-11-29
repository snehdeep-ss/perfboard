// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/DsnText.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/RoutingText.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <picosha2.h>
#include <regex>
#include <set>
#include <string_view>
#include <utility>

namespace perfboard::kicad::dsn {

namespace {

// Freerouting keeps about 1 µm less than the clearance it is told; 2 µm keeps it on the safe side.
constexpr double k_freeroutingMarginUm = 2.0;

// Replaces every "(<keyword> N" with max(N, minimumUm) + extraUm; returns how many changed.
std::int64_t RaiseNumbers(std::string& text, const std::string& keyword, const double minimumUm,
                          const double extraUm)
{
    const std::regex pattern("\\(" + keyword + " ([0-9.]+)");
    std::string out;
    std::int64_t changed = 0;
    std::size_t last = 0;
    for (auto match = std::sregex_iterator(text.begin(), text.end(), pattern);
         match != std::sregex_iterator(); ++match) {
        const double value = std::stod((*match)[1].str());
        const double raised = std::max(value, minimumUm) + extraUm;
        out.append(text, last, static_cast<std::size_t>(match->position(1)) - last);
        out += raised != value ? std::format("{:g}", raised) : (*match)[1].str();
        changed += raised != value ? 1 : 0;
        last = static_cast<std::size_t>(match->position(1) + match->length(1));
    }
    out.append(text, last);
    text = std::move(out);
    return changed;
}

// What one via padstack's name says.
struct Via
{
    std::string name;
    std::string layers; // "a-b"
    std::string diameterText;
    double diameterUm = 0.0;
    double drillUm = 0.0;
};

std::vector<Via> ReadVias(const std::string& text)
{
    const std::regex pattern(R"re(\(padstack "(Via\[([0-9]+-[0-9]+)\]_([0-9.]+):([0-9.]+)_um)")re");
    std::vector<Via> vias;
    for (auto match = std::sregex_iterator(text.begin(), text.end(), pattern);
         match != std::sregex_iterator(); ++match) {
        vias.push_back({(*match)[1].str(), (*match)[2].str(), (*match)[3].str(), std::stod((*match)[3].str()),
                        std::stod((*match)[4].str())});
    }
    return vias;
}

// The padstack's own circles (inside its block, up to "(attach") get the new diameter.
void ResizePadstack(std::string& text, const Via& via, const double newDiameterUm)
{
    const std::size_t begin = text.find("(padstack \"" + via.name + "\"");
    const std::size_t end = text.find("(attach", begin);
    std::string block = text.substr(begin, end - begin);
    const std::string oldEnd = " " + via.diameterText + ")";
    const std::string newEnd = std::format(" {:g})", newDiameterUm);
    for (std::size_t at = block.find("(circle "); at != std::string::npos;
         at = block.find("(circle ", at + 1)) {
        const std::size_t close = block.find(')', at);
        const std::size_t space = block.rfind(' ', close);
        if (block.compare(space, close - space + 1, oldEnd) == 0) {
            block.replace(space, close - space + 1, newEnd);
        }
    }
    text.replace(begin, end - begin, block);
}

// Every use of a padstack's name (quoted in the DSN: its block and the net classes' via lists).
void Rename(std::string& text, const std::string& fromName, const std::string& toName)
{
    const std::string from = "\"" + fromName + "\"";
    const std::string to = "\"" + toName + "\"";
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
}

std::int64_t Count(const std::string& text, const std::string& part)
{
    std::int64_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++count;
    }
    return count;
}

} // namespace

std::string RaiseToMinimums(std::string dsn, const Minimums& minimums, std::vector<std::string>& edits)
{
    const double widthUm = std::ceil(minimums.widthUm / 0.75 / 10.0) * 10.0;
    const double clearanceMarginUm = k_freeroutingMarginUm + minimums.arcErrorUm;
    const std::int64_t widths = RaiseNumbers(dsn, "width", widthUm, 0.0);
    const std::int64_t clearances = RaiseNumbers(dsn, "clearance", minimums.clearanceUm, clearanceMarginUm);
    edits.push_back(std::format(
        "{} widths raised to {:g} um, {} clearances raised by {:g} um ({:g} um and the "
        "arc error) from at least {:g} um",
        widths, widthUm, clearances, clearanceMarginUm, k_freeroutingMarginUm, minimums.clearanceUm));
    // The ring a via needs so that the default clearance from its copper keeps the hole clearance from its
    // hole, with Freerouting's margin (a via is a true circle in the DSN: no arc error).
    const double viaClearanceUm = std::max(minimums.defaultClearanceUm, minimums.clearanceUm);
    const double ringUm =
        std::max(minimums.annularUm, minimums.holeClearanceUm > 0.0
                                         ? minimums.holeClearanceUm - viaClearanceUm + k_freeroutingMarginUm
                                         : 0.0);
    const std::vector<Via> vias = ReadVias(dsn);
    // KiCad names a via with per-layer sizes differently ("Via[0-1]_600.000000_600.000000:300.000000_um"):
    // left as it is, and said so.
    const std::int64_t others = Count(dsn, "(padstack \"Via[") - static_cast<std::int64_t>(vias.size());
    // Each via's raised size and name; first every name that stays, since a raised via may take the name of
    // one further on (KiCad writes the net classes' vias before the board's own).
    std::vector<std::pair<double, std::string>> raised;
    std::set<std::string> names;
    for (const Via& via : vias) {
        const double drillUm = std::max(via.drillUm, minimums.drillUm);
        const double newDiameterUm =
            std::max({via.diameterUm, minimums.viaUm, std::ceil(drillUm + 2.0 * ringUm)});
        raised.emplace_back(newDiameterUm,
                            std::format("Via[{}]_{:g}:{:g}_um", via.layers, newDiameterUm, drillUm));
        if (raised.back().second == via.name) {
            names.insert(via.name);
        }
    }
    for (std::size_t i = 0; i < vias.size(); ++i) {
        const auto& [newDiameterUm, newName] = raised[i];
        if (newName == vias[i].name) {
            continue;
        }
        if (!names.insert(newName).second) {
            // Raised to a size another padstack has: this one's block goes, its uses take that name.
            const std::size_t begin = dsn.find("(padstack \"" + vias[i].name + "\"");
            const std::size_t end = routing::SexprEnd(dsn, begin);
            if (end == std::string::npos) {
                throw core::EngineException(core::ErrorCode::k_Internal,
                                            "unbalanced via padstack in the DSN");
            }
            dsn.erase(begin, end - begin);
        } else {
            ResizePadstack(dsn, vias[i], newDiameterUm);
        }
        Rename(dsn, vias[i].name, newName);
        edits.push_back(std::format("{} -> {}", vias[i].name, newName));
    }
    if (others > 0) {
        edits.push_back(std::format("{} via padstacks with per-layer sizes left as they are", others));
    }
    return dsn;
}

std::string DropZoneCopper(std::string dsn, std::vector<std::string>& edits)
{
    std::int64_t dropped = 0;
    for (std::size_t at = dsn.find("(wire (polygon "); at != std::string::npos;
         at = dsn.find("(wire (polygon ", at)) {
        const std::size_t end = routing::SexprEnd(dsn, at);
        if (end == std::string::npos) {
            throw core::EngineException(core::ErrorCode::k_Internal, "unbalanced wire in the DSN");
        }
        if (std::string_view(dsn).substr(at, end - at).find("(type protect)") == std::string_view::npos) {
            at = end;
            continue;
        }
        const std::size_t newline = dsn.rfind('\n', at);
        const std::size_t lineStart = newline == std::string::npos ? at : newline;
        dsn.erase(lineStart, end - lineStart);
        at = lineStart;
        ++dropped;
    }
    edits.push_back(std::format("{} zone copper polygons left out", dropped));
    return dsn;
}

namespace {

// Calls `edit(at, end)` for every unlocked track ("(wire (path ") and via ("(via ") in the wiring section,
// [at, end) its whole entry; `edit` returns where to look on (it may change the text before that). Returns
// the counts of tracks and vias.
template <typename TEdit>
std::pair<std::int64_t, std::int64_t> ForEachUnlockedWiring(std::string& dsn, const TEdit& edit)
{
    std::pair<std::int64_t, std::int64_t> counts{0, 0};
    const std::size_t wiring = dsn.find("(wiring");
    if (wiring == std::string::npos) {
        return counts; // no wiring: a board with no tracks
    }
    std::size_t wiringEnd = routing::SexprEnd(dsn, wiring);
    if (wiringEnd == std::string::npos) {
        throw core::EngineException(core::ErrorCode::k_Internal, "unbalanced wiring in the DSN");
    }
    for (std::size_t at = wiring + 1;;) {
        const std::size_t wire = dsn.find("(wire (path ", at);
        const std::size_t via = dsn.find("(via ", at);
        const std::size_t next = std::min(wire, via);
        if (next == std::string::npos || next >= wiringEnd) {
            return counts;
        }
        const std::size_t end = routing::SexprEnd(dsn, next);
        if (end == std::string::npos) {
            throw core::EngineException(core::ErrorCode::k_Internal, "unbalanced wiring entry in the DSN");
        }
        if (std::string_view(dsn).substr(next, end - next).find("(type protect)") == std::string_view::npos) {
            at = end; // locked: fixed wiring, left as it is
            continue;
        }
        ++(next == wire ? counts.first : counts.second);
        const std::size_t tail = dsn.size() - wiringEnd; // the text after the wiring, which no edit touches
        at = edit(next, end);
        wiringEnd = dsn.size() - tail;
    }
}

} // namespace

std::string MakeWiringRoutable(std::string dsn, std::vector<std::string>& edits)
{
    const auto [tracks, vias] =
        ForEachUnlockedWiring(dsn, [&dsn](const std::size_t at, const std::size_t end) {
            const std::size_t type = dsn.find("(type protect)", at);
            dsn.replace(type, std::string_view("(type protect)").size(), "(type route)");
            return end - std::string_view("protect").size() + std::string_view("route").size();
        });
    edits.push_back(std::format("{} tracks and {} vias handed over as routable", tracks, vias));
    return dsn;
}

std::string DropWiring(std::string dsn, std::vector<std::string>& edits)
{
    const auto [tracks, vias] =
        ForEachUnlockedWiring(dsn, [&dsn](const std::size_t at, const std::size_t end) {
            // From the newline before it when the entry stands alone on its line (so no empty line is left),
            // else from the entry itself (never "(wiring" or another entry on the same line).
            const std::size_t newline = dsn.rfind('\n', at);
            const bool isOwnLine =
                newline != std::string::npos && dsn.find_first_not_of(" \t", newline + 1) == at;
            const std::size_t from = isOwnLine ? newline : at;
            dsn.erase(from, end - from);
            return from;
        });
    edits.push_back(
        std::format("{} tracks and {} vias left out (routing from an empty board)", tracks, vias));
    return dsn;
}

std::string HashWithoutFirstLine(const std::string& dsn)
{
    const std::size_t lineEnd = dsn.find('\n');
    const std::string_view rest =
        lineEnd == std::string::npos ? std::string_view() : std::string_view(dsn).substr(lineEnd + 1);
    return picosha2::hash256_hex_string(rest.begin(), rest.end());
}

} // namespace perfboard::kicad::dsn
