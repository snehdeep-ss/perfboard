// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/KicadThreads.hpp"

#include "perfboard/core/Contracts.hpp"

#include <advanced_config.h>
#include <algorithm>
#include <cstddef>
#include <thread>
#include <thread_pool.h>

namespace perfboard::kicad {

// As KICAD_SINGLETON::Init sizes the pool at start-up: KiCad's "maximum threads" setting, or one thread per
// core when it is 0 (the pool's own rule for 0).
std::size_t CountAllKicadThreads()
{
    const int setting = std::max(0, ADVANCED_CFG::GetCfg().m_MaximumThreads);
    if (setting > 0) {
        return static_cast<std::size_t>(setting);
    }
    return std::max<std::size_t>(1, std::thread::hardware_concurrency());
}

void SizeKicadThreadPool(const ThreadUse use)
{
    switch (use) {
    case ThreadUse::k_All:
        SizeKicadThreadPool(CountAllKicadThreads());
        return;
    }
}

void SizeKicadThreadPool(const std::size_t threads)
{
    PB_ASSERT_ALWAYS(threads >= 1, "SizeKicadThreadPool: a pool has at least one thread");
    thread_pool& pool = GetKiCadThreadPool();
    if (pool.get_thread_count() != threads) {
        pool.reset(threads);
    }
}

} // namespace perfboard::kicad
