// L1-F2 (B623): the undo memory's byte limit on real boards. Long tests (smoke runs them): each refill of a
// big board takes about a second.
//
// 1. The journal's count means memory: one refill (and one undo of it) grows the journal's count by about
// what
//    it grows the heap in use, on One-Air-Max, cm5, tinytapeout and Jetson (the largest stress board). The F2
//    note's rule: within 0.7 to 1.3 times on One-Air-Max; the others are printed.
// 2. Refills on One-Air-Max under the engine's default limit (kernel::k_defaultMaxJournalBytes) are refused
//    once the journal holds the limit, and the refusal changes nothing: the board's fingerprint, the head
//    revision, the journal's entries and bytes. An undo and a redo still work after it. How many refills it
//    took, the bytes and the process's memory then are printed.
// 3. A normal session on One-Air-Max (open, route, refill, full DRC, save) stays far under the limit: its
//    journal's bytes are printed, entry by entry.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kernel/Journal.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <malloc.h>
#include <optional>
#include <string>

namespace {

using perfboard::kicad::BoardFingerprint;
using namespace perfboard::kernel;

SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

// The heap in use now, all of glibc's heaps and its mapped blocks (freed memory not counted).
std::int64_t HeapInUse()
{
    const struct mallinfo2 info = mallinfo2();
    return static_cast<std::int64_t>(info.uordblks + info.hblkhd);
}

// The process's resident memory (VmRSS), in bytes; 0 if it can't be read.
std::int64_t ResidentBytes()
{
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with("VmRSS:")) {
            return std::stoll(line.substr(6)) * 1'000; // kB (KiB, as the kernel writes it), near enough
        }
    }
    return 0;
}

double Mb(const std::int64_t bytes)
{
    return static_cast<double>(bytes) / 1e6;
}

Transaction RefillAlone()
{
    Transaction transaction;
    transaction.intent = "test: refill";
    transaction.checks.refillZones = true;
    return transaction;
}

std::int64_t JournalBytes(const Session& session)
{
    return static_cast<std::int64_t>(session.GetJournalConst().GetBytes());
}

// One call's growth: of the journal's count and of the heap in use.
struct Growth
{
    std::int64_t counted = 0;
    std::int64_t heap = 0;
};

template <typename TCall> Growth Measure(const Session& session, const TCall& call)
{
    const std::int64_t counted = JournalBytes(session);
    const std::int64_t heap = HeapInUse();
    call();
    return {JournalBytes(session) - counted, HeapInUse() - heap};
}

class UndoMemoryLong : public ::testing::TestWithParam<std::string>
{
};

// 1. The first refill is left out (KiCad's caches fill on it); the next three refills and an undo of the last
// are measured.
TEST_P(UndoMemoryLong, ARefillCostsWhatTheJournalCounts)
{
    Session session(perfboard::test_boards::FindTestBoard(GetParam()).path, Options());
    ASSERT_TRUE(session.Apply(RefillAlone()).isCommitted);
    Growth refills;
    for (int i = 0; i < 3; ++i) {
        const Growth one =
            Measure(session, [&session] { ASSERT_TRUE(session.Apply(RefillAlone()).isCommitted); });
        std::cout << std::format("[ undo memory ] {}: refill {}: counted {:.2f} MB, heap {:.2f} MB\n",
                                 GetParam(), i + 2, Mb(one.counted), Mb(one.heap));
        refills.counted += one.counted;
        refills.heap += one.heap;
    }
    const std::uint64_t head = session.GetHeadRevision();
    const Growth undo = Measure(session, [&session, head] {
        ASSERT_TRUE(session.Undo(head - 1, "test: the last refill back").isCommitted);
    });
    const double ratio = static_cast<double>(refills.counted) / static_cast<double>(refills.heap);
    std::cout << std::format("[ undo memory ] {}: one refill counted {:.2f} MB, heap {:.2f} MB (count / heap "
                             "{:.2f}); its undo counted {:.2f} MB, heap {:.2f} MB; resident {:.0f} MB\n",
                             GetParam(), Mb(refills.counted / 3), Mb(refills.heap / 3), ratio,
                             Mb(undo.counted), Mb(undo.heap), Mb(ResidentBytes()));
    if (GetParam() == "One-Air-Max") { // the F2 note's rule
        EXPECT_GE(ratio, 0.7);
        EXPECT_LE(ratio, 1.3);
    }
}

INSTANTIATE_TEST_SUITE_P(Boards, UndoMemoryLong,
                         ::testing::Values("One-Air-Max", "CM5_MINIMA_3", "tinytapeout-demo",
                                           "jetson-agx-thor-baseboard"),
                         [](const ::testing::TestParamInfo<std::string>& board) {
                             std::string name;
                             std::ranges::copy_if(board.param, std::back_inserter(name),
                                                  [](const char c) { return std::isalnum(c) != 0; });
                             return name;
                         });

// 2. The row's "done when": refills on One-Air-Max refused at the limit, the board unchanged.
TEST(UndoMemoryLimitLong, RefillsOnOneAirMaxAreRefusedAtTheLimit)
{
    constexpr int k_mostRefills =
        5'000; // far past the limit at any refill's size: a loop that can't end fails
    SessionOptions options = Options();
    options.maxJournalBytes = k_defaultMaxJournalBytes;
    Session session(perfboard::test_boards::FindTestBoard("One-Air-Max").path, options);
    const std::int64_t heapAtOpen = HeapInUse();
    const std::int64_t residentAtOpen = ResidentBytes();
    int refills = 0;
    std::optional<ErrorInfo> refused;
    for (; refills < k_mostRefills; ++refills) {
        const ApplyResult result = session.Apply(RefillAlone());
        if (!result.isCommitted) {
            refused = result.transactionError;
            break;
        }
    }
    ASSERT_TRUE(refused.has_value()) << "no refusal after " << refills << " refills";
    const ErrorInfo refusal = refused.value_or(ErrorInfo{});
    EXPECT_EQ(refusal.code, error_code::k_journalFull) << refusal.message;
    const std::uint64_t bytes = session.GetJournalConst().GetBytes();
    EXPECT_GE(bytes, k_defaultMaxJournalBytes);
    std::cout << std::format(
        "[ undo memory ] One-Air-Max: {} refills made, the next refused; journal {:.1f} MB (limit {:.0f} MB) "
        "in "
        "{} entries; heap in use {:.0f} MB (at open {:.0f} MB); resident {:.0f} MB (at open {:.0f} MB)\n"
        "[ undo memory ] the refusal: {} (hint: {})\n",
        refills, Mb(static_cast<std::int64_t>(bytes)),
        Mb(static_cast<std::int64_t>(k_defaultMaxJournalBytes)), session.GetHeadRevision(), Mb(HeapInUse()),
        Mb(heapAtOpen), Mb(ResidentBytes()), Mb(residentAtOpen), refusal.message, refusal.hint);

    // Nothing changed: asked again, with every number looked at before and after.
    const BoardFingerprint before = session.ComputeFingerprint();
    const std::uint64_t head = session.GetHeadRevision();
    const std::size_t entries = session.GetJournalConst().GetEntriesConst().size();
    const ApplyResult again = session.Apply(RefillAlone());
    EXPECT_FALSE(again.isCommitted);
    EXPECT_EQ(again.transactionError.value_or(ErrorInfo{}).code, error_code::k_journalFull);
    EXPECT_EQ(again.newRevision, head);
    EXPECT_FALSE(again.refill.has_value());
    EXPECT_EQ(session.GetHeadRevision(), head);
    EXPECT_EQ(session.GetJournalConst().GetEntriesConst().size(), entries);
    EXPECT_EQ(session.GetJournalConst().GetBytes(), bytes);
    EXPECT_EQ(session.ComputeFingerprint(), before);

    // The way back still works: an undo of the last refill, and its redo.
    const ApplyResult undone = session.Undo(head - 1, "test: the last refill back");
    EXPECT_TRUE(undone.isCommitted) << undone.transactionError.value_or(ErrorInfo{}).message;
    const ApplyResult redone = session.Undo(head, "test: and again");
    EXPECT_TRUE(redone.isCommitted) << redone.transactionError.value_or(ErrorInfo{}).message;
    EXPECT_EQ(session.ComputeFingerprint(), before);
    EXPECT_LE(session.GetJournalConst().GetBytes(),
              k_defaultMaxJournalBytes + k_defaultMaxJournalBytes / k_undoMarginDivisor);
    std::cout << std::format(
        "[ undo memory ] after an undo and a redo: journal {:.1f} MB; resident {:.0f} MB\n",
        Mb(JournalBytes(session)), Mb(ResidentBytes()));
}

// 3. Open, route (our own router, from an empty board), refill, full DRC, save: far under the limit.
TEST(UndoMemoryLimitLong, ANormalSessionOnOneAirMaxStaysFarUnderTheLimit)
{
    SessionOptions options = Options();
    options.maxJournalBytes = k_defaultMaxJournalBytes;
    Session session(perfboard::test_boards::FindTestBoard("One-Air-Max").path, options);
    RouteRequest route;
    route.router = k_loomName;
    route.intent = "test: route the board";
    route.clearExisting = true;
    route.timeBudgetMs = 60 * 60 * 1000; // an hour: a busy machine must not cut it short
    const std::int64_t heapBefore = HeapInUse();
    const RouteResult routed = session.Route(route);
    ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
    const std::int64_t heapAfterRoute = HeapInUse();
    const std::int64_t routeCounted = JournalBytes(session);
    ASSERT_TRUE(session.Apply(RefillAlone()).isCommitted);
    const perfboard::kicad::BoardInspector::DrcResult drc = session.RunDrc();
    EXPECT_TRUE(drc.failure.empty()) << drc.failure;
    EXPECT_FALSE(session.ExportKicadFiles().empty());
    for (const JournalEntry& entry : session.GetJournalConst().GetEntriesConst()) {
        const EntryBytes bytes = MeasureEntry(entry);
        std::cout << std::format("[ undo memory ] normal session: revision {} ({}): {:.2f} MB, of it routing "
                                 "{:.2f} MB\n",
                                 entry.revision, entry.intent, Mb(static_cast<std::int64_t>(bytes.Total())),
                                 Mb(static_cast<std::int64_t>(bytes.routing)));
    }
    const std::int64_t total = JournalBytes(session);
    std::cout << std::format(
        "[ undo memory ] normal session on One-Air-Max: journal {:.2f} MB in {} entries "
        "(limit {:.0f} MB); the route counted {:.2f} MB, the heap grew {:.2f} MB over it; "
        "resident {:.0f} MB\n",
        Mb(total), session.GetHeadRevision(), Mb(static_cast<std::int64_t>(k_defaultMaxJournalBytes)),
        Mb(routeCounted), Mb(heapAfterRoute - heapBefore), Mb(ResidentBytes()));
    EXPECT_LT(total, static_cast<std::int64_t>(k_defaultMaxJournalBytes / 10));
}

} // namespace
