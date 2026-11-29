// The KiCad-free runner's pictures, part two (M8b2-T6a-1b step 0): which files a page gives, each
// block of our page and of the engineer's at one scale, and that block's numbers for the lead's table. Shown,
// never judged. Used by DesignScoreTest.cpp only.
//
// PERFBOARD_SCH_SVG_OUT names the folder. For each page the runner writes
// <design>[-<page>]-ours-<A3|A2|..>.svg (the whole page); when the folder also holds
// <design>-<page>.engineer.tsv (scripts/sch-engineer-sheet.py), it writes the engineer's page beside it
// (-engineer.svg), every block with small parts of both
// (-<anchor>-ours-<size>.svg, -<anchor>-engineer.svg) and the block's numbers (-<anchor>-table.txt). The page
// size in a name is the page the sheet is drawn on (its page record, Q103 a); the whole page is drawn on that
// paper with its drawing area marked; a picture's scale, in mm per pixel, is in its corner note.
#pragma once

#include "PictureSupport.hpp"
#include "perfboard/schematic/PartRoles.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::schematic::test_support {

// The numbers of one block, for the lead's table (M8b2-T6a-1b step 0).
struct BlockNumbers
{
    ScoredBoxNm box;             // round the anchor's and its small parts' bodies, pins' boxes and fields
    std::int32_t smallParts = 0; // the small parts whose home is the anchor (T4), drawn on this page
    std::int32_t inRange =
        0;                  // of those, the ones whose pins' box is within 25.4 mm of the anchor's (R4's gap)
    double medianGapMm = 0; // the middle R4 gap from a small part to the anchor
    double medianValueChars = 0; // the middle length of a shown Value field of the block
    std::int32_t shownValues = 0;
    double medianOtherFieldChars = 0; // the middle length of the block's other shown fields (not Reference)
    std::int32_t otherFields = 0;
    double medianLabelChars = 0; // the middle length of a label whose box lies in the block's box
    std::int32_t labels = 0;
    std::optional<double> nearestCapacitorMm; // the nearest decoupling part's body to the anchor's body
    std::string nearestCapacitor;
};

inline double Median(std::vector<double> values)
{
    if (values.empty()) {
        return 0;
    }
    std::ranges::sort(values);
    const std::size_t middle = values.size() / 2;
    return values.size() % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2;
}

inline std::optional<ScoredBoxNm> UnionOfKind(const PictureSheet& picture, const std::string& owner,
                                              const std::string& kind)
{
    std::optional<ScoredBoxNm> box;
    for (const PictureBox& one : picture.boxes) {
        if (one.owner == owner && one.kind == kind) {
            box = JoinedBox(box, one.box);
        }
    }
    return box;
}

inline BlockNumbers NumbersOfBlock(const PictureSheet& picture, const SheetRoles& roles,
                                   const std::string& anchor)
{
    BlockNumbers numbers;
    std::vector<std::string> members{anchor};
    for (const SmallPart& small : roles.small) {
        if (small.home == anchor && UnionOfKind(picture, small.refdes, "body")) {
            members.push_back(small.refdes);
        }
    }
    numbers.box = BoundsOf(picture, members, 0);
    numbers.smallParts = static_cast<std::int32_t>(members.size() - 1);
    const std::optional<ScoredBoxNm> anchorPins = UnionOfKind(picture, anchor, "pins");
    const std::optional<ScoredBoxNm> anchorBody = UnionOfKind(picture, anchor, "body");
    std::vector<double> gaps;
    for (const SmallPart& small : roles.small) {
        const std::optional<ScoredBoxNm> pins = UnionOfKind(picture, small.refdes, "pins");
        if (small.home != anchor || !pins || !anchorPins) {
            continue;
        }
        const std::int64_t gapNm = GapNm(*pins, *anchorPins);
        gaps.push_back(static_cast<double>(gapNm) / 1e6);
        numbers.inRange += gapNm <= k_groupRangeNm ? 1 : 0;
        const std::optional<ScoredBoxNm> body = UnionOfKind(picture, small.refdes, "body");
        if (small.role == PartRole::k_Decoupling && body && anchorBody) {
            const double gapMm = static_cast<double>(GapNm(*body, *anchorBody)) / 1e6;
            if (!numbers.nearestCapacitorMm || gapMm < *numbers.nearestCapacitorMm) {
                numbers.nearestCapacitorMm = gapMm;
                numbers.nearestCapacitor = small.refdes;
            }
        }
    }
    numbers.medianGapMm = Median(gaps);
    std::vector<double> values;
    std::vector<double> others;
    std::vector<double> labels;
    for (const PictureBox& box : picture.boxes) {
        const bool isMember = std::ranges::find(members, box.owner) != members.end();
        if (box.kind == "field" && isMember && box.name == "Value") {
            values.push_back(static_cast<double>(box.text.size()));
        } else if (box.kind == "field" && isMember && box.name != "Reference" &&
                   !box.name.starts_with("power ") &&
                   !box.name.starts_with("flag ")) { // not a power symbol's own Value
            others.push_back(static_cast<double>(box.text.size()));
        } else if (box.kind == "label" && box.box.minNm.xNm >= numbers.box.minNm.xNm &&
                   box.box.maxNm.xNm <= numbers.box.maxNm.xNm && box.box.minNm.yNm >= numbers.box.minNm.yNm &&
                   box.box.maxNm.yNm <= numbers.box.maxNm.yNm) {
            labels.push_back(static_cast<double>(box.text.size()));
        }
    }
    numbers.shownValues = static_cast<std::int32_t>(values.size());
    numbers.medianValueChars = Median(values);
    numbers.otherFields = static_cast<std::int32_t>(others.size());
    numbers.medianOtherFieldChars = Median(others);
    numbers.labels = static_cast<std::int32_t>(labels.size());
    numbers.medianLabelChars = Median(labels);
    return numbers;
}

inline std::string NumbersRow(const std::string& whose, const BlockNumbers& n)
{
    const auto mm = [](const std::int64_t nm) { return static_cast<double>(nm) / 1e6; };
    return std::format(
        "| {} | {:.1f} x {:.1f} | {} | {} | {:.1f} | {:.1f} ({}) | {:.1f} ({}) | {:.1f} ({}) | {} |\n", whose,
        mm(n.box.maxNm.xNm - n.box.minNm.xNm), mm(n.box.maxNm.yNm - n.box.minNm.yNm), n.smallParts, n.inRange,
        n.medianGapMm, n.medianValueChars, n.shownValues, n.medianOtherFieldChars, n.otherFields,
        n.medianLabelChars, n.labels,
        n.nearestCapacitorMm ? std::format("{:.1f} ({})", *n.nearestCapacitorMm, n.nearestCapacitor)
                             : std::string("none"));
}

// The anchors with at least one small part whose home they are, in natural order.
inline std::vector<std::string> AnchorsWithParts(const SheetRoles& roles)
{
    std::vector<std::string> anchors;
    for (const std::string& anchor : roles.anchors) {
        if (std::ranges::any_of(roles.small, [&](const SmallPart& small) { return small.home == anchor; })) {
            anchors.push_back(anchor);
        }
    }
    return anchors;
}

// One block of our page and of the engineer's, at one scale, and its table.
inline void WriteBlock(const std::filesystem::path& out, const std::string& stem, const std::string& anchor,
                       const PictureSheet& ours, const PictureSheet& engineer, const SheetRoles& roles,
                       const std::string& size)
{
    constexpr double k_widestPixels = 1650;
    const BlockNumbers ourBlock = NumbersOfBlock(ours, roles, anchor);
    const BlockNumbers theirBlock = NumbersOfBlock(engineer, roles, anchor);
    const auto grownBy = [](const ScoredBoxNm& box) {
        constexpr std::int64_t k_marginNm = 10'000'000;
        return ScoredBoxNm{{box.minNm.xNm - k_marginNm, box.minNm.yNm - k_marginNm},
                           {box.maxNm.xNm + k_marginNm, box.maxNm.yNm + k_marginNm}};
    };
    const ScoredBoxNm ourView = grownBy(ourBlock.box);
    const ScoredBoxNm theirView = grownBy(theirBlock.box);
    const double blockScale = static_cast<double>(std::max(ourView.maxNm.xNm - ourView.minNm.xNm,
                                                           theirView.maxNm.xNm - theirView.minNm.xNm)) /
                              1e6 / k_widestPixels;
    const std::string scaleText = std::format("{:.3f} mm per pixel", blockScale);
    WriteSvg(out / (stem + "-" + anchor + "-ours-" + size + ".svg"), ours, ourView, blockScale,
             std::format("{} block of {}: ours on {}, {}", stem, anchor, size, scaleText));
    WriteSvg(out / (stem + "-" + anchor + "-engineer.svg"), engineer, theirView, blockScale,
             std::format("{} block of {}: the engineer's, {}", stem, anchor, scaleText));
    std::ofstream(out / (stem + "-" + anchor + "-table.txt"))
        << std::format("{}, the block of {} (ours on {})\n\n", stem, anchor, size)
        << "| Whose | Box (mm) | Small parts | Within 25.4 mm | Median gap to chip (mm) | Median Value chars "
           "(shown) | Median other field chars (shown) | Median label chars (labels in box) | Nearest "
           "decoupling body to chip body (mm) |\n|---|---|---|---|---|---|---|---|---|\n"
        << NumbersRow("engineer", theirBlock) << NumbersRow("ours", ourBlock);
}

// The pictures of one page and, with the engineer's file, the engineer's page, every block of both and
// its table (the file comment above).
inline void WritePictures(const std::string& design, const std::string& page, const PictureSheet& ours,
                          const SheetRoles& roles, const PageSize pageSize)
{
    const char* folder = std::getenv("PERFBOARD_SCH_SVG_OUT"); // NOLINT(concurrency-mt-unsafe): one thread
    if (folder == nullptr) {
        return;
    }
    const std::filesystem::path out(folder);
    const std::string stem = page == design ? design : design + "-" + page;
    const std::string size(ToString(pageSize));
    constexpr double k_widestPixels = 1650;
    const std::optional<PictureSheet> engineer =
        ReadEngineerPicture(out / (design + "-" + page + ".engineer.tsv"));
    // The whole page on its own paper, its drawing area marked (Q103 a: the page the sheet is on).
    PictureSheet onPage = ours;
    AddPageFrame(onPage, pageSize);
    const ScoredBoxNm ourPage = BoundsOf(onPage, {}, 5'000'000);
    const ScoredBoxNm theirPage = engineer ? BoundsOf(*engineer, {}, 5'000'000) : ourPage;
    const double pageScale = static_cast<double>(std::max(ourPage.maxNm.xNm - ourPage.minNm.xNm,
                                                          theirPage.maxNm.xNm - theirPage.minNm.xNm)) /
                             1e6 / k_widestPixels;
    const std::string scaleText = std::format("{:.3f} mm per pixel", pageScale);
    WriteSvg(out / (stem + "-ours-" + size + ".svg"), onPage, ourPage, pageScale,
             std::format("{} page {}: ours on {}, {}", design, page, size, scaleText));
    if (!engineer) {
        return;
    }
    WriteSvg(out / (stem + "-engineer.svg"), *engineer, theirPage, pageScale,
             std::format("{} page {}: the engineer's (refs mapped to ours), {}", design, page, scaleText));
    for (const std::string& anchor : AnchorsWithParts(roles)) {
        WriteBlock(out, stem, anchor, ours, *engineer, roles, size);
    }
}

} // namespace perfboard::schematic::test_support
