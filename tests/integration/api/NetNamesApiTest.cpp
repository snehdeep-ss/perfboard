// End-to-end test of net names that read the same once unescaped (B848), over gRPC. On a copy of the
// multichannel demo board with four nets renamed: "X{slash}Y" and "X/Y" (one reads as the other's exact
// name), "P{slash}{colon}Q" and "P/{colon}Q" (both read "P/:Q", neither is named so). The open names all four
// in OpenFacts.read_alike_nets; "P/:Q" is refused with AMBIGUOUS_NET (INVALID_ARGUMENT) at every door that
// takes a net by name: Query `net`, Query `items`, Render `highlight_nets`, Analyze `items` and `currents`;
// each exact KiCad name works at each door.

#include "EngineProcess.hpp"
#include "perfboard/api/GrpcErrors.hpp"

#include <algorithm>
#include <cstdlib> // mkdtemp
#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::ErrorInfoOf;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;

constexpr std::string_view k_boardName = "multichannel_mixer-unrouted.kicad_pcb";
constexpr std::string_view k_ambiguous = "P/:Q"; // how both P nets read; no net has this name

// A fresh folder for the board copy, removed with the object.
class TempFolder
{
public:
    TempFolder()
    {
        std::string folder =
            (std::filesystem::temp_directory_path() / "perfboard-e2e-net-names-XXXXXX").string();
        if (mkdtemp(folder.data()) == nullptr) {
            throw std::runtime_error("no temporary folder");
        }
        m_path = folder;
    }
    ~TempFolder()
    {
        std::error_code ignored;
        std::filesystem::remove_all(m_path, ignored);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
    TempFolder(TempFolder&&) = delete;
    TempFolder& operator=(TempFolder&&) = delete;

    [[nodiscard]] const std::filesystem::path& GetPathConst() const noexcept { return m_path; }

private:
    std::filesystem::path m_path;
};

// A net's new name for the test: the old one, quoted as the board file writes it, and the new one.
struct Rename
{
    std::string from;
    std::string to;
};

// The demo board written into `folder` with four nets renamed (every quoted mention of each). Returns the
// copy's path.
std::filesystem::path CopyWithReadAlikeNets(const std::filesystem::path& folder)
{
    const std::ifstream in(RepoRoot() / "third_party/kicad/demos/multichannel" / k_boardName);
    std::stringstream text;
    text << in.rdbuf();
    std::string board = text.str();
    const std::vector<Rename> renames = {{.from = "Net-(C4-Pad2)", .to = "X{slash}Y"},
                                         {.from = "Net-(C5-Pad1)", .to = "X/Y"},
                                         {.from = "Net-(C5-Pad2)", .to = "P{slash}{colon}Q"},
                                         {.from = "Net-(C7-Pad1)", .to = "P/{colon}Q"}};
    for (const Rename& rename : renames) {
        const std::string from = "\"" + rename.from + "\"";
        const std::string to = "\"" + rename.to + "\"";
        std::size_t at = board.find(from);
        if (at == std::string::npos) {
            throw std::runtime_error("the demo board has no net " + rename.from);
        }
        for (; at != std::string::npos; at = board.find(from, at + to.size())) {
            board.replace(at, from.size(), to);
        }
    }
    const std::filesystem::path copy = folder / k_boardName;
    std::ofstream(copy) << board;
    return copy;
}

// A call's status code and the ErrorInfo code the server sent with it.
struct Outcome
{
    grpc::StatusCode status = grpc::StatusCode::OK;
    std::string code;
    std::string message;
};

Outcome Call(const std::function<grpc::Status(grpc::ClientContext&)>& call)
{
    grpc::ClientContext context;
    const grpc::Status status = call(context);
    const std::optional<pb::ErrorInfo> error = ErrorInfoOf(context);
    return {.status = status.error_code(),
            .code = error ? error->code() : std::string(),
            .message = error ? error->message() : std::string()};
}

// Every door that takes a net by name, on one open session.
class Doors
{
public:
    Doors(pb::EngineService::Stub& stub, const std::string& sessionId) : m_stub(&stub)
    {
        m_branch.set_session_id(sessionId);
    }

    [[nodiscard]] Outcome QueryNet(const std::string& net) const
    {
        pb::QueryRequest request;
        *request.mutable_branch() = m_branch;
        request.set_net(net);
        pb::QueryResponse response;
        return Call(
            [&](grpc::ClientContext& context) { return m_stub->Query(&context, request, &response); });
    }

    [[nodiscard]] Outcome QueryItems(const std::string& net) const
    {
        pb::QueryRequest request;
        *request.mutable_branch() = m_branch;
        request.mutable_items()->add_items()->set_net(net);
        pb::QueryResponse response;
        return Call(
            [&](grpc::ClientContext& context) { return m_stub->Query(&context, request, &response); });
    }

    [[nodiscard]] Outcome Highlight(const std::string& net) const
    {
        pb::RenderRequest request;
        *request.mutable_branch() = m_branch;
        request.add_highlight_nets(net);
        request.set_width_px(200);
        pb::RenderResponse response;
        return Call(
            [&](grpc::ClientContext& context) { return m_stub->Render(&context, request, &response); });
    }

    [[nodiscard]] Outcome AnalyzeItems(const std::string& net) const
    {
        pb::AnalyzeRequest request = AnalyzeRequest();
        request.mutable_items()->add_items()->set_net(net);
        return Analyze(request);
    }

    [[nodiscard]] Outcome AnalyzeCurrents(const std::string& net) const
    {
        pb::AnalyzeRequest request = AnalyzeRequest();
        pb::NetCurrent& current = *request.add_currents();
        current.set_net(net);
        for (pb::CitedNumber* number : {current.mutable_current_ma(), current.mutable_temperature_rise_c()}) {
            number->set_value(10.0);
            number->mutable_source()->set_kind("assumption");
            number->mutable_source()->set_title("test");
            number->mutable_source()->set_locator("NetNamesApiTest");
        }
        return Analyze(request);
    }

private:
    [[nodiscard]] pb::AnalyzeRequest AnalyzeRequest() const
    {
        pb::AnalyzeRequest request;
        *request.mutable_branch() = m_branch;
        request.add_kinds(pb::ANALYSIS_KIND_TOO_THIN);
        return request;
    }

    [[nodiscard]] Outcome Analyze(const pb::AnalyzeRequest& request) const
    {
        pb::AnalyzeResponse response;
        return Call(
            [&](grpc::ClientContext& context) { return m_stub->Analyze(&context, request, &response); });
    }

    pb::EngineService::Stub* m_stub;
    pb::BranchRef m_branch;
};

TEST(NetNamesApiTest, NetsThatReadAlikeAreNamedAtOpenAndTheSharedReadingIsRefusedAtEveryDoor)
{
    const TempFolder folder;
    const std::filesystem::path board = CopyWithReadAlikeNets(folder.GetPathConst());
    EngineProcess engine(board.parent_path());

    pb::OpenSessionRequest open;
    open.set_kicad_project_path(board.string());
    pb::OpenSessionResponse opened;
    const Outcome openOutcome = Call(
        [&](grpc::ClientContext& context) { return engine.Stub().OpenSession(&context, open, &opened); });
    ASSERT_EQ(openOutcome.status, grpc::StatusCode::OK) << openOutcome.code << " " << openOutcome.message;

    std::vector<std::string> readAlike(opened.session_info().open_facts().read_alike_nets().begin(),
                                       opened.session_info().open_facts().read_alike_nets().end());
    std::ranges::sort(readAlike);
    EXPECT_EQ(readAlike, (std::vector<std::string>{"P/{colon}Q", "P{slash}{colon}Q", "X/Y", "X{slash}Y"}));

    const Doors doors(engine.Stub(), opened.session_info().session_id());
    const std::vector<std::pair<std::string_view, std::function<Outcome(const std::string&)>>> everyDoor = {
        {"Query net", [&doors](const std::string& net) { return doors.QueryNet(net); }},
        {"Query items", [&doors](const std::string& net) { return doors.QueryItems(net); }},
        {"Render highlight_nets", [&doors](const std::string& net) { return doors.Highlight(net); }},
        {"Analyze items", [&doors](const std::string& net) { return doors.AnalyzeItems(net); }},
        {"Analyze currents", [&doors](const std::string& net) { return doors.AnalyzeCurrents(net); }},
    };
    for (const auto& [door, call] : everyDoor) {
        const Outcome refused = call(std::string(k_ambiguous));
        EXPECT_EQ(refused.status, grpc::StatusCode::INVALID_ARGUMENT) << door;
        EXPECT_EQ(refused.code, "AMBIGUOUS_NET") << door;
        EXPECT_NE(refused.message.find("two nets read the same"), std::string::npos)
            << door << refused.message;
        EXPECT_NE(refused.message.find("P{slash}{colon}Q"), std::string::npos) << door << refused.message;
        EXPECT_NE(refused.message.find("P/{colon}Q"), std::string::npos) << door << refused.message;
        for (const std::string_view exact : {"P{slash}{colon}Q", "P/{colon}Q", "X{slash}Y", "X/Y"}) {
            const Outcome taken = call(std::string(exact));
            EXPECT_EQ(taken.status, grpc::StatusCode::OK) << door << " " << exact << ": " << taken.code;
        }
    }
}

} // namespace
