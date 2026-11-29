// Deadline: a time limit for one piece of a test that could wait forever (B601: KiCad's zone fill did).
//
// A call that never returns can't fail a test by itself, and GoogleTest can't stop it. So a Deadline watches
// from a thread of its own: if it is not destroyed (the guarded work has returned) within its limit, it
// writes one line naming the work and ends the whole test program with a failure. No KiCad.

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace perfboard::test_time {

class Deadline
{
public:
    // `what` names the guarded work in the failure line, e.g. "ZoneTwinsTest: the refill (B601)".
    Deadline(const std::chrono::seconds limit, std::string what)
        : m_what(std::move(what)), m_watch([this, limit] {
              std::unique_lock<std::mutex> lock(m_mutex);
              if (!m_wake.wait_for(lock, limit, [this] { return m_isDone; })) {
                  static_cast<void>(std::fputs(
                      std::format("{} did not end in {} s\n", m_what, limit.count()).c_str(), stderr));
                  std::_Exit(EXIT_FAILURE); // the work never returns: nothing else can end the test
              }
          })
    {
    }

    ~Deadline()
    {
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_isDone = true;
        }
        m_wake.notify_one();
        m_watch.join();
    }

    Deadline(const Deadline&) = delete;
    Deadline& operator=(const Deadline&) = delete;
    Deadline(Deadline&&) = delete;
    Deadline& operator=(Deadline&&) = delete;

private:
    std::string m_what;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_isDone = false;
    std::thread m_watch; // last: it starts once the members it uses exist
};

} // namespace perfboard::test_time
