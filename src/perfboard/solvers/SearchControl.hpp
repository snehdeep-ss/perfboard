// SearchControl (D1-T8): what a running placement search shares with the outside, safe from any thread.
//
// PlacementSearch::Run starts it (the total tries, and the job's deadline from its time budget: one deadline
// for the whole job), its annealers add their tries every k_reportEvery tries and stop at the deadline or
// when it is cancelled, and each finished seed reports its cost. A caller on another thread (the gRPC
// handler) reads the progress and may cancel. A search that was stopped (cancelled, or past the deadline)
// says it is not repeatable; one that wasn't gives the same result as without a control.
//
// Plain C++: no KiCad.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>

namespace perfboard::solvers {

// How often an annealer reports its tries and looks at the control (a power of two).
inline constexpr std::int64_t k_reportEvery = 4'096;

struct SearchProgress
{
    std::int64_t tries = 0;      // annealing tries done, all seeds
    std::int64_t totalTries = 0; // all seeds' budgets
    std::int32_t seedsDone = 0;
    std::int32_t seeds = 0;
    std::optional<double> bestCost; // the cheapest legal seed done so far
};

class SearchControl
{
public:
    using Clock = std::chrono::steady_clock;

    SearchControl() = default;
    SearchControl(const SearchControl&) = delete;
    SearchControl& operator=(const SearchControl&) = delete;
    SearchControl(SearchControl&&) = delete;
    SearchControl& operator=(SearchControl&&) = delete;
    ~SearchControl() = default;

    // From any thread: stop the search as soon as its seeds look (within k_reportEvery tries each).
    void Cancel() noexcept { m_isCancelled.store(true, std::memory_order_relaxed); }
    [[nodiscard]] bool IsCancelled() const noexcept { return m_isCancelled.load(std::memory_order_relaxed); }

    [[nodiscard]] SearchProgress GetProgress() const;

    // PlacementSearch::Run, before its seeds start: the work ahead and the deadline (nothing: none).
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the tries, then the seeds, as in SearchProgress
    void Start(std::int64_t totalTries, std::int32_t seeds, std::optional<Clock::time_point> deadline);
    // An annealer, every k_reportEvery tries and at its end: `tries` more done. True if it must stop now
    // (cancelled, or past the deadline).
    [[nodiscard]] bool Report(std::int64_t tries) noexcept;
    // A seed is done.
    void FinishSeed(double cost, bool isLegal);

    // Whether a seed that hasn't started must be skipped: cancelled, or past the deadline (looks at the
    // clock).
    [[nodiscard]] bool ShouldSkipSeed() noexcept;

    // Whether the search was stopped early: cancelled, or a seed reached the deadline.
    [[nodiscard]] bool WasStopped() const noexcept { return IsCancelled() || m_isPastDeadline.load(); }

private:
    std::atomic<bool> m_isCancelled{false};
    std::atomic<bool> m_isPastDeadline{false};
    std::atomic<std::int64_t> m_tries{0};
    std::atomic<std::int32_t> m_seedsDone{0};
    std::atomic<std::int64_t> m_totalTries{0}; // atomic: a reader may look while Start runs
    std::atomic<std::int32_t> m_seeds{0};
    std::optional<Clock::time_point>
        m_deadline;                 // set by Start before the seeds' threads start, then only read
    mutable std::mutex m_bestMutex; // guards m_bestCost (once per seed: never in the annealing loop)
    std::optional<double> m_bestCost;
};

} // namespace perfboard::solvers
