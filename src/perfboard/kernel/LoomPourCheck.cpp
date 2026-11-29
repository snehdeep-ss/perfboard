// LoomPourCheck (L1-V2): LoomPourCheck.hpp says what and why.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#include "perfboard/kernel/LoomPourCheck.hpp"

#include "perfboard/kernel/TransactionPlanner.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace perfboard::kernel {

namespace {

bool IsCancel(const std::optional<ErrorInfo>& reason)
{
    return reason && reason->code == error_code::k_jobCancelled;
}

} // namespace

std::optional<ErrorInfo> CheckPours(OwnRoute& route, const PourCheck& check, const StopCheck& stop,
                                    RouteTiming& timing)
{
    if (!check) {
        return std::nullopt;
    }
    const std::vector<kicad::TrackData> vias = route.PourVias();
    if (vias.empty()) {
        return std::nullopt;
    }
    const std::optional<ErrorInfo> reason = stop();
    if (IsCancel(reason)) {
        route.SkipPourCheck("a cancel came before the trial");
        return reason.value_or(ErrorInfo{});
    }
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    const std::optional<std::vector<std::uint8_t>> isJoined = check(route.Tracks(), vias);
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    timing.pourCheckMs = ms;
    if (std::optional<ErrorInfo> after = stop(); IsCancel(after)) {
        route.SkipPourCheck("a cancel came during the trial");
        return after;
    }
    if (!isJoined) {
        route.SkipPourCheck("the trial import refused the tracks");
        return std::nullopt;
    }
    route.ApplyPourCheck(*isJoined, ms,
                         reason ? std::string_view("run after a time stop") : std::string_view());
    return std::nullopt;
}

} // namespace perfboard::kernel
