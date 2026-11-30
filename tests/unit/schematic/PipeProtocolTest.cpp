// The schematic worker's pipe lines (M8b-T8): requests read strictly, answers in one fixed form.

#include "perfboard/schematic/PipeProtocol.hpp"

#include "perfboard/core/Base64.hpp"

#include <gtest/gtest.h>
#include <string>
#include <variant>

namespace perfboard::schematic {
namespace {

PipeRequest Read(const std::string& line)
{
    auto read = ReadPipeRequest(line);
    if (auto* refusal = std::get_if<PipeRefusal>(&read)) {
        ADD_FAILURE() << line << ": " << refusal->error.message;
        return {};
    }
    return std::get<PipeRequest>(std::move(read));
}

PipeRefusal Refused(const std::string& line)
{
    auto read = ReadPipeRequest(line);
    if (!std::holds_alternative<PipeRefusal>(read)) {
        ADD_FAILURE() << line << " was read";
        return {};
    }
    return std::get<PipeRefusal>(std::move(read));
}

TEST(PipeProtocolTest, ReadsEveryMethodWithItsParams)
{
    const PipeRequest open = Read(R"({"id":1,"method":"open","params":{"new":true}})");
    EXPECT_EQ(open.id, 1U);
    EXPECT_TRUE(std::get<OpenParams>(open.params).isNew);
    EXPECT_EQ(
        std::get<OpenParams>(Read(R"({"id":2,"method":"open","params":{"project":"/p/x.kicad_pro"}})").params)
            .projectPath,
        "/p/x.kicad_pro");
    const PipeRequest apply = Read(
        R"({"id":3,"method":"apply","params":{"transaction":{"intent":"i","ops":[{"op_id":"a","name_net":{"old_name":"A","new_name":"B"}}]}}})");
    EXPECT_EQ(std::get<ApplyParams>(apply.params).transaction.intent, "i");
    EXPECT_EQ(
        std::get<UndoParams>(Read(R"({"id":4,"method":"undo_to","params":{"revision":2}})").params).revision,
        2U);
    // M8b2-T8: layout's params are the run file's layout request's body (no params: every page).
    EXPECT_EQ(
        std::get<LayoutParams>(Read(R"({"id":9,"method":"layout","params":{"sheets":["/"]}})").params).sheets,
        std::vector<std::string>{"/"});
    EXPECT_TRUE(std::get<LayoutParams>(Read(R"({"id":9,"method":"layout"})").params).sheets.empty());
    EXPECT_EQ(Refused(R"({"id":9,"method":"layout","params":{"sheets":"/"}})").error.message,
              R"(layout's params: the layout request's "sheets" is not a list of sheet names)");
    const PipeRequest sheet = Read(R"({"id":5,"method":"sheet","params":{"sheet":"power","max_items":7}})");
    EXPECT_EQ(std::get<SheetParams>(sheet.params).sheet, "power");
    EXPECT_EQ(std::get<SheetParams>(sheet.params).maxItems, 7U);
    const PipeRequest render = Read(R"({"id":6,"method":"render","params":{"format":"svg","width_px":800}})");
    EXPECT_TRUE(std::get<RenderParams>(render.params).isSvg);
    EXPECT_EQ(std::get<RenderParams>(render.params).widthPx, 800);
    for (const char* method : {"erc", "journal", "quit"}) {
        const PipeRequest none = Read(std::string(R"({"id":9,"method":")") + method + R"("})");
        EXPECT_TRUE(std::holds_alternative<NoParams>(none.params)) << method;
    }
}

// M8b3-T6: save_copy takes no params (the newest format only), or a release and the accepted loss.
TEST(PipeProtocolTest, ReadsSaveCopysTargetAndLoss)
{
    const auto newest = std::get<SaveCopyParams>(Read(R"({"id":1,"method":"save_copy"})").params);
    EXPECT_TRUE(newest.kicadTarget.empty());
    EXPECT_FALSE(newest.shouldAcceptLoss);
    const auto older = std::get<SaveCopyParams>(
        Read(R"({"id":1,"method":"save_copy","params":{"kicad_target":"10.0","accept_loss":true}})").params);
    EXPECT_EQ(older.kicadTarget, "10.0");
    EXPECT_TRUE(older.shouldAcceptLoss);
    EXPECT_EQ(Refused(R"({"id":1,"method":"save_copy","params":{"accept_loss":true}})").error.message,
              R"(save_copy's "accept_loss" needs a "kicad_target")");
    EXPECT_EQ(Refused(R"({"id":1,"method":"save_copy","params":{"accept_loss":1,"kicad_target":"9.0"}})")
                  .error.code,
              pipe_error_code::k_badRequest);
    EXPECT_EQ(Refused(R"({"id":1,"method":"save_copy","params":{"target":"9.0"}})").error.code,
              pipe_error_code::k_badRequest);
}

TEST(PipeProtocolTest, SavedFilesCarryTheCopyForAnOlderKicad)
{
    SchDowngrade downgrade;
    downgrade.target = "KiCad 10.0";
    downgrade.fileVersion = 20260306;
    downgrade.outcome = SchDowngradeOutcome::k_RefusedLoss;
    downgrade.changes.push_back({SchDowngradeKind::k_LeaveOut, "Net chains", "removed", 2});
    downgrade.reason = "r";
    EXPECT_EQ(ToSavedFilesJson({{"a.kicad_sch", "ab"}}, {}, downgrade),
              R"({"files":{"a.kicad_sch":"YWI="},"notes":[],"downgrade":{"target":"KiCad 10.0",)"
              R"("file_version":20260306,"outcome":"refused_loss","files":{},"changes":[{"kind":"leave_out",)"
              R"("feature":"Net chains","detail":"removed","count":2}],"reason":"r"}})");
    downgrade.outcome = SchDowngradeOutcome::k_Written;
    downgrade.files = {{"sub/b.kicad_sch", "ab"}};
    downgrade.changes.clear();
    downgrade.reason.clear();
    EXPECT_NE(ToSavedFilesJson({}, {}, downgrade)
                  .find(R"("outcome":"written","files":{"sub/b.kicad_sch":"YWI="},"changes":[])"),
              std::string::npos);
}

TEST(PipeProtocolTest, RefusesWhatIsNoRequestKeepingTheIdWhenItHasOne)
{
    EXPECT_EQ(Refused("not json").error.code, pipe_error_code::k_badRequest);
    EXPECT_FALSE(Refused("not json").id.has_value());
    EXPECT_EQ(Refused(R"({"method":"erc"})").error.code, pipe_error_code::k_badRequest);
    const PipeRefusal unknown = Refused(R"({"id":4,"method":"draw"})");
    EXPECT_EQ(unknown.error.code, pipe_error_code::k_unknownMethod);
    EXPECT_EQ(unknown.id, 4U);
    EXPECT_EQ(unknown.method, "draw");
    EXPECT_EQ(Refused(R"({"id":4,"method":"erc","params":{"x":1}})").error.code,
              pipe_error_code::k_badRequest);
    EXPECT_EQ(Refused(R"({"id":4,"method":"erc","extra":1})").error.code, pipe_error_code::k_badRequest);
    EXPECT_EQ(Refused(R"({"id":4,"method":"open","params":{}})").error.code, pipe_error_code::k_badRequest);
    EXPECT_EQ(Refused(R"({"id":4,"method":"open","params":{"new":true,"project":"x"}})").error.code,
              pipe_error_code::k_badRequest);
    EXPECT_EQ(Refused(R"({"id":4,"method":"undo_to","params":{"revision":-1}})").error.code,
              pipe_error_code::k_badRequest);
    EXPECT_EQ(Refused(R"({"id":4,"method":"sheet","params":{"sheet":"/"}})").error.code,
              pipe_error_code::k_badRequest); // max_items: the engine always sends its cap
    EXPECT_EQ(Refused(R"({"id":4,"method":"render","params":{"format":"gif"}})").error.code,
              pipe_error_code::k_badRequest);
    const PipeRefusal badOps = Refused(R"({"id":4,"method":"apply","params":{"transaction":{"ops":3}}})");
    EXPECT_NE(badOps.error.message.find("ops"), std::string::npos) << badOps.error.message;
    EXPECT_FALSE(badOps.error.hint.empty());
    const std::string tooLong =
        R"({"id":1,"method":"erc","params":{},"x":")" + std::string(k_maxPipeRequestBytes, 'x') + R"("})";
    EXPECT_EQ(Refused(tooLong).error.code, pipe_error_code::k_requestTooBig);
}

TEST(PipeProtocolTest, AnswersAreOneLineInAFixedForm)
{
    EXPECT_EQ(ToPipeResult(3, "erc", R"({"errors":0})"),
              R"({"id":3,"method":"erc","ok":true,"result":{"errors":0}})");
    EXPECT_EQ(
        ToPipeError(std::nullopt, "", SchErrorInfo{"BAD_REQUEST", "m", "h"}),
        R"({"id":null,"method":"","ok":false,"error":{"code":"BAD_REQUEST","message":"m","hint":"h"}})");
    EXPECT_EQ(ToOpenResultJson(0, true, "/p/x.kicad_sch"),
              R"({"revision":0,"read_only":true,"root_sheet":"/p/x.kicad_sch"})");
    RenderedSheet picture;
    picture.sheetPath = "/";
    picture.bytes = "\x89PNG";
    picture.widthPx = 10;
    const std::string rendered = ToRenderResultJson(picture);
    EXPECT_NE(rendered.find(R"("format":"png")"), std::string::npos);
    EXPECT_NE(rendered.find(R"("bytes_base64":"iVBORw==")"), std::string::npos);
    EXPECT_EQ(ToSavedFilesJson({{"a.kicad_sch", "ab"}}, {"n"}),
              R"({"files":{"a.kicad_sch":"YWI="},"notes":["n"]})");
    EXPECT_EQ(ToJournalResultJson("l1\nl2\n", 1), R"({"text":"l1\nl2\n","entries":1})");
}

} // namespace
} // namespace perfboard::schematic
