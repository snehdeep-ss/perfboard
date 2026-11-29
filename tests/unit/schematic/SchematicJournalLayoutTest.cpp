// M8b2-T8: the journal's `layout` entry (T2.11 T8 rule 3): written and read back byte for byte, every way the
// strict reader refuses one, and the replay plan taking it as a step like an apply. The journal's other
// entries are SchematicJournalTest's.

#include "perfboard/schematic/SchematicJournal.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types

JournalFacts Facts(const std::uint64_t pushCount)
{
    return JournalFacts{ToLayoutText(SchematicLayout{}), 0x0123456789abcdefU, {}, pushCount};
}

SchematicJournalEntry Apply(const std::uint64_t pushCount)
{
    SchematicJournalEntry entry;
    entry.transaction.intent = "a part";
    entry.after = Facts(pushCount);
    return entry;
}

SchematicJournalEntry Layout(const std::vector<std::string>& sheets, const std::uint64_t pushCount)
{
    SchematicJournalEntry entry;
    entry.kind = SchematicJournalEntry::Kind::k_Layout;
    entry.sheets = sheets;
    entry.after = Facts(pushCount);
    return entry;
}

SchematicJournal ThreeEntries()
{
    SchematicJournal journal(SchematicJournalHeader{});
    journal.Append(Apply(1));
    journal.Append(Layout({"/", "power"}, 2));
    journal.Append(Layout({}, 3));
    return journal;
}

std::string ProblemOf(const std::string& text)
{
    auto read = ReadJournalText(text);
    return std::holds_alternative<std::string>(read) ? std::get<std::string>(read) : std::string("(read)");
}

TEST(SchematicJournalLayoutTest, ALayoutEntryIsWrittenInItsFormAndReadsBackToTheSameBytes)
{
    const SchematicJournal journal = ThreeEntries();
    const std::string text = ToJournalText(journal);
    const std::string second = ToJournalLine(journal.GetEntriesConst()[1]);
    EXPECT_TRUE(second.starts_with(R"({"revision":2,"kind":"layout","sheets":["/","power"],"after":{)"))
        << second;
    EXPECT_TRUE(ToJournalLine(journal.GetEntriesConst()[2])
                    .starts_with(R"({"revision":3,"kind":"layout","sheets":[],)"));
    auto read = ReadJournalText(text);
    ASSERT_TRUE(std::holds_alternative<SchematicJournal>(read)) << ProblemOf(text);
    EXPECT_EQ(std::get<SchematicJournal>(read), journal);
    EXPECT_EQ(ToJournalText(std::get<SchematicJournal>(read)), text);
}

TEST(SchematicJournalLayoutTest, TheReaderRefusesALayoutEntryNotInItsForm)
{
    const std::string text = ToJournalText(ThreeEntries());
    const auto replaced = [&text](const std::string& from, const std::string& to) {
        std::string changed = text;
        changed.replace(changed.find(from), from.size(), to);
        return changed;
    };
    EXPECT_EQ(ProblemOf(replaced(R"("sheets":["/","power"])", R"("sheets":["/",3])")),
              R"(line 3: the layout entry's "sheets" holds something that is not a string)");
    EXPECT_EQ(ProblemOf(replaced(R"("sheets":["/","power"])", R"("sheets":["power","power"])")),
              R"(line 3: the layout entry names the sheet "power" twice)");
    EXPECT_EQ(ProblemOf(replaced(R"("sheets":["/","power"],)", "")),
              R"(line 3: the layout entry has no "sheets")");
    EXPECT_EQ(ProblemOf(replaced(R"("sheets":["/","power"])", R"("sheets":["/","power"],"undo_to":1)")),
              R"(line 3: the layout entry has an unknown key "undo_to")");
    EXPECT_EQ(
        ProblemOf(replaced(R"("kind":"layout","sheets":["/","power"])", R"("kind":"tidy","sheets":[])")),
        R"(line 3: the entry's kind is "tidy", not "apply", "undo_to" or "layout")");
}

TEST(SchematicJournalLayoutTest, TheReplayPlanTakesALayoutEntryAsAStep)
{
    SchematicJournal journal = ThreeEntries();
    SchematicJournalEntry undo;
    undo.kind = SchematicJournalEntry::Kind::k_UndoTo;
    undo.undoTo = 2;
    undo.after = Facts(2);
    journal.Append(undo);     // 4: back to the first layout
    journal.Append(Apply(4)); // 5
    using Plan = std::vector<std::uint64_t>;
    EXPECT_EQ(MakeReplayPlan(journal, 3), (Plan{1, 2, 3}));
    EXPECT_EQ(MakeReplayPlan(journal, 4), (Plan{1, 2}));
    EXPECT_EQ(MakeReplayPlan(journal, 5), (Plan{1, 2, 5}));
    EXPECT_EQ(MakeReplayPlan(journal, 1), Plan{1});
}

} // namespace
