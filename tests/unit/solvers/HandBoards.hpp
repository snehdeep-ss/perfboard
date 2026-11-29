// Small hand-made boards for the solvers' unit tests (no KiCad): parts with box courtyards and two pads each.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace perfboard::solvers::test {

inline model::Point Mm(const double x, const double y)
{
    return {core::Nm(std::llround(x * 1e6)),
            core::Nm(std::llround(y * 1e6))}; // to the nearest nm (18.9 mm exactly)
}

inline model::Box MmBox(const double x0, const double y0, const double x1, const double y1)
{
    return {Mm(x0, y0), Mm(x1, y1)};
}

// A part `refdes` (its ID too) at (x, y) mm with a w x h mm courtyard, unlocked, on the top.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): x and y, then the width and height, as everywhere
inline model::PartInput Part(const std::string& refdes, const double x, const double y, const double w = 2.0,
                             const double h = 2.0)
{
    model::PartInput part;
    part.id = refdes;
    part.refdes = refdes;
    part.pose = {Mm(x, y), 0.0, 1.0, 1.0};
    part.courtyard = MmBox(-w / 2, -h / 2, w / 2, h / 2);
    return part;
}

// Adds `part` with two pads, at -w/4 and +w/4 on its x axis, on nets `left` and `right` (nothing: no net).
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the left pad's net, then the right one's
inline model::PartIndex AddTwoPadPart(model::BoardBuilder& builder, const model::PartInput& part,
                                      const std::optional<std::uint32_t> left,
                                      const std::optional<std::uint32_t> right)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    const model::PartIndex index = builder.AddPart(part);
    const model::Box courtyard = part.courtyard.value_or(model::Box{});
    const core::Nm quarter((courtyard.max.x - courtyard.min.x).GetValue() / 4);
    const auto net = [](const std::optional<std::uint32_t> n) {
        return n ? std::optional(model::NetIndex{*n}) : std::nullopt;
    };
    builder.AddPad({index, {-quarter, core::Nm(0)}, net(left), std::nullopt});
    builder.AddPad({index, {quarter, core::Nm(0)}, net(right), std::nullopt});
    return index;
}

} // namespace perfboard::solvers::test
