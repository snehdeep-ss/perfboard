// B173 (D1-T17c): a DRC between edits. KiCad's DRC rebuilds the board's connectivity from scratch, in board
// order, where an edit's update had put changed items last; KiCad then listed the nets it changed by itself
// in the next edit in another order, and the head-to-head pilot's journal didn't replay. The board never
// changed. The case is the pilot's, shortened (tests/integration/requests/one-air-max-drc-between.jsonl).
//
// B241 (SK-T10): a via left touching only a zone. A rebuild gives it the zone's net, but an edit didn't look
// at it again, so a DRC changed the board itself. Fixed by patch 0006. The case is a head-to-head run's,
// shortened (tests/integration/requests/multichannel-via-left-on-zone.jsonl).
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Session.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <variant>
#include <vector>

namespace {

using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::UndoRecord;
using namespace perfboard::kernel;

std::filesystem::path OneAirMax()
{
    return perfboard::test_boards::FindTestBoard("One-Air-Max").path;
}

std::filesystem::path Multichannel()
{
    return perfboard::test_boards::FindTestBoard("multichannel_mixer-unrouted").path;
}

constexpr std::string_view k_oneAirMaxCase = "one-air-max-drc-between.jsonl";
constexpr std::string_view k_viaOnZoneCase = "multichannel-via-left-on-zone.jsonl";
constexpr std::string_view k_ecc83LoomCase = "ecc83-loom-drc-between.jsonl";

std::filesystem::path Ecc83()
{
    return perfboard::test_boards::FindTestBoard("ecc83-pp").path;
}

// Runs a case's requests in `session`; with `shouldRunDrc`, a DRC after each, which must leave the board as
// it was.
void RunTheCase(Session& session, const std::string_view requestFile, const bool shouldRunDrc)
{
    std::ifstream requests(perfboard::test_boards::RequestFile(requestFile));
    ASSERT_TRUE(requests.is_open());
    std::string line;
    while (std::getline(requests, line)) {
        if (line.empty() || line.starts_with('#')) {
            continue;
        }
        const ParsedRequest parsed = ParseRequestLine(line);
        if (!parsed.request) {
            FAIL() << parsed.error;
        }
        const Request& request = *parsed.request;
        ApplyResult result;
        if (const auto* transaction = std::get_if<Transaction>(&request)) {
            result = session.Apply(*transaction);
        } else if (const auto* route = std::get_if<RouteRequest>(&request)) {
            result = session.Route(*route).apply;
        } else {
            ASSERT_TRUE(std::holds_alternative<UndoRequest>(request)) << line.substr(0, 80);
            const auto& undo = std::get<UndoRequest>(request);
            result = session.Undo(undo.toRevision, undo.intent);
        }
        ASSERT_TRUE(result.isCommitted) << line.substr(0, 80);
        if (shouldRunDrc) {
            const BoardFingerprint before = session.ComputeFingerprint();
            static_cast<void>(session.RunDrc());
            ASSERT_EQ(session.ComputeFingerprint(), before)
                << "the DRC after revision " << result.newRevision;
        }
    }
}

// The same work gives the same journal (Journal.hpp), with or without DRC calls between the edits, and it
// replays. Fails without RecordingCommit's sort.
TEST(SessionDrcReplayTest, ADrcBetweenEditsChangesNeitherTheBoardNorTheJournal)
{
    std::optional<JournalHeader> header;
    std::optional<Journal> withDrc;
    std::optional<BoardFingerprint> atEnd;
    {
        Session session(OneAirMax(), {"test", "test", false});
        RunTheCase(session, k_oneAirMaxCase, /* shouldRunDrc */ true);
        ASSERT_FALSE(HasFatalFailure());
        header = session.GetHeaderConst();
        withDrc = session.GetJournalConst();
        atEnd = session.ComputeFingerprint();
    } // one board per process: each session is gone before the next loads the board
    std::optional<Journal> withoutDrc;
    {
        Session session(OneAirMax(), {"test", "test", false});
        RunTheCase(session, k_oneAirMaxCase, /* shouldRunDrc */ false);
        ASSERT_FALSE(HasFatalFailure());
        withoutDrc = session.GetJournalConst();
    }
    const std::vector<JournalEntry>& drcEntries = withDrc->GetEntriesConst();
    const std::vector<JournalEntry>& plainEntries = withoutDrc->GetEntriesConst();
    ASSERT_EQ(drcEntries.size(), plainEntries.size());
    for (std::size_t i = 0; i < drcEntries.size(); ++i) {
        EXPECT_TRUE(drcEntries[i].undo == plainEntries[i].undo) << "revision " << drcEntries[i].revision;
        EXPECT_TRUE(drcEntries[i].after == plainEntries[i].after) << "revision " << drcEntries[i].revision;
    }
    const ReplayResult replay = Session::Replay(OneAirMax(), *header, *withDrc);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.entriesReplayed, static_cast<std::int64_t>(withDrc->GetHeadRevision()));
    EXPECT_EQ(replay.fingerprint, atEnd);
}

// M5-T6 (B447): on ecc83 every part is compared with its project's library, and that check draws new IDs on
// the thread that runs the DRC (LibraryChecksTest shows it). New items made after it (Loom's route, undone
// and done again) must still come out the same: the same journal and fingerprint with or without a DRC after
// each step.
TEST(SessionDrcReplayTest, LibraryChecksBetweenEditsChangeNeitherTheRouteNorTheJournal)
{
    // The journal line as `perfboard-engine run` prints it (its header, every entry, the head's fingerprint).
    // M5-T11 (B447, B609): `isDrcAtOpen` runs one full DRC straight after the open, before the first edit, as
    // the MCP adapter's open_board now does; the case had only DRCs after each step.
    const auto run = [](const bool shouldRunDrc, const bool isDrcAtOpen) {
        Session session(Ecc83(), {"test", "test", false});
        if (isDrcAtOpen) {
            static_cast<void>(session.RunDrc());
        }
        RunTheCase(session, k_ecc83LoomCase, shouldRunDrc);
        EXPECT_EQ(session.GetJournalConst().GetHeadRevision(), 4U);
        return JournalLine(session.GetHeaderConst(), session.GetJournalConst(), session.ComputeFingerprint());
    }; // one board per process: each session is gone before the next loads the board
    const std::string withDrc = run(true, false);
    ASSERT_FALSE(HasFatalFailure());
    const std::string withoutDrc = run(false, false);
    ASSERT_FALSE(HasFatalFailure());
    const std::string withDrcAtOpen = run(false, true);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(withDrc, withoutDrc);       // byte for byte, the fingerprints too
    EXPECT_EQ(withDrcAtOpen, withoutDrc); // a full DRC before the first edit changes nothing either
}

// The net a saved board gives item `id`: the last (net "...") before its uuid in the file.
std::string NetInFile(Session& session, const std::string_view id)
{
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / ("perfboard-via-on-zone-" + std::to_string(::getpid()));
    std::filesystem::create_directories(folder);
    const std::filesystem::path copy = folder / "board.kicad_pcb";
    session.SaveCopy(copy);
    std::stringstream text;
    text << std::ifstream(copy).rdbuf();
    std::filesystem::remove_all(folder); // SaveCopy won't write over a file, and each call saves anew
    const std::string board = text.str();
    const std::size_t at = board.find(id);
    if (at == std::string::npos) {
        return "no such item";
    }
    constexpr std::string_view k_netStart = "(net \"";
    const std::size_t net = board.rfind(k_netStart, at);
    if (net == std::string::npos) {
        return "no net";
    }
    const std::size_t start = net + k_netStart.size();
    return board.substr(start, board.find('"', start) - start);
}

// The net code a commit recorded for item `id` before changing it; nothing if it didn't record the item.
std::optional<std::int32_t> OldNetIn(const JournalEntry& entry, const std::string_view id)
{
    const auto* record = std::get_if<UndoRecord>(&entry.undo.front());
    if (record == nullptr) {
        return std::nullopt;
    }
    const auto found =
        std::find_if(record->netChanges.begin(), record->netChanges.end(),
                     [id](const perfboard::kicad::NetChange& change) { return change.itemId == id; });
    return found == record->netChanges.end() ? std::nullopt : std::optional(found->oldNetCode);
}

// An undo of the case, which must give the net back exactly, and which a DRC must then leave alone.
void UndoAndCheck(Session& session, const std::uint64_t toRevision, const std::string_view via,
                  const std::string_view expectedNet)
{
    const ApplyResult undone = session.Undo(toRevision, "undo to " + std::to_string(toRevision));
    ASSERT_TRUE(undone.isCommitted);
    EXPECT_EQ(undone.netsNotRestored, 0);
    EXPECT_EQ(NetInFile(session, via), expectedNet);
    const BoardFingerprint before = session.ComputeFingerprint();
    static_cast<void>(session.RunDrc());
    EXPECT_EQ(session.ComputeFingerprint(), before) << "the DRC after the undo to " << toRevision;
}

// B241: the via's net follows the pad and then the zone at each edit, inside the commit, so a DRC changes
// nothing, the journal is the same with or without DRC calls, undo gives the board back exactly, and the
// whole journal replays, each revision's whole board checked. Fails without patch 0006: the DRC after
// revision 2 changes the board.
TEST(SessionDrcReplayTest, AViaLeftOnAZoneTakesItsNetInTheEditNotInTheDrc)
{
    constexpr std::string_view k_via = "cdf77665-1871-43db-94df-cc101b788a97";
    std::optional<JournalHeader> header;
    std::optional<Journal> withDrc;
    std::optional<Journal> withUndos;
    std::optional<BoardFingerprint> atEnd;
    {
        Session session(Multichannel(), {"test", "test", /* shouldFingerprintEntries */ true});
        const BoardFingerprint atStart = session.ComputeFingerprint();
        EXPECT_EQ(NetInFile(session, k_via), "GND");
        RunTheCase(session, k_viaOnZoneCase, /* shouldRunDrc */ true);
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(NetInFile(session, k_via), "GND");
        header = session.GetHeaderConst();
        withDrc = session.GetJournalConst();

        // Each commit recorded the net the via had just before it: GND, then the pad's +12V.
        const std::vector<JournalEntry>& entries = withDrc->GetEntriesConst();
        ASSERT_EQ(entries.size(), 2U);
        const std::optional<std::int32_t> gnd = OldNetIn(entries[0], k_via);
        const std::optional<std::int32_t> plus12V = OldNetIn(entries[1], k_via);
        ASSERT_TRUE(gnd.has_value()) << "the commit that puts C12 on the via must record the via's change";
        ASSERT_TRUE(plus12V.has_value()) << "the commit that moves C12 away must record the via's change";
        EXPECT_NE(gnd, plus12V);

        UndoAndCheck(session, 1, k_via, "+12V");
        ASSERT_FALSE(HasFailure());
        UndoAndCheck(session, 0, k_via, "GND");
        ASSERT_FALSE(HasFailure());
        EXPECT_EQ(session.ComputeFingerprint(), atStart);
        withUndos = session.GetJournalConst();
        atEnd = session.ComputeFingerprint();
    }
    std::optional<Journal> withoutDrc;
    {
        Session session(Multichannel(), {"test", "test", false});
        RunTheCase(session, k_viaOnZoneCase, /* shouldRunDrc */ false);
        ASSERT_FALSE(HasFatalFailure());
        withoutDrc = session.GetJournalConst();
    }
    const std::vector<JournalEntry>& drcEntries = withDrc->GetEntriesConst();
    const std::vector<JournalEntry>& plainEntries = withoutDrc->GetEntriesConst();
    ASSERT_EQ(drcEntries.size(), plainEntries.size());
    for (std::size_t i = 0; i < drcEntries.size(); ++i) {
        EXPECT_TRUE(drcEntries[i].undo == plainEntries[i].undo) << "revision " << drcEntries[i].revision;
        EXPECT_TRUE(drcEntries[i].after == plainEntries[i].after) << "revision " << drcEntries[i].revision;
    }
    const ReplayResult replay = Session::Replay(Multichannel(), *header, *withUndos);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.fingerprint, atEnd);
}

// A journal saved before the sort lists those nets in KiCad's order; it must still replay (the head-to-head
// pilot's journals are such). Made here by reversing every record's list, the undo's too: in this case each
// record names an item only once, so the reversed list is an order KiCad could have given. Fails without the
// replay's per-item compare (IsSameUndo in Session.cpp).
TEST(SessionDrcReplayTest, AJournalSavedBeforeTheSortStillReplays)
{
    std::optional<JournalHeader> header;
    std::optional<Journal> journal;
    std::optional<BoardFingerprint> atEnd;
    {
        Session session(OneAirMax(), {"test", "test", false});
        RunTheCase(session, k_oneAirMaxCase, /* shouldRunDrc */ false);
        ASSERT_FALSE(HasFatalFailure());
        header = session.GetHeaderConst();
        journal = session.GetJournalConst();
        atEnd = session.ComputeFingerprint();
    }
    Journal unsorted;
    int reversed = 0;
    for (JournalEntry entry : journal->GetEntriesConst()) {
        for (UndoStep& step : entry.undo) {
            auto* record = std::get_if<UndoRecord>(&step);
            if (record != nullptr && record->netChanges.size() > 1) {
                std::reverse(record->netChanges.begin(), record->netChanges.end());
                ++reversed;
            }
        }
        unsorted.Append(std::move(entry));
    }
    ASSERT_GT(reversed, 0) << "the case no longer makes KiCad change nets by itself: it tests nothing";
    const ReplayResult replay = Session::Replay(OneAirMax(), *header, unsorted);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.entriesReplayed, static_cast<std::int64_t>(unsorted.GetHeadRevision()));
    EXPECT_EQ(replay.fingerprint, atEnd);
}

} // namespace
