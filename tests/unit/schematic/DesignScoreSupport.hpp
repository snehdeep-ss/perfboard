// The KiCad-free runner's shown output (M8b2-T6a-1): R4's misses named and JSON text (the pictures:
// PictureSupport.hpp). Shown, never judged. Used by DesignScoreTest.cpp only.
#pragma once

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/Readability.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

// A text as a JSON string's inside: quotes and backslashes escaped.
inline std::string JsonText(const std::string& text)
{
    std::string escaped;
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            escaped += '\\';
        }
        escaped += c;
    }
    return escaped;
}

// R4's gap between two boxes: the x gap plus the y gap (Readability.cpp's).
inline std::int64_t GapNm(const ScoredBoxNm& a, const ScoredBoxNm& b)
{
    const std::int64_t dx =
        std::max<std::int64_t>(0, std::max(a.minNm.xNm, b.minNm.xNm) - std::min(a.maxNm.xNm, b.maxNm.xNm));
    const std::int64_t dy =
        std::max<std::int64_t>(0, std::max(a.minNm.yNm, b.minNm.yNm) - std::min(a.maxNm.yNm, b.maxNm.yNm));
    return dx + dy;
}

// The small parts R4 counts out of their group, each with its role, its group, its nearest anchor and the
// gap: shown, so a miss names its parts and why (T2.9's "Done when").
// The anchor nearest to `part` by R4's gap (ties to the first in `anchors`, their natural order), and the
// gap.
inline std::optional<std::pair<std::int64_t, std::string>>
NearestAnchor(const ScoredPart& part, const std::vector<std::string>& anchors,
              const std::map<std::string, const ScoredPart*>& parts)
{
    std::optional<std::pair<std::int64_t, std::string>> nearest;
    for (const std::string& anchor : anchors) {
        const auto found = parts.find(anchor);
        if (found == parts.end()) {
            continue;
        }
        for (const ScoredBoxNm& a : part.boxesNm) {
            for (const ScoredBoxNm& b : found->second->boxesNm) {
                const std::int64_t gap = GapNm(a, b);
                if (!nearest || gap < nearest->first) {
                    nearest = std::pair{gap, anchor};
                }
            }
        }
    }
    return nearest;
}

// The small parts R4 counts out of their group, each with its role, its group, its nearest anchor and the
// gap: shown, so a miss names its parts and why (T2.9's "Done when").
inline std::vector<std::string> GroupMisses(const ScoredSheet& sheet, const SheetRoles& roles)
{
    std::map<std::string, const ScoredPart*> parts;
    for (const ScoredPart& part : sheet.parts) {
        parts.emplace(part.refdes, &part);
    }
    std::vector<std::string> misses;
    for (const SmallPart& small : roles.small) {
        if (small.group.empty() || !parts.contains(small.refdes)) {
            continue;
        }
        const auto nearest = NearestAnchor(*parts.at(small.refdes), roles.anchors, parts);
        const bool isIn = nearest && std::ranges::find(small.group, nearest->second) != small.group.end() &&
                          nearest->first <= k_groupRangeNm;
        if (!isIn && nearest) {
            misses.push_back(std::format("{} ({}, home {}, nearest {} at {:.1f} mm)", small.refdes,
                                         ToString(small.role), small.home, nearest->second,
                                         static_cast<double>(nearest->first) / 1e6));
        }
    }
    return misses;
}

} // namespace perfboard::schematic::test_support
