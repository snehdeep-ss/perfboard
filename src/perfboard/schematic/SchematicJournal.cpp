// The journal, its replay plan and the replay's step check (see the header). The JSON lines are written in
// SchematicJournalWrite.cpp and read in SchematicJournalRead.cpp.

#include "perfboard/schematic/SchematicJournal.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::schematic {

namespace {

constexpr std::size_t k_maxShownBytes = 200; // of one layout line in a finding

// The text in backquotes, cut short when long.
std::string Shown(const std::string_view text)
{
    if (text.size() <= k_maxShownBytes) {
        return std::format("`{}`", text);
    }
    return std::format("`{}...` ({} bytes)", text.substr(0, k_maxShownBytes), text.size());
}

// The lines of `text`, without their newlines. A text ending with a newline has no empty line after it.
std::vector<std::string_view> Lines(const std::string_view text)
{
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = std::min(text.find('\n', start), text.size());
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

std::optional<std::string> LayoutDifference(const std::string_view journal, const std::string_view replayed)
{
    if (journal == replayed) {
        return std::nullopt;
    }
    const std::vector<std::string_view> journalLines = Lines(journal);
    const std::vector<std::string_view> replayedLines = Lines(replayed);
    const auto [journalEnd, replayedEnd] = std::ranges::mismatch(journalLines, replayedLines);
    if (journalEnd == journalLines.end() && replayedEnd == replayedLines.end()) {
        // The same lines: the texts differ only in their last newline.
        return std::string("the layout differs in its last newline");
    }
    const auto show = [](const std::vector<std::string_view>& lines, const auto at) {
        return at == lines.end() ? std::string("no such line") : Shown(*at);
    };
    return std::format("the layout differs at line {}: the journal has {}, the replay {}",
                       (journalEnd - journalLines.begin()) + 1, show(journalLines, journalEnd),
                       show(replayedLines, replayedEnd));
}

std::optional<std::string> SheetsDifference(const JournalFacts& journalFacts,
                                            const JournalFacts& replayedFacts)
{
    const std::map<std::string, std::string>& journal = journalFacts.sheetsSha256;
    const std::map<std::string, std::string>& replayed = replayedFacts.sheetsSha256;
    for (const auto& [name, sha256] : journal) {
        const auto found = replayed.find(name);
        if (found == replayed.end()) {
            return std::format("the sheet {} is in the journal but the replay saved no such file",
                               Shown(name));
        }
        if (found->second != sha256) {
            return std::format(
                "the saved sheet {} differs: its sha256 is {} in the journal, {} after the replay",
                Shown(name), sha256, found->second);
        }
    }
    for (const auto& [name, sha256] : replayed) {
        if (!journal.contains(name)) {
            return std::format("the replay saved the sheet {}, which the journal does not have", Shown(name));
        }
    }
    return std::nullopt;
}

} // namespace

std::uint64_t SchematicJournal::Append(SchematicJournalEntry entry)
{
    const std::uint64_t revision = GetHeadRevision() + 1;
    PB_PRECONDITION(entry.kind != SchematicJournalEntry::Kind::k_UndoTo || entry.undoTo < revision,
                    "SchematicJournal::Append: an undo_to entry must name a revision below its own");
    entry.revision = revision;
    m_entries.push_back(std::move(entry));
    return revision;
}

const JournalFacts* SchematicJournal::FindFactsPtrConst(const std::uint64_t revision) const noexcept
{
    if (revision == 0 || revision > GetHeadRevision()) {
        return nullptr;
    }
    return &m_entries[revision - 1].after;
}

std::vector<std::uint64_t> MakeReplayPlan(const SchematicJournal& journal, const std::uint64_t target)
{
    PB_PRECONDITION(target <= journal.GetHeadRevision(), "MakeReplayPlan: the target is above the head");
    const std::vector<SchematicJournalEntry>& entries = journal.GetEntriesConst();
    // Walk back from the target: an apply or layout entry stands on the revision before it, an undo_to entry
    // on the one it brought back. Each step goes strictly down (undoTo < revision), so the walk ends at 0.
    std::vector<std::uint64_t> plan;
    std::uint64_t revision = target;
    while (revision > 0) {
        const SchematicJournalEntry& entry = entries[revision - 1];
        switch (entry.kind) {
        case SchematicJournalEntry::Kind::k_Apply:
        case SchematicJournalEntry::Kind::k_Layout:
            plan.push_back(revision);
            revision -= 1;
            break;
        case SchematicJournalEntry::Kind::k_UndoTo:
            PB_ASSERT_ALWAYS(entry.undoTo < revision, "MakeReplayPlan: an undo_to entry at or above itself");
            revision = entry.undoTo;
            break;
        }
    }
    std::ranges::reverse(plan);
    return plan;
}

std::optional<std::string> FindFactsDifference(const JournalFacts& journal, const JournalFacts& replayed,
                                               const SheetCheck sheets)
{
    if (journal.designDigest != replayed.designDigest) {
        return std::format("the design digest differs: {:016x} in the journal, {:016x} after the replay",
                           journal.designDigest, replayed.designDigest);
    }
    if (std::optional<std::string> layout = LayoutDifference(journal.layoutText, replayed.layoutText)) {
        return layout;
    }
    if (journal.pushCount != replayed.pushCount) {
        return std::format("the push count differs: {} in the journal, {} after the replay",
                           journal.pushCount, replayed.pushCount);
    }
    switch (sheets) {
    case SheetCheck::k_Skip:
        return std::nullopt;
    case SheetCheck::k_Compare:
        return SheetsDifference(journal, replayed);
    }
    return std::nullopt;
}

std::optional<SchErrorInfo> CheckReplayStep(const std::uint64_t revision, const JournalFacts& journal,
                                            const JournalFacts& replayed, const SheetCheck sheets)
{
    std::optional<std::string> difference = FindFactsDifference(journal, replayed, sheets);
    if (!difference) {
        return std::nullopt;
    }
    return SchErrorInfo{std::string(sch_error_code::k_replayDiffers),
                        std::format("revision {}: {}", revision, *difference),
                        "the engine or KiCad version may differ from the one that made the journal"};
}

} // namespace perfboard::schematic
