#include "perfboard/solvers/SearchControl.hpp"

#include <algorithm>

namespace perfboard::solvers {

SearchProgress SearchControl::GetProgress() const
{
    SearchProgress progress;
    progress.tries = m_tries.load(std::memory_order_relaxed);
    progress.totalTries = m_totalTries.load(std::memory_order_relaxed);
    progress.seedsDone = m_seedsDone.load(std::memory_order_relaxed);
    progress.seeds = m_seeds.load(std::memory_order_relaxed);
    const std::scoped_lock lock(m_bestMutex);
    progress.bestCost = m_bestCost;
    return progress;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the tries, then the seeds, as in SearchProgress
void SearchControl::Start(const std::int64_t totalTries, const std::int32_t seeds,
                          const std::optional<Clock::time_point> deadline)
{
    m_totalTries.store(totalTries, std::memory_order_relaxed);
    m_seeds.store(seeds, std::memory_order_relaxed);
    m_deadline = deadline;
}

bool SearchControl::Report(const std::int64_t tries) noexcept
{
    m_tries.fetch_add(tries, std::memory_order_relaxed);
    // The last report of a seed that ran its whole budget may also land past the deadline: the job then says
    // it is not repeatable although nothing was cut (a safe mistake).
    if (m_deadline && Clock::now() >= *m_deadline) {
        m_isPastDeadline.store(true);
    }
    return IsCancelled() || m_isPastDeadline.load();
}

bool SearchControl::ShouldSkipSeed() noexcept
{
    return Report(0);
}

void SearchControl::FinishSeed(const double cost, const bool isLegal)
{
    m_seedsDone.fetch_add(1, std::memory_order_relaxed);
    if (!isLegal) {
        return;
    }
    const std::scoped_lock lock(m_bestMutex);
    m_bestCost = m_bestCost ? std::min(*m_bestCost, cost) : cost;
}

} // namespace perfboard::solvers
