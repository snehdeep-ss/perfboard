// M8b2-T6a-1b step D3: a field's "shown" mark through the ops (AddSymbol, SetFields), their JSON, the journal
// and the digest. With no mark a design is as before D3: the Reference and the Value shown, the user's own
// fields hidden; an old request, journal or design reads the same.

#include "PlannerTestSupport.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <algorithm>
#include <format>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::ErrorOf;
using test_support::Op;
using test_support::Plan;
using test_support::PlanAccepted;
using test_support::RefusalOf;
using test_support::Transaction;

// A resistor added with fields {Value, Val, MPN} and the marks `shown`.
SchOp AddMarked(std::map<std::string, bool> shown)
{
    return Op("r", AddSymbol{"R",
                             "Device:R",
                             "",
                             "",
                             {{"Value", "R_10k_0402"}, {"Val", "10k"}, {"MPN", "RC0402"}},
                             std::move(shown)});
}

const Part& PartOf(const Design& design, const std::string& refdes)
{
    return *std::ranges::find(design.parts, refdes, &Part::refdes);
}

bool IsShown(const Part& part, const std::string& name)
{
    const auto found = std::ranges::find(part.fields, name, &Field::name);
    return found != part.fields.end() && found->isShown;
}

// The design after `ops`, each accepted.
Design After(std::vector<SchOp> ops)
{
    return PlanAccepted(Transaction(std::move(ops))).designAfter;
}

TEST(SchematicShownFieldsTest, AddSymbolSetsTheMarksItNames)
{
    const Part part = PartOf(After({AddMarked({{"Value", false}, {"Val", true}})}), "R1");
    EXPECT_FALSE(part.isValueShown);
    EXPECT_TRUE(IsShown(part, "Val"));
    EXPECT_FALSE(IsShown(part, "MPN")) << "a user field the marks leave out is hidden";
    EXPECT_TRUE(part.hasShownMarks);
    const std::vector<Field> shown = ShownFieldsOf(part);
    ASSERT_EQ(shown.size(), 2U);
    EXPECT_EQ(shown[0].name, "Reference");
    EXPECT_EQ(shown[0].value, "R1");
    EXPECT_EQ(shown[1].name, "Val");
}

TEST(SchematicShownFieldsTest, NoMarkMeansReferenceAndValueShownAndUserFieldsHidden)
{
    const Part part = PartOf(After({AddMarked({})}), "R1");
    EXPECT_TRUE(part.isValueShown);
    EXPECT_FALSE(IsShown(part, "Val"));
    EXPECT_FALSE(IsShown(part, "MPN"));
    EXPECT_FALSE(part.hasShownMarks) << "a part never marked keeps its library's flags in KiCad";
    const std::vector<Field> shown = ShownFieldsOf(part);
    ASSERT_EQ(shown.size(), 2U);
    EXPECT_EQ(shown[1].name, "Value");
}

// A resistor whose library hides its Value, in KiCad 9's form ((hide yes) right under the property) or the
// older one (in its effects).
std::string HiddenValueResistor(const std::string_view hide)
{
    const std::string pin = R"((pin passive line (at 0 {} {}) (length 1.27) (name "~") (number "{}")))";
    return std::format(
        R"((symbol "Test:R" (property "Reference" "R" (at 0 0 0) (effects (font (size 1.27 1.27)))) )"
        R"((property "Value" "R" (at 0 0 0) {}) (symbol "R_1_1" {} {})))",
        hide, std::vformat(pin, std::make_format_args("3.81", "270", "1")),
        std::vformat(pin, std::make_format_args("-3.81", "90", "2")));
}

// D3 (restored at M8b2-T7's review): a part never marked keeps its library's flags, so a Value its library
// hides is not drawn; the first mark puts the marks' default back (the Value shown unless marked hidden).
TEST(SchematicShownFieldsTest, AValueTheLibraryHidesStaysHiddenUntilAMarkIsGiven)
{
    for (const std::string_view hide :
         {"(hide yes) (effects (font (size 1.27 1.27)))", "(effects (font (size 1.27 1.27)) hide)"}) {
        const Design design = After(
            {Op("r", AddSymbol{"R", "", HiddenValueResistor(hide), "", {{"Value", "10k"}, {"MPN", "X"}}})});
        const Part part = PartOf(design, "R1");
        EXPECT_FALSE(part.isValueShown) << hide;
        EXPECT_FALSE(part.hasShownMarks) << hide;
        const std::vector<Field> shown = ShownFieldsOf(part);
        ASSERT_EQ(shown.size(), 1U) << hide;
        EXPECT_EQ(shown[0].name, "Reference");
        const Design marked =
            PlanAccepted(Transaction({Op("f", SetFields{"R1", {}, {{"MPN", false}}})}), design).designAfter;
        EXPECT_TRUE(PartOf(marked, "R1").isValueShown)
            << "a mark given: the marks decide, from their default";
    }
}

TEST(SchematicShownFieldsTest, SetFieldsKeepsTheMarkOfEveryFieldItDoesNotName)
{
    const Design design = After({AddMarked({{"Value", false}, {"Val", true}})});
    // A new value for Val and MPN, no mark: Val stays shown, MPN hidden, the Value hidden.
    const Part changed =
        PartOf(PlanAccepted(Transaction({Op("f", SetFields{"R1", {{"Val", "4k7"}, {"MPN", "RC1"}}})}), design)
                   .designAfter,
               "R1");
    EXPECT_TRUE(IsShown(changed, "Val"));
    EXPECT_FALSE(IsShown(changed, "MPN"));
    EXPECT_FALSE(changed.isValueShown);
    // A mark alone: the Value shown again, MPN shown; Val keeps its own.
    const Part marked = PartOf(
        PlanAccepted(Transaction({Op("m", SetFields{"R1", {}, {{"Value", true}, {"MPN", true}}})}), design)
            .designAfter,
        "R1");
    EXPECT_TRUE(marked.isValueShown);
    EXPECT_TRUE(IsShown(marked, "MPN"));
    EXPECT_TRUE(IsShown(marked, "Val"));
}

TEST(SchematicShownFieldsTest, AUserFieldRemovedLosesItsMark)
{
    const Design design = After({AddMarked({{"Val", true}})});
    const Design removed =
        PlanAccepted(Transaction({Op("x", SetFields{"R1", {{"Val", ""}}})}), design).designAfter;
    const Design again =
        PlanAccepted(Transaction({Op("y", SetFields{"R1", {{"Val", "1k"}}})}), removed).designAfter;
    EXPECT_FALSE(IsShown(PartOf(again, "R1"), "Val"));
}

TEST(SchematicShownFieldsTest, HidingTheReferenceIsRefused)
{
    const Design design = After({AddMarked({})});
    const SchematicPlan plan =
        Plan(Transaction({Op("f", SetFields{"R1", {}, {{"Reference", false}}})}), design);
    const SchErrorInfo error = ErrorOf(plan.results.at(0));
    EXPECT_EQ(error.code, "REFERENCE_ALWAYS_SHOWN");
    EXPECT_EQ(error.message, "the Reference of R1 can't be hidden: a part is always drawn with it");
    EXPECT_EQ(error.hint, R"(leave "Reference" out of "shown", or mark it true)");
    EXPECT_EQ(RefusalOf(AddMarked({{"Reference", false}})), "REFERENCE_ALWAYS_SHOWN");
    // Marking it shown is what it is already: accepted.
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {}, {{"Reference", true}}}), design), "");
}

TEST(SchematicShownFieldsTest, AMarkOnAFieldThatCantBeShownIsRefused)
{
    const Design design = After({AddMarked({})});
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {}, {{"Color", true}}}), design), "UNKNOWN_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {}, {{"Footprint", true}}}), design), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {}, {{"value", false}}}), design), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {}, {{"Datasheet", true}}}), design), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {}, {{"Description", true}}}), design), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {}, {{"reference", true}}}), design), "BAD_FIELD");
    // A field emptied by the same op is gone before its mark is read.
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {{"Val", ""}}, {{"Val", true}}}), design), "UNKNOWN_FIELD");
    // A field given by the same op can be marked.
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"R1", {{"Color", "red"}}, {{"Color", true}}}), design), "");
}

TEST(SchematicShownFieldsTest, AddSymbolRefusesTheSameMarksAndNamesTheNewPart)
{
    const SchematicPlan hidden = Plan(Transaction({AddMarked({{"Reference", false}})}));
    EXPECT_EQ(ErrorOf(hidden.results.at(0)).message,
              "the new part's Reference can't be hidden: a part is always drawn with it");
    const SchematicPlan unknown = Plan(Transaction({AddMarked({{"Color", true}})}));
    EXPECT_EQ(ErrorOf(unknown.results.at(0)).code, "UNKNOWN_FIELD");
    EXPECT_EQ(ErrorOf(unknown.results.at(0)).message, "the new part has no field Color to show or hide");
    EXPECT_EQ(RefusalOf(AddMarked({{"Datasheet", true}})), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(AddMarked({{"Description", false}})), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(AddMarked({{"reference", true}})), "BAD_FIELD");
}

TEST(SchematicShownFieldsTest, ARefusedMarkChangesNothing)
{
    const Design design = After({AddMarked({})});
    const SchematicPlan plan =
        Plan(Transaction({Op("f", SetFields{"R1", {{"Val", "1M"}}, {{"Reference", false}}})}), design);
    EXPECT_EQ(PartOf(plan.designAfter, "R1"), PartOf(design, "R1"));
}

TEST(SchematicShownFieldsTest, TheAcceptedOpKeepsItsMarks)
{
    const Design design = After({AddMarked({{"Val", true}})});
    const SchematicPlan set =
        PlanAccepted(Transaction({Op("f", SetFields{"R1", {}, {{"Value", false}}})}), design);
    EXPECT_TRUE(set.results.at(0).notes.empty()) << "a mark alone is a change, not \"no field given\"";
    EXPECT_FALSE(PartOf(set.designAfter, "R1").isValueShown);
}

TEST(SchematicShownFieldsTest, TheJsonReadsTheMarksAndAnOldLineHasNone)
{
    const auto read = ReadTransactionJson(
        R"({"ops":[{"op_id":"r","add_symbol":{"refdes_prefix":"R","symbol_lib_id":"Device:R",)"
        R"("fields":{"Val":"1k"},"shown":{"Value":false,"Val":true}}},)"
        R"({"op_id":"f","set_fields":{"symbol":"@r","shown":{"Val":false}}}]})");
    ASSERT_TRUE(std::holds_alternative<SchematicTransaction>(read)) << std::get<std::string>(read);
    const auto& transaction = std::get<SchematicTransaction>(read);
    EXPECT_EQ(std::get<AddSymbol>(transaction.ops[0].kind).shown,
              (std::map<std::string, bool>{{"Val", true}, {"Value", false}}));
    EXPECT_EQ(std::get<SetFields>(transaction.ops[1].kind).shown,
              (std::map<std::string, bool>{{"Val", false}}));
    const auto old = ReadTransactionJson(
        R"({"ops":[{"op_id":"r","add_symbol":{"refdes_prefix":"R","symbol_lib_id":"Device:R","fields":{}}}]})");
    ASSERT_TRUE(std::holds_alternative<SchematicTransaction>(old));
    EXPECT_TRUE(std::get<AddSymbol>(std::get<SchematicTransaction>(old).ops[0].kind).shown.empty());
    const auto bad =
        ReadTransactionJson(R"({"ops":[{"op_id":"f","set_fields":{"symbol":"R1","shown":{"Val":"yes"}}}]})");
    ASSERT_TRUE(std::holds_alternative<std::string>(bad));
    EXPECT_EQ(std::get<std::string>(bad), R"(op 1 (set_fields)'s shown "Val" is not true or false)");
}

// An apply entry of one op, with facts that read.
SchematicJournalEntry Entry(SchOpKind kind)
{
    SchematicJournalEntry entry;
    entry.revision = 1;
    entry.transaction.ops.push_back(SchOp{"x", "", {}, std::move(kind)});
    entry.results.push_back(SchOpResult{"x", SchOpResult::Status::k_Ok, std::nullopt, "", {}, {}});
    entry.after = JournalFacts{ToLayoutText(SchematicLayout{}), 1, {}, 0};
    return entry;
}

TEST(SchematicShownFieldsTest, TheJournalWritesAMarkOnlyWhenTheOpHasOne)
{
    const std::string plain = ToJournalLine(Entry(SetFields{"R1", {{"Val", "1k"}}}));
    EXPECT_EQ(plain.find("shown"), std::string::npos) << "an op with no mark is written as before D3";
    EXPECT_NE(plain.find(R"("set_fields":{"symbol":"R1","fields":{"Val":"1k"}})"), std::string::npos)
        << plain;
    const std::string marked = ToJournalLine(Entry(SetFields{"R1", {}, {{"Value", false}}}));
    EXPECT_NE(marked.find(R"("set_fields":{"symbol":"R1","fields":{},"shown":{"Value":false}})"),
              std::string::npos)
        << marked;
    // Both read back to the same bytes, the marks kept.
    const SchematicJournalHeader header;
    const std::string text = ToJournalLine(header) + "\n" + marked + "\n";
    const auto read = ReadJournalText(text);
    ASSERT_TRUE(std::holds_alternative<SchematicJournal>(read)) << std::get<std::string>(read);
    const auto& journal = std::get<SchematicJournal>(read);
    EXPECT_EQ(ToJournalText(journal), text);
    EXPECT_EQ(std::get<SetFields>(journal.GetEntriesConst().at(0).transaction.ops.at(0).kind).shown,
              (std::map<std::string, bool>{{"Value", false}}));
}

TEST(SchematicShownFieldsTest, TheDigestTakesAMarkButADesignWithNoneKeepsItsDigest)
{
    const Design plain = After({AddMarked({})});
    Design written = plain;
    written.parts[0].fields[0].isShown = false; // the default, written out: the same design
    EXPECT_EQ(Digest(written), Digest(plain));
    Design valueHidden = plain;
    valueHidden.parts[0].isValueShown = false;
    valueHidden.parts[0].hasShownMarks = true;
    Design userShown = plain;
    userShown.parts[0].fields[0].isShown = true;
    userShown.parts[0].hasShownMarks = true;
    Design markedAsDefault = plain; // a mark given that equals the default: it now decides KiCad's flags
    markedAsDefault.parts[0].hasShownMarks = true;
    EXPECT_NE(Digest(markedAsDefault), Digest(plain));
    EXPECT_NE(Digest(valueHidden), Digest(plain));
    EXPECT_NE(Digest(userShown), Digest(plain));
    EXPECT_NE(Digest(userShown), Digest(valueHidden));
}

} // namespace
