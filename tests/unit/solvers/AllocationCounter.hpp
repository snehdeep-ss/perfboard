// A counting allocator for the solvers' unit tests (one test program, so one global operator new): Zone A
// code (CODING_STANDARD §3.1) must allocate nothing while it runs. AllocationCounter.cpp replaces operator
// new.

#pragma once

#include <cstdint>

namespace perfboard::solvers::test {

// Counts every allocation from now until StopCountingAllocations, which returns the count.
void StartCountingAllocations() noexcept;
[[nodiscard]] std::int64_t StopCountingAllocations() noexcept;

} // namespace perfboard::solvers::test
