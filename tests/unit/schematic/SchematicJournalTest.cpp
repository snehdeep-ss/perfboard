// schematic SchematicJournal (M8b-T7): the journal's JSON lines written and read back byte for byte, every
// way the strict reader refuses a line, the replay plan on chains with undos in them, the step check catching
// a planted difference in each fact, and 200 entries written and read in well under a second.

#include "perfboard/schematic/SchematicJournal.hpp"

#include "perfboard/schematic/SchematicLayout.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types

// Part 1's cells, as plain numbers for made-up layouts.
constexpr std::int32_t k_pageColumns = 31;
constexpr std::int64_t k_cellNm = 12'700'000;

// The layout after revision `revision` of a made-up session, as text: `revision` % 100 parts (R1, R2, ...)
// one cell's origin apart, its power counter one more than the revision.
std::string LayoutText(const std::uint64_t revision)
{
    const auto parts = static_cast<std::int32_t>(revision % 100);
    SchematicLayout layout;
    for (std::int32_t index = 0; index < parts; ++index) {
        layout.parts.push_back(
            PartPlacement{std::format("R{}", index + 1),
                          "",
                          PointNm{(index % k_pageColumns) * k_cellNm, (index / k_pageColumns) * k_cellNm},
                          {}});
    }
    layout.nextPowerNumber = static_cast<std::int32_t>(revision) + 1;
    SortLayout(layout);
    return ToLayoutText(layout);
}

std::string Sha256(const std::uint64_t seed)
{
    return std::format("{:064x}", seed);
}

// The facts after revision `revision` of a made-up session: each revision its own.
JournalFacts Facts(const std::uint64_t revision)
{
    return JournalFacts{LayoutText(revision),
                        0x1000 + revision,
                        {{"demo.kicad_sch", Sha256(revision)}, {"power.kicad_sch", Sha256(revision + 7)}},
                        revision};
}

SchematicJournalHeader Header()
{
    SchematicJournalHeader header;
    header.engineCommit = "0123abcd";
    header.kicadPin = "9.0.4-pin";
    header.seed = 1000;
    return header;
}

// An apply entry with a resistor added, a connect and a source, and what the plan gave.
SchematicJournalEntry Apply(const std::uint64_t revision)
{
    SchematicJournalEntry entry;
    entry.transaction.intent = std::format("step {}: a pull-up \"quoted\"\nwith a newline", revision);
    entry.transaction.branchId = "main";
    entry.transaction.expectRevision = revision - 1;
    entry.transaction.ops.push_back(
        SchOp{"r",
              "the datasheet's pull-up",
              {SchSource{"datasheet", "TPS7A02", "p.12, §2.2.1", "use 10k"}},
              AddSymbol{"R", "Device:R", "", "", {{"Footprint", "Resistor_SMD:R_0402"}, {"Value", "10k"}}}});
    entry.transaction.ops.push_back(
        SchOp{"c", "", {}, Connect{{PinRef{"@r", "1"}, PinRef{"U1", "3"}}, "+3V3"}});
    entry.results.push_back(
        SchOpResult{"r", SchOpResult::Status::k_Ok, std::nullopt, std::format("R{}", revision), {}, {}});
    entry.results.push_back(SchOpResult{
        "c", SchOpResult::Status::k_Ok, std::nullopt, "", {"U1.3 is on +3V3 already: nothing changed"}, {}});
    entry.pwrFlags.push_back(
        PwrFlagNote{"+3V3", PinRef{"J1", "1"}, "#FLG01", "no power_out pin; fed through J1.1"});
    entry.after = Facts(revision);
    return entry;
}

SchematicJournalEntry UndoTo(const SchematicJournal& journal, const std::uint64_t target)
{
    SchematicJournalEntry entry;
    entry.kind = SchematicJournalEntry::Kind::k_UndoTo;
    entry.undoTo = target;
    const JournalFacts* facts = journal.FindFactsPtrConst(target);
    entry.after = facts != nullptr ? *facts : JournalFacts{LayoutText(0), 0, {}, 0};
    return entry;
}

// A journal from a script: a number n is an apply, "u<n>" an undo to n.
SchematicJournal Journal(const std::vector<std::string>& script)
{
    SchematicJournal journal(Header());
    for (const std::string& step : script) {
        const std::uint64_t revision = journal.GetHeadRevision() + 1;
        if (step.starts_with('u')) {
            journal.Append(UndoTo(journal, std::stoull(step.substr(1))));
        } else {
            journal.Append(Apply(revision));
        }
    }
    return journal;
}

SchematicJournal ReadOk(const std::string& text)
{
    auto read = ReadJournalText(text);
    EXPECT_TRUE(std::holds_alternative<SchematicJournal>(read))
        << (std::holds_alternative<std::string>(read) ? std::get<std::string>(read) : "");
    return std::holds_alternative<SchematicJournal>(read) ? std::get<SchematicJournal>(std::move(read))
                                                          : SchematicJournal(Header());
}

std::string ProblemOf(const std::string& text)
{
    const auto read = ReadJournalText(text);
    EXPECT_TRUE(std::holds_alternative<std::string>(read)) << "read, but should be refused:\n" << text;
    return std::holds_alternative<std::string>(read) ? std::get<std::string>(read) : "";
}

// `text` with the first `from` replaced by `to` (the test fails if there is none).
std::string Replaced(std::string text, const std::string_view from, const std::string_view to)
{
    const std::size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << "no " << from;
    if (at != std::string::npos) {
        text.replace(at, from.size(), to);
    }
    return text;
}

TEST(SchematicJournal, WritesAndReadsBackTheSameBytes)
{
    const SchematicJournal journal = Journal({"1", "2", "3", "u1", "5", "u3"});
    const std::string text = ToJournalText(journal);
    const SchematicJournal read = ReadOk(text);
    EXPECT_EQ(read, journal);
    EXPECT_EQ(ToJournalText(read), text);
    EXPECT_EQ(read.GetHeadRevision(), 6U);
    EXPECT_EQ(read.GetEntriesConst()[3].undoTo, 1U);
    // The same journal always gives the same bytes; one line a header and one an entry.
    EXPECT_EQ(ToJournalText(Journal({"1", "2", "3", "u1", "5", "u3"})), text);
    EXPECT_EQ(std::ranges::count(text, '\n'), 7);
}

TEST(SchematicJournal, TheLinesHaveTheirFixedForm)
{
    SchematicJournal journal(Header());
    SchematicJournalEntry apply;
    apply.transaction.ops.push_back(SchOp{"x", "", {}, RemoveSymbol{"R1"}});
    apply.results.push_back(SchOpResult{"x", SchOpResult::Status::k_Ok, std::nullopt, "", {}, {"N1"}});
    apply.after = JournalFacts{LayoutText(0), 0xabc, {}, 1};
    journal.Append(apply);
    journal.Append(UndoTo(journal, 0));
    const std::string layout = LayoutText(0);
    std::string escaped;
    for (const char c : layout) {
        escaped += c == '\n' ? std::string("\\n") : std::string(1, c); // the layout has no quote or backslash
    }
    EXPECT_EQ(
        ToJournalText(journal),
        R"({"format":"perfboard-schematic-journal","version":2,"drawing_method":2,"engine_commit":"0123abcd",)"
        R"("kicad_pin":"9.0.4-pin","start":{"kind":"empty","path":"","files_sha256":{}},"seed":1000})"
        "\n"
        R"({"revision":1,"kind":"apply","transaction":{"intent":"","branch":"","allow_partial":false,)"
        R"("ops":[{"op_id":"x","rationale":"","sources":[],"remove_symbol":{"symbol":"R1"}}]},)"
        R"("results":[{"op_id":"x","status":"ok","reference":"","error":null,"notes":[],)"
        R"("nets_left_short":["N1"]}],"pwr_flags":[],"after":{"design_digest":"0000000000000abc",)"
        R"("push_count":1,"sheets_sha256":{},"layout":")" +
            escaped +
            R"("}})"
            "\n"
            R"({"revision":2,"kind":"undo_to","undo_to":0,"after":{"design_digest":"0000000000000000",)"
            R"("push_count":0,"sheets_sha256":{},"layout":")" +
            escaped + R"("}})" + "\n");
}

TEST(SchematicJournal, EveryOpKindAndAnOpenedStartReadBack)
{
    SchematicJournalHeader header = Header();
    header.start = JournalStart{JournalStart::Kind::k_Opened,
                                "/projects/beacon/beacon.kicad_pro",
                                {{"beacon.kicad_pro", Sha256(1)}, {"beacon.kicad_sch", Sha256(2)}}};
    SchematicJournal journal(header);
    SchematicJournalEntry entry = Apply(1);
    entry.transaction.isPartialAllowed = true;
    entry.transaction.expectRevision.reset();
    std::vector<SchOpKind> kinds{AddSheet{"power", ""},
                                 AddSymbol{"U", "", "(symbol \"x:y\" (pin))", "power", {}},
                                 SetFields{"R1", {{"MPN", "RC0402"}, {"Value", ""}}},
                                 Disconnect{{PinRef{"R1", "2"}}},
                                 NameNet{"N1", "VSENSE"},
                                 MarkNoConnect{PinRef{"U1", "7"}},
                                 RemoveSymbol{"@r"},
                                 AddBlock{"b", "power", "ldo", "(frag)", {{"vout", "3.3"}}, {{"in", "VBUS"}}},
                                 AddSchTestPoint{"VSENSE", "TP"}};
    for (std::size_t index = 0; index < kinds.size(); ++index) {
        entry.transaction.ops.push_back(SchOp{std::format("k{}", index), "", {}, kinds[index]});
        const bool isRejected = index >= 7;
        entry.results.push_back(SchOpResult{
            std::format("k{}", index),
            isRejected ? SchOpResult::Status::k_Rejected : SchOpResult::Status::k_Ok,
            isRejected ? std::optional<SchErrorInfo>(SchErrorInfo{"UNSUPPORTED_OP", "not in M8b-1", "B502"})
                       : std::nullopt,
            "",
            {},
            {}});
    }
    journal.Append(entry);
    const std::string text = ToJournalText(journal);
    const SchematicJournal read = ReadOk(text);
    EXPECT_EQ(read, journal);
    EXPECT_EQ(ToJournalText(read), text);
}

TEST(SchematicJournal, TheReaderRefusesEachBrokenLineByItsNumber)
{
    const std::string good = ToJournalText(Journal({"1", "2", "u1"}));
    struct Case
    {
        std::string_view name;
        std::string text;
        std::string_view expected;
    };
    const std::vector<Case> cases{
        {"empty", "", "line 1: the journal is empty"},
        {"cut short", good.substr(0, good.size() - 1), "does not end with a newline"},
        {"blank line", Replaced(good, "\n{\"revision\":2", "\n\n{\"revision\":2"), "line 3: a blank line"},
        {"not JSON", Replaced(good, "{\"revision\":2", "{revision\":2"), "line 3: not JSON"},
        {"unknown header key", Replaced(good, R"("seed":1000)", R"("seed":1000,"clock":5)"),
         R"(line 1: the header has an unknown key "clock")"},
        {"missing header key", Replaced(good, ",\"seed\":1000", ""), R"(line 1: the header has no "seed")"},
        {"not a journal", Replaced(good, "perfboard-schematic-journal", "perfboard-journal"),
         "line 1: the header's \"format\" is not"},
        {"other version", Replaced(good, "\"version\":2", "\"version\":3"),
         "line 1: the journal's format version is 3; this engine reads version 2"},
        {"no drawing method", Replaced(good, R"("drawing_method":2,)", ""),
         R"(line 1: the header has no "drawing_method")"},
        {"bad start", Replaced(good, R"("kind":"empty")", R"("kind":"cloned")"),
         R"(line 1: the header's start kind is "cloned")"},
        {"empty start with a path", Replaced(good, R"("path":"")", R"("path":"/x")"),
         "line 1: the header's start is empty but names a path"},
        {"wrong type", Replaced(good, R"("revision":2)", R"("revision":"2")"),
         R"(line 3: the entry's "revision" is not a whole number)"},
        {"out of order", Replaced(good, "\"revision\":2", "\"revision\":3"),
         "line 3: the entry has revision 3; revision 2 expected"},
        {"undo at itself", Replaced(good, "\"undo_to\":1", "\"undo_to\":3"),
         "line 4: revision 3 undoes to 3: an undo_to must name a revision below its own"},
        {"undo above itself", Replaced(good, "\"undo_to\":1", "\"undo_to\":9"),
         "line 4: revision 3 undoes to 9"},
        {"undo with other facts", Replaced(good, "\"undo_to\":1", "\"undo_to\":2"),
         "line 4: revision 3 undoes to 2, but its facts are not revision 2's (the design digest differs"},
        {"unknown kind", Replaced(good, R"("kind":"undo_to")", R"("kind":"redo")"),
         R"(line 4: the entry's kind is "redo")"},
        {"missing entry key",
         Replaced(good,
                  ",\"pwr_flags\":[{\"net\":\"+3V3\",\"pin\":{\"ref\":\"J1\",\"pin\":\"1\"},"
                  "\"reference\":\"#FLG01\",\"why\":\"no power_out pin; fed through J1.1\"}]",
                  ""),
         R"(line 2: the apply entry has no "pwr_flags")"},
        {"undo with a transaction", Replaced(good, R"("undo_to":1,)", R"("undo_to":1,"transaction":{},)"),
         R"(line 4: the undo_to entry has an unknown key "transaction")"},
        {"bad transaction", Replaced(good, R"("allow_partial":false)", R"("allow_partial":false,"dry":true)"),
         R"(line 2: the entry's transaction does not read: the transaction has an unknown key "dry")"},
        {"a result with a wrong key", Replaced(good, R"(,{"op_id":"c","status")", R"(,{"op_x":"c","status")"),
         R"(line 2: result 2 has an unknown key "op_x")"},
        {"rejected without error", Replaced(good, R"("status":"ok")", R"("status":"rejected")"),
         R"(line 2: result 1: a "rejected" op has an error and no other has one)"},
        {"bad status", Replaced(good, R"("status":"ok")", R"("status":"fine")"),
         R"(line 2: result 1's status is "fine")"},
        {"bad digest", Replaced(good, R"("design_digest":"0000000000001001")", R"("design_digest":"1001")"),
         "line 2: the entry's after: \"design_digest\" is not 16 lowercase hex digits"},
        {"bad sha256", Replaced(good, Sha256(1), "ABC"),
         R"(line 2: the entry's after's "sheets_sha256": the sha256 of "demo.kicad_sch" is not 64 lowercase hex)"},
        {"bad layout", Replaced(good, "perfboard-schematic-layout 2", "perfboard-schematic-layout 9"),
         "line 2: the entry's layout does not read: line 1:"},
        {"keys out of order",
         Replaced(good, R"("engine_commit":"0123abcd","kicad_pin":"9.0.4-pin")",
                  R"("kicad_pin":"9.0.4-pin","engine_commit":"0123abcd")"),
         "line 1: not in the journal's own form"},
        {"spacing", Replaced(good, "\"seed\":1000", "\"seed\": 1000"),
         "line 1: not in the journal's own form"},
    };
    for (const Case& one : cases) {
        const std::string problem = ProblemOf(one.text);
        EXPECT_NE(problem.find(one.expected), std::string::npos)
            << one.name << ": got \"" << problem << "\", expected it to hold \"" << one.expected << "\"";
    }
}

// M8b2-T7 (T2.11 T7 rule 7): a part 1 journal (form version 1, no drawing method) and a version 2 journal of
// another drawing method are refused as OLD_DRAWING_METHOD by the header's "format" and "version", read
// before its other keys: never as a line error about a key. The fault T7's tests must catch: a version 1
// journal that fails as a line error.
TEST(SchematicJournal, AJournalOfAnotherDrawingMethodIsRefusedByItsVersionFirst)
{
    const std::string good = ToJournalText(Journal({"1", "2"}));
    const std::string partOne = Replaced(good, R"("version":2,"drawing_method":2,)", R"("version":1,)");
    const std::string otherMethod = Replaced(good, R"("drawing_method":2)", R"("drawing_method":3)");
    // A part 1 header with a key part 2 does not know, and one missing: still refused by its version.
    const std::string partOneOddKeys =
        Replaced(Replaced(partOne, R"(,"seed":1000)", ""), R"("start")", R"("origin")");
    for (const std::string& text : {partOne, otherMethod, partOneOddKeys}) {
        const JournalRead read = ReadJournalText(text);
        const auto* refusal = std::get_if<SchErrorInfo>(&read);
        ASSERT_NE(refusal, nullptr) << (std::holds_alternative<std::string>(read)
                                            ? std::get<std::string>(read)
                                            : std::string("read"))
                                    << "\n"
                                    << text;
        EXPECT_EQ(refusal->code, sch_error_code::k_oldDrawingMethod);
        EXPECT_TRUE(refusal->message.starts_with("line 1: ")) << refusal->message;
        EXPECT_EQ(refusal->hint, k_oldDrawingMethodHint);
    }
    // Not a schematic journal at all is still a line error, even with version 1.
    EXPECT_NE(ProblemOf(Replaced(partOne, "perfboard-schematic-journal", "perfboard-journal"))
                  .find("line 1: the header's \"format\" is not"),
              std::string::npos);
}

TEST(SchematicJournal, TheReplayPlanFollowsUndoChains)
{
    using Plan = std::vector<std::uint64_t>;
    const SchematicJournal straight = Journal({"1", "2", "3", "4"});
    EXPECT_EQ(MakeReplayPlan(straight, 4), (Plan{1, 2, 3, 4}));
    EXPECT_EQ(MakeReplayPlan(straight, 2), (Plan{1, 2}));
    EXPECT_EQ(MakeReplayPlan(straight, 0), Plan{});

    // Undo to 3, two more applies, then undo to 5 (which itself was the undo to 3).
    const SchematicJournal chain = Journal({"1", "2", "3", "4", "u3", "6", "7", "u5"});
    EXPECT_EQ(MakeReplayPlan(chain, 8), (Plan{1, 2, 3}));
    EXPECT_EQ(MakeReplayPlan(chain, 7), (Plan{1, 2, 3, 6, 7}));
    EXPECT_EQ(MakeReplayPlan(chain, 6), (Plan{1, 2, 3, 6}));
    EXPECT_EQ(MakeReplayPlan(chain, 5), (Plan{1, 2, 3}));
    EXPECT_EQ(MakeReplayPlan(chain, 4), (Plan{1, 2, 3, 4}));

    // Undo to 3, two more applies, then undo to 6: the apply after the undo stays.
    const SchematicJournal later = Journal({"1", "2", "3", "4", "u3", "6", "7", "u6", "9"});
    EXPECT_EQ(MakeReplayPlan(later, 8), (Plan{1, 2, 3, 6}));
    EXPECT_EQ(MakeReplayPlan(later, 9), (Plan{1, 2, 3, 6, 9}));

    // Back to the start, then on.
    const SchematicJournal fromStart = Journal({"1", "2", "u0", "4", "u0", "6"});
    EXPECT_EQ(MakeReplayPlan(fromStart, 3), Plan{});
    EXPECT_EQ(MakeReplayPlan(fromStart, 4), Plan{4});
    EXPECT_EQ(MakeReplayPlan(fromStart, 6), Plan{6});

    // A redo is an undo to a later revision: undo to 1, then back to 3.
    const SchematicJournal redo = Journal({"1", "2", "3", "u1", "u3", "6"});
    EXPECT_EQ(MakeReplayPlan(redo, 4), Plan{1});
    EXPECT_EQ(MakeReplayPlan(redo, 5), (Plan{1, 2, 3}));
    EXPECT_EQ(MakeReplayPlan(redo, 6), (Plan{1, 2, 3, 6}));

    // An undo to an undo to an undo.
    const SchematicJournal deep = Journal({"1", "2", "u1", "u3", "u4", "6"});
    EXPECT_EQ(MakeReplayPlan(deep, 5), Plan{1});
    EXPECT_EQ(MakeReplayPlan(deep, 6), (Plan{1, 6}));
}

TEST(SchematicJournal, TheStepCheckFindsEachPlantedDifference)
{
    const JournalFacts journal = Facts(42);
    EXPECT_EQ(CheckReplayStep(7, journal, journal, SheetCheck::k_Compare), std::nullopt);

    const auto messageOf = [&](const JournalFacts& replayed, const SheetCheck sheets) {
        const std::optional<SchErrorInfo> error = CheckReplayStep(7, journal, replayed, sheets);
        EXPECT_TRUE(error.has_value());
        if (!error) {
            return std::string();
        }
        EXPECT_EQ(error->code, "REPLAY_DIFFERS");
        EXPECT_FALSE(error->hint.empty());
        return error->message;
    };

    JournalFacts digest = journal;
    digest.designDigest += 1;
    EXPECT_EQ(
        messageOf(digest, SheetCheck::k_Skip),
        "revision 7: the design digest differs: 000000000000102a in the journal, 000000000000102b after the "
        "replay");

    // Part R20's line moved one cell along x (layout text version 2 keeps its origin).
    JournalFacts layout = journal;
    layout.layoutText =
        Replaced(layout.layoutText, R"(part "R20" "" 241300000 0 0 0)", R"(part "R20" "" 254000000 0 0 0)");
    const std::string layoutMessage = messageOf(layout, SheetCheck::k_Skip);
    EXPECT_TRUE(layoutMessage.starts_with("revision 7: the layout differs at line ")) << layoutMessage;
    EXPECT_NE(layoutMessage.find("the journal has `part \"R20\" \"\" 241300000 0 0 0`, the replay "
                                 "`part \"R20\" \"\" 254000000 0 0 0`"),
              std::string::npos)
        << layoutMessage;

    JournalFacts shorter = journal;
    shorter.layoutText =
        shorter.layoutText.substr(0, shorter.layoutText.rfind('\n', shorter.layoutText.size() - 2) + 1);
    EXPECT_NE(messageOf(shorter, SheetCheck::k_Skip).find("the replay no such line"), std::string::npos);

    JournalFacts newline = journal;
    newline.layoutText.pop_back();
    EXPECT_EQ(messageOf(newline, SheetCheck::k_Skip), "revision 7: the layout differs in its last newline");

    JournalFacts pushes = journal;
    pushes.pushCount = 41;
    EXPECT_EQ(messageOf(pushes, SheetCheck::k_Skip),
              "revision 7: the push count differs: 42 in the journal, 41 after the replay");

    JournalFacts sheet = journal;
    sheet.sheetsSha256["power.kicad_sch"] = Sha256(0);
    EXPECT_EQ(CheckReplayStep(7, journal, sheet, SheetCheck::k_Skip), std::nullopt); // only at the end
    EXPECT_EQ(
        messageOf(sheet, SheetCheck::k_Compare),
        std::format("revision 7: the saved sheet `power.kicad_sch` differs: its sha256 is {} in the journal, "
                    "{} after the replay",
                    Sha256(49), Sha256(0)));

    JournalFacts missing = journal;
    missing.sheetsSha256.erase("demo.kicad_sch");
    EXPECT_EQ(messageOf(missing, SheetCheck::k_Compare),
              "revision 7: the sheet `demo.kicad_sch` is in the journal but the replay saved no such file");

    JournalFacts extra = journal;
    extra.sheetsSha256["extra.kicad_sch"] = Sha256(3);
    EXPECT_EQ(messageOf(extra, SheetCheck::k_Compare),
              "revision 7: the replay saved the sheet `extra.kicad_sch`, which the journal does not have");

    // The first difference wins: the digest before the layout.
    JournalFacts both = layout;
    both.designDigest += 1;
    EXPECT_NE(messageOf(both, SheetCheck::k_Skip).find("design digest"), std::string::npos);
}

TEST(SchematicJournal, TwoHundredEntriesAreWrittenAndReadInWellUnderASecond)
{
    std::vector<std::string> script;
    for (std::uint64_t revision = 1; revision <= 200; ++revision) {
        script.push_back(revision % 10 == 0 ? std::format("u{}", revision - 3) : "a");
    }
    const SchematicJournal journal = Journal(script);
    const auto start = std::chrono::steady_clock::now();
    const std::string text = ToJournalText(journal);
    const SchematicJournal read = ReadOk(text);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_EQ(read, journal);
    EXPECT_EQ(MakeReplayPlan(read, 200).size(), 140U);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    std::cout << std::format("200 entries, {} bytes: written and read in {} ms\n", text.size(), ms);
    EXPECT_LT(ms, 1000);
}

} // namespace
