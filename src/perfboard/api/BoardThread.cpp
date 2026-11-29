#include "perfboard/api/BoardThread.hpp"

#include <exception>
#include <utility>

namespace perfboard::api {

bool BoardThread::Run(const std::function<void()>& work)
{
    Job job{&work, {}};
    std::future<void> done = job.done.get_future();
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_isStopped) {
            return false;
        }
        m_jobs.push_back(std::move(job));
    }
    m_wake.notify_one();
    done.get(); // rethrows the job's exception
    return true;
}

bool BoardThread::RunOne(const std::chrono::milliseconds wait)
{
    std::unique_lock<std::mutex> lock(m_mutex);
    m_wake.wait_for(lock, wait, [this] { return !m_jobs.empty() || m_isStopped; });
    if (m_jobs.empty()) {
        return !m_isStopped;
    }
    Job job = std::move(m_jobs.front());
    m_jobs.pop_front();
    lock.unlock();
    try {
        (*job.work)();
        job.done.set_value();
    } catch (...) {
        job.done.set_exception(std::current_exception());
    }
    return true;
}

std::size_t BoardThread::GetPendingCount()
{
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_jobs.size();
}

void BoardThread::Stop()
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_isStopped = true;
    }
    m_wake.notify_all();
}

} // namespace perfboard::api
