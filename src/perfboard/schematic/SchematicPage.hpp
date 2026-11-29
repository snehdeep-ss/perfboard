// SchematicPage: the pages a sheet may be drawn on, and each page's drawing area (M8b2-T6a-1b's last step,
// the user's answer Q103 a: "The drawing takes the next bigger standard page by itself (A3, then A2, then A1)
// and says so in its answer"; docs/plan/milestones/M8b2-readable-drawing.md, T2.9 A1 and A17).
//
// One table holds the pages, in the order the layout tries them. Each is KiCad's own paper of that name,
// landscape (common/page_info.cpp at the pin: A3 420 x 297, A2 594 x 420, A1 841 x 594 mm). The drawing area
// of every page comes from one rule, the one part 1 set A3's by (SchematicDrawing.hpp, T2.5 rule 6): whole
// cells of 12.7 mm (10 grid steps) from (12.7 mm, 12.7 mm), as many as keep KiCad's 10 mm frame clear on the
// right and the bottom 43 mm free for the title block. KiCad's default drawing sheet has the same 10 mm
// margins and the same title block on every paper size (common/drawing_sheet/
// drawing_sheet_default_description.cpp), so one rule serves all three. On A3 that gives part 1's 31 x 19
// cells: 311 x 191 grid points, to x 406.4 and y 254.0 mm. On A2 44 x 28 cells (441 x 281 points, to 571.5
// and 368.3 mm); on A1 64 x 42 cells (641 x 421 points, to 825.5 and 546.1 mm).
//
// Plain data, no KiCad. KiCad's half (kicad_sch) writes the paper by the page's name.
#pragma once

#include "perfboard/schematic/SchematicGeometry.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace perfboard::schematic {

// The pages a sheet may be on, smallest first: the order the layout tries them in (Q103 a).
enum class PageSize : std::uint8_t {
    k_A3,
    k_A2,
    k_A1,
};

inline constexpr std::array<PageSize, 3> k_pagesInOrder{PageSize::k_A3, PageSize::k_A2, PageSize::k_A1};

// The page every sheet starts on, and the one a layout text never names (SchematicLayout.hpp).
inline constexpr PageSize k_firstPage = PageSize::k_A3;

// The rule's numbers (the file comment above).
inline constexpr std::int64_t k_pageCellNm = 12'700'000;          // one cell, 10 grid steps
inline constexpr PointNm k_pageAreaMinNm{12'700'000, 12'700'000}; // the first grid point of every area
inline constexpr std::int64_t k_pageFrameNm = 10'000'000;         // KiCad's frame on the right
inline constexpr std::int64_t k_pageTitleBlockNm = 43'000'000;    // kept free at the bottom
inline constexpr std::int32_t k_pageStepsPerCell = 10;

// One page: KiCad's paper name, its size (landscape), and its drawing area (H2's, T2.5 rule 6) as grid points
// from k_pageAreaMinNm.
struct PageArea
{
    PageSize size = PageSize::k_A3;
    std::string_view name; // KiCad's paper name: "A3", "A2", "A1"
    std::int64_t widthNm = 0;
    std::int64_t heightNm = 0;
    std::int32_t columns = 0; // grid points across
    std::int32_t rows = 0;    // grid points down

    // The area's last grid point, its bottom right.
    [[nodiscard]] constexpr PointNm MaxNm() const noexcept
    {
        return {k_pageAreaMinNm.xNm + ((columns - 1) * k_gridNm),
                k_pageAreaMinNm.yNm + ((rows - 1) * k_gridNm)};
    }
    // A point inside the area or on its edge (on the grid or not).
    [[nodiscard]] constexpr bool Holds(const PointNm point) const noexcept
    {
        const PointNm max = MaxNm();
        return point.xNm >= k_pageAreaMinNm.xNm && point.yNm >= k_pageAreaMinNm.yNm && point.xNm <= max.xNm &&
               point.yNm <= max.yNm;
    }
};

namespace page_detail {

// The rule: the whole cells from the area's first point that end at or before `limitNm`, as grid points.
constexpr std::int32_t PointsUpTo(const std::int64_t limitNm, const std::int64_t firstNm) noexcept
{
    return static_cast<std::int32_t>((limitNm - firstNm) / k_pageCellNm) * k_pageStepsPerCell + 1;
}

constexpr PageArea MakeArea(const PageSize size, const std::string_view name, const std::int64_t widthNm,
                            const std::int64_t heightNm) noexcept
{
    return PageArea{size,
                    name,
                    widthNm,
                    heightNm,
                    PointsUpTo(widthNm - k_pageFrameNm, k_pageAreaMinNm.xNm),
                    PointsUpTo(heightNm - k_pageTitleBlockNm, k_pageAreaMinNm.yNm)};
}

} // namespace page_detail

// The table, in k_pagesInOrder's order.
inline constexpr std::array<PageArea, 3> k_pageAreas{
    page_detail::MakeArea(PageSize::k_A3, "A3", 420'000'000, 297'000'000),
    page_detail::MakeArea(PageSize::k_A2, "A2", 594'000'000, 420'000'000),
    page_detail::MakeArea(PageSize::k_A1, "A1", 841'000'000, 594'000'000)};

[[nodiscard]] constexpr const PageArea& AreaOf(const PageSize size) noexcept
{
    return k_pageAreas.at(static_cast<std::size_t>(size));
}

// Part 1's A3 area (T2.5 rule 6), and the two bigger pages by the same rule.
static_assert(AreaOf(PageSize::k_A3).columns == 311 && AreaOf(PageSize::k_A3).rows == 191);
static_assert(AreaOf(PageSize::k_A3).MaxNm() == PointNm{406'400'000, 254'000'000});
static_assert(AreaOf(PageSize::k_A2).columns == 441 && AreaOf(PageSize::k_A2).rows == 281);
static_assert(AreaOf(PageSize::k_A1).columns == 641 && AreaOf(PageSize::k_A1).rows == 421);

// KiCad's paper name of a page: "A3", "A2", "A1".
[[nodiscard]] constexpr std::string_view ToString(const PageSize size) noexcept
{
    return AreaOf(size).name;
}

// A page by its name ("A3", "A2", "A1"); nullopt for any other text.
[[nodiscard]] constexpr std::optional<PageSize> PageSizeNamed(const std::string_view name) noexcept
{
    for (const PageArea& area : k_pageAreas) {
        if (area.name == name) {
            return area.size;
        }
    }
    return std::nullopt;
}

} // namespace perfboard::schematic
