// PlaceMemory (M7b-T12; the M7b plan's "T12 rule, part 1"): Loom's memory of crowded places. Two nets that
// both want one narrow place took each other's copper out there pass after pass (One-Air-Max's U5.17 and
// U5.18: 9 of 9 times), until the pass limit ended it. The memory counts, for each place, how often copper
// was taken out there; a search then pays more to take copper out in such a place, so one of the two soon
// goes another way.
//
// - The map: square cells of k_memoryCellNm, their edges on multiples of it, so a board always gives the same
//   cells; one count for each cell on each copper layer (an index into the routing facts' copper layers).
//   Every count starts at 0. Only cells that were ever raised are held.
// - It only ever rises: nothing puts a count back, also not a put back of the store.
// - The same answers every time: the counts are whole numbers, and the map is only ever asked by cell, never
//   walked.
// - Asking allocates nothing (a search asks inside its loop); raising may.
//
// No KiCad. Errors: none (a place off the board is just a cell nobody raised).

#pragma once

#include "perfboard/model/Geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace perfboard::solvers {

// The rule's number (its point 1), written before any run, not tuned.
inline constexpr std::int64_t k_memoryCellNm = 1'000'000; // 1 mm

class PlaceMemory
{
public:
    // `layerCount`: the routing facts' copper layers (at least 1, at most 64).
    explicit PlaceMemory(std::size_t layerCount);

    // One more take-out in the cell that holds `at`, on `layer`.
    void Raise(const model::Point& at, std::size_t layer);
    // The same on every layer (two vias in each other's way).
    void RaiseOnEveryLayer(const model::Point& at);

    // How often copper was taken out in the cell that holds `at`, on `layer`.
    [[nodiscard]] std::uint32_t CountAt(const model::Point& at, std::size_t layer) const noexcept;
    // The highest count of that cell over all layers (what a via pays).
    [[nodiscard]] std::uint32_t HighestAt(const model::Point& at) const noexcept;

    // Every count added up: how many times a cell was raised.
    [[nodiscard]] std::int64_t GetTotal() const noexcept { return m_total; }
    [[nodiscard]] std::size_t GetLayerCount() const noexcept { return m_layerCount; }

    // Whether two points lie in the same cell.
    [[nodiscard]] static bool IsSameCell(const model::Point& one, const model::Point& other) noexcept;

private:
    [[nodiscard]] static std::uint64_t KeyOf(const model::Point& at, std::size_t layer) noexcept;

    std::size_t m_layerCount;
    std::unordered_map<std::uint64_t, std::uint32_t> m_counts; // by cell and layer; asked by key only
    std::int64_t m_total = 0;
};

} // namespace perfboard::solvers
