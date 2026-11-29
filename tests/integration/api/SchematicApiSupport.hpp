// What the schematic's gRPC tests share (M8b-T8's SchematicApiTest, M8b2-T8's SchematicLayoutApiTest): a
// transaction line of the worker's own form as the proto's, the beacon-like design's lines, a call's status
// and ErrorInfo, and a fixture with one engine a suite and its session calls. Split from SchematicApiTest.cpp
// by meaning (BACKLOG B899, M8b2-T8). No KiCad.

#pragma once

#include "EngineProcess.hpp"
#include "perfboard/api/GrpcErrors.hpp"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace perfboard::e2e::schematic_api {

namespace pb = perfboard::engine::v2;
using Json = nlohmann::json;

inline std::filesystem::path Demos()
{
    return RepoRoot() / "third_party/kicad/demos";
}

// A member of a JSON object, or an empty one when it has none.
inline const Json& ListOf(const Json& object, const char* key)
{
    static const Json none = Json::object();
    const auto found = object.find(key);
    return found == object.end() ? none : *found;
}

// A transaction line of the worker's own form (schematic/TransactionJson.hpp) as the proto's: what a client
// sends.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the line, then the session it goes to
inline pb::SchematicTransaction ToProto(const std::string& line, const std::string& sessionId)
{
    const Json in = Json::parse(line);
    pb::SchematicTransaction out;
    out.mutable_branch()->set_session_id(sessionId);
    out.set_intent(in.value("intent", ""));
    const auto pins = [](const Json& list, google::protobuf::RepeatedPtrField<pb::PinRef>& to) {
        for (const Json& pin : list) {
            pb::PinRef* added = to.Add();
            added->set_refdes(pin.at("ref").get<std::string>());
            added->set_pin(pin.at("pin").get<std::string>());
        }
    };
    for (const Json& op : in.at("ops")) {
        pb::SchOp* added = out.add_ops();
        added->set_op_id(op.at("op_id").get<std::string>());
        added->set_rationale(op.value("rationale", ""));
        for (const Json& source : ListOf(op, "sources")) {
            pb::Source* to = added->add_sources();
            to->set_kind(source.value("kind", ""));
            to->set_title(source.value("title", ""));
            to->set_locator(source.value("locator", ""));
            to->set_quote(source.value("quote", ""));
        }
        if (op.contains("add_sheet")) {
            added->mutable_add_sheet()->set_name(op["add_sheet"].value("name", ""));
            added->mutable_add_sheet()->set_parent(op["add_sheet"].value("parent", ""));
        } else if (op.contains("add_symbol")) {
            const Json& body = op["add_symbol"];
            pb::AddSymbol* symbol = added->mutable_add_symbol();
            symbol->set_refdes_prefix(body.value("refdes_prefix", ""));
            symbol->set_symbol_text(body.value("symbol_text", ""));
            symbol->set_symbol_lib_id(body.value("symbol_lib_id", ""));
            symbol->set_sheet(body.value("sheet", ""));
            for (const auto& [name, value] : ListOf(body, "fields").items()) {
                (*symbol->mutable_fields())[name] = value.get<std::string>();
            }
        } else if (op.contains("connect")) {
            added->mutable_connect()->set_net(op["connect"].at("net").get<std::string>());
            pins(op["connect"].at("pins"), *added->mutable_connect()->mutable_pins());
        } else if (op.contains("mark_no_connect")) {
            pb::PinRef* pin = added->mutable_mark_no_connect()->mutable_pin();
            pin->set_refdes(op["mark_no_connect"]["pin"].at("ref").get<std::string>());
            pin->set_pin(op["mark_no_connect"]["pin"].at("pin").get<std::string>());
        } else if (op.contains("set_fields")) {
            added->mutable_set_fields()->mutable_symbol()->set_refdes(
                op["set_fields"].at("symbol").get<std::string>());
            for (const auto& [name, value] : ListOf(op["set_fields"], "fields").items()) {
                (*added->mutable_set_fields()->mutable_fields())[name] = value.get<std::string>();
            }
        } else {
            ADD_FAILURE() << "an op kind this test does not map: " << op.dump().substr(0, 200);
        }
    }
    return out;
}

inline std::vector<std::string> BeaconLines()
{
    std::ifstream in(RepoRoot() / "tests/schematics/beacon-like/transactions.jsonl", std::ios::binary);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.front() != '#') {
            lines.push_back(line);
        }
    }
    return lines;
}

// A call's status and the ErrorInfo the engine sent with it.
struct Outcome
{
    grpc::StatusCode code = grpc::StatusCode::OK;
    std::string errorCode;
};

template <typename TCall> inline Outcome Call(const TCall& call)
{
    grpc::ClientContext context;
    const grpc::Status status = call(context);
    return Outcome{status.error_code(),
                   perfboard::api::ErrorInfoOf(context).value_or(pb::ErrorInfo{}).code()};
}

// The ERC report's counts and the view of every sheet of a schematic session, for comparing two sessions.
struct SessionFacts
{
    pb::CheckReport erc;
    std::vector<std::string> views;
};

inline SessionFacts FactsOf(pb::EngineService::Stub& stub, const std::string& sessionId)
{
    SessionFacts facts;
    pb::RunErcRequest erc;
    erc.mutable_branch()->set_session_id(sessionId);
    pb::RunErcResponse checked;
    {
        grpc::ClientContext context;
        EXPECT_TRUE(stub.RunErc(&context, erc, &checked).ok());
    }
    facts.erc = checked.check_report();
    for (const char* sheet : {"/", "radio", "power"}) {
        pb::QueryRequest query;
        query.mutable_branch()->set_session_id(sessionId);
        query.set_sheet(sheet);
        pb::QueryResponse view;
        grpc::ClientContext context;
        const grpc::Status status = stub.Query(&context, query, &view);
        EXPECT_TRUE(status.ok()) << sheet << ": " << status.error_message();
        facts.views.push_back(view.items_json());
    }
    return facts;
}

class SchematicSessionFixture : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { s_engine = std::make_unique<EngineProcess>(Demos()); }
    static void TearDownTestSuite() { s_engine.reset(); }

    static pb::EngineService::Stub& Stub() { return s_engine->Stub(); }

    // A new schematic session; its ID.
    static std::string OpenNew(const std::string& name)
    {
        pb::OpenSessionRequest open;
        open.mutable_new_schematic()->set_name(name);
        pb::OpenSessionResponse opened;
        grpc::ClientContext context;
        const grpc::Status status = Stub().OpenSession(&context, open, &opened);
        EXPECT_TRUE(status.ok()) << status.error_message();
        EXPECT_EQ(opened.session_info().kind(), pb::SESSION_KIND_SCHEMATIC);
        EXPECT_EQ(opened.session_info().revision(), 0U);
        return opened.session_info().session_id();
    }
    static void Close(const std::string& sessionId)
    {
        pb::CloseSessionRequest close;
        close.mutable_session_ref()->set_session_id(sessionId);
        pb::CloseSessionResponse closed;
        grpc::ClientContext context;
        EXPECT_TRUE(Stub().CloseSession(&context, close, &closed).ok());
    }
    static pb::ApplyResult Apply(const std::string& line, const std::string& sessionId)
    {
        pb::ApplySchematicRequest request;
        *request.mutable_schematic_transaction() = ToProto(line, sessionId);
        pb::ApplySchematicResponse response;
        grpc::ClientContext context;
        const grpc::Status status = Stub().ApplySchematic(&context, request, &response);
        EXPECT_TRUE(status.ok()) << status.error_message();
        return response.apply_result();
    }
    static pb::BranchRef Branch(const std::string& sessionId)
    {
        pb::BranchRef branch;
        branch.set_session_id(sessionId);
        return branch;
    }

    static inline std::unique_ptr<EngineProcess> s_engine;
};

} // namespace perfboard::e2e::schematic_api
