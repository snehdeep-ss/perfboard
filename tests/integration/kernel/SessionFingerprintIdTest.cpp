// B809: a board fingerprint draws no KiCad item ID on the board thread. KiCad's writer, whose text the
// fingerprint and the hashes hash, draws one on every call (the default drill-symbol profile it compares the
// board's with holds a KIID), so it runs on a thread of its own (kicad/BoardFingerprint.cpp,
// RunOnOwnKicadThread). The check: after the same edit, the next ID this thread draws is the same whether a
// fingerprint was asked before or not (B447), for every caller: Session::ComputeFingerprint and
// ComputeHashes (the API's GetSessionInfo with_fingerprint), the `fingerprint` and `journal` request lines
// (RequestRunner), the entries' fingerprints (SessionOptions::shouldFingerprintEntries) and the replay that
// compares them.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/RequestRunner.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <optional>
#include <string>

namespace {

namespace kernel = perfboard::kernel;
namespace kicad = perfboard::kicad;

using kernel::Session;

std::filesystem::path Ecc83()
{
    return perfboard::test_boards::FindTestBoard("ecc83-pp").path;
}

kernel::SessionOptions Options(const bool shouldFingerprintEntries)
{
    return {
        .engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = shouldFingerprintEntries};
}

// Moves C1 2 mm to the right: one committed edit.
void MoveC1(Session& session)
{
    for (const kicad::FootprintInfo& part : session.ListFootprints()) {
        if (part.refdes != "C1") {
            continue;
        }
        kernel::PlaceAt place;
        place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
        place.position = part.placement.anchor;
        place.position.x = place.position.x + perfboard::core::Nm(2'000'000);
        place.rotation = part.placement.angle;
        kernel::Transaction transaction;
        transaction.intent = "test: move C1";
        transaction.ops.push_back({.opId = "move", .rationale = {}, .sources = {}, .kind = place});
        ASSERT_TRUE(session.Apply(transaction).isCommitted);
        return;
    }
    FAIL() << "ecc83-pp has no C1";
}

// What a session asks before the same edit.
enum class Before : std::uint8_t { k_Nothing, k_Fingerprint, k_Hashes, k_FingerprintLine, k_JournalLine };

// The next KiCad ID this thread draws after `before`, then the move, in a session that fingerprints its
// entries or not.
std::string NextIdAfter(const Before before, const bool shouldFingerprintEntries = false)
{
    Session session(Ecc83(), Options(shouldFingerprintEntries));
    switch (before) {
    case Before::k_Nothing:
        break;
    case Before::k_Fingerprint:
        static_cast<void>(session.ComputeFingerprint());
        break;
    case Before::k_Hashes:
        static_cast<void>(session.ComputeHashes());
        break;
    case Before::k_FingerprintLine:
        EXPECT_FALSE(kernel::AnswerRequest(session, kernel::FingerprintRequest{}).empty());
        break;
    case Before::k_JournalLine:
        EXPECT_FALSE(kernel::AnswerRequest(session, kernel::JournalRequest{}).empty());
        break;
    }
    MoveC1(session);
    return kicad::DrawKicadItemId();
}

// The next KiCad ID this thread draws after the replay of one move, recorded with its entry's fingerprint or
// without (the replay compares a recorded fingerprint, so it computes one more).
std::string NextIdAfterReplay(const bool shouldFingerprintEntries)
{
    std::optional<kernel::JournalHeader> header;
    std::optional<kernel::Journal> journal;
    {
        Session session(Ecc83(), Options(shouldFingerprintEntries));
        MoveC1(session);
        header = session.GetHeaderConst();
        journal = session.GetJournalConst();
    }
    if (journal->GetEntriesConst().empty()) { // MoveC1 failed: there is no entry to look at, nor to replay
        ADD_FAILURE() << "the move made no journal entry";
        return {};
    }
    EXPECT_EQ(journal->GetEntriesConst().back().fingerprint.has_value(), shouldFingerprintEntries);
    const kernel::ReplayResult replay = Session::Replay(Ecc83(), *header, *journal);
    if (replay.error) {
        ADD_FAILURE() << "the replay: " << replay.error->message;
    }
    EXPECT_EQ(replay.entriesReplayed, 1);
    return kicad::DrawKicadItemId();
}

TEST(SessionFingerprintIdTest, AFingerprintDrawsNoIdOnTheBoardThread)
{
    const std::string plain = NextIdAfter(Before::k_Nothing);
    EXPECT_EQ(NextIdAfter(Before::k_Fingerprint), plain) << "ComputeFingerprint";
    EXPECT_EQ(NextIdAfter(Before::k_Hashes), plain) << "ComputeHashes (GetSessionInfo with_fingerprint)";
    EXPECT_EQ(NextIdAfter(Before::k_FingerprintLine), plain) << "the fingerprint request line";
    EXPECT_EQ(NextIdAfter(Before::k_JournalLine), plain) << "the journal request line";
    EXPECT_EQ(NextIdAfter(Before::k_Nothing, /* shouldFingerprintEntries */ true), plain)
        << "the entries' fingerprints";
    EXPECT_EQ(NextIdAfterReplay(/* shouldFingerprintEntries */ true),
              NextIdAfterReplay(/* shouldFingerprintEntries */ false))
        << "the replay's comparison of an entry's fingerprint";
}

// The fingerprint is the same number on its own thread: asked twice, and before and after an edit and its
// undo (the undo gives the board as loaded back, exactly).
TEST(SessionFingerprintIdTest, TheNumberIsTheSameAskedAgain)
{
    Session session(Ecc83(), Options(false));
    const kicad::BoardFingerprint loaded = session.ComputeFingerprint();
    EXPECT_EQ(loaded, session.GetHeaderConst().loadFingerprint);
    EXPECT_EQ(session.ComputeHashes().fingerprint, loaded);
    MoveC1(session);
    EXPECT_NE(session.ComputeFingerprint(), loaded);
    ASSERT_TRUE(session.Undo(0, "back to the board as loaded").isCommitted);
    EXPECT_EQ(session.ComputeFingerprint(), loaded);
}

} // namespace
