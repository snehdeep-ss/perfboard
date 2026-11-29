// Contracts: checks that catch bugs early (docs/CODING_STANDARD.md §3.4).
//
// A failed contract is a bug in our code, not a normal error. It prints where it failed
// and stops the program at once (std::abort), so the bug can't spread into a board.
//
//   PB_PRECONDITION(cond, msg)   what a function needs from its caller.    Debug builds only.
//   PB_INVARIANT(cond, msg)      what must stay true inside our own code.  Debug builds only.
//   PB_ASSERT_ALWAYS(cond, msg)  a check that must also run in Release.    All builds.
//
// `msg` must be a string literal (the macros reject anything else). "Debug builds only" means: off when
// NDEBUG is defined (CMake's Release build defines it). When off, `cond` is not run, so it must have no side
// effects.

#pragma once

#include <source_location>

namespace perfboard::core {

// Prints the failed check to stderr and aborts. Called only by the macros below.
[[noreturn]] void ContractFailed(const char* kind, const char* condition, const char* message,
                                 std::source_location where) noexcept;

} // namespace perfboard::core

// Macros are needed here: only a macro can turn the condition into text (#cond) and skip
// evaluating it in Release. Each macro is one expression, so it is safe after an `if` without braces.
// NOLINTBEGIN(cppcoreguidelines-macro-usage): see the comment above.
#define PB_DETAIL_CONTRACT_CHECK(kind, cond, msg)                                                            \
    (static_cast<bool>(cond)                                                                                 \
         ? static_cast<void>(0)                                                                              \
         : ::perfboard::core::ContractFailed(kind, #cond, "" msg, std::source_location::current()))

// Off: `cond` and `msg` are still compiled the same way as when on (so Release can't accept code
// that Debug rejects, or the other way round), but never run.
#define PB_DETAIL_CONTRACT_OFF(cond, msg)                                                                    \
    (static_cast<void>(sizeof(static_cast<bool>(cond))), static_cast<void>(sizeof("" msg)))

#define PB_ASSERT_ALWAYS(cond, msg) PB_DETAIL_CONTRACT_CHECK("assertion", cond, msg)

#ifdef NDEBUG
#define PB_PRECONDITION(cond, msg) PB_DETAIL_CONTRACT_OFF(cond, msg)
#define PB_INVARIANT(cond, msg) PB_DETAIL_CONTRACT_OFF(cond, msg)
#else
#define PB_PRECONDITION(cond, msg) PB_DETAIL_CONTRACT_CHECK("precondition", cond, msg)
#define PB_INVARIANT(cond, msg) PB_DETAIL_CONTRACT_CHECK("invariant", cond, msg)
#endif
// NOLINTEND(cppcoreguidelines-macro-usage)
