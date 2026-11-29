#include "AllocationCounter.hpp"

#include <atomic>
#include <cstdlib>
#include <new>

namespace {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): the counter the hook needs
std::atomic<std::int64_t> g_allocations{0};
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
std::atomic<bool> g_isCounting{false};

} // namespace

// NOLINTBEGIN(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,misc-new-delete-overloads): a
// counting allocator for this test program only
void* operator new(const std::size_t size)
{
    if (g_isCounting) {
        ++g_allocations;
    }
    if (void* memory = std::malloc(size == 0 ? 1 : size)) {
        return memory;
    }
    throw std::bad_alloc();
}

// Not inlined: GCC would then pair std::free with its own operator new and warn (-Wmismatched-new-delete).
[[gnu::noinline]] void operator delete(void* memory) noexcept
{
    std::free(memory);
}

[[gnu::noinline]] void operator delete(void* memory, std::size_t /* size */) noexcept
{
    std::free(memory);
}
// NOLINTEND(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,misc-new-delete-overloads)

namespace perfboard::solvers::test {

void StartCountingAllocations() noexcept
{
    g_allocations = 0;
    g_isCounting = true;
}

std::int64_t StopCountingAllocations() noexcept
{
    g_isCounting = false;
    return g_allocations.load();
}

} // namespace perfboard::solvers::test
