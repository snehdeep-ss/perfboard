// GenericCall: calls any RPC of the engine service by its name, with an empty request, and reports how it
// ended. For tests that must walk every RPC of the proto (M4-T12). Links gRPC and the generated code, no
// KiCad.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"

#include <grpcpp/grpcpp.h>
#include <memory>
#include <optional>
#include <string_view>

namespace perfboard::test_support {

// How a call ended: the gRPC status code and the ErrorInfo the server sent with it, if any.
struct CallOutcome
{
    grpc::StatusCode code = grpc::StatusCode::UNKNOWN;
    std::optional<engine::v2::ErrorInfo> error;
};

// Calls /perfboard.engine.v2.EngineService/<rpc> with an empty message and waits (up to 20 s). A streaming
// RPC is called like a plain one: the client sends its one message and reads until the server ends the call.
[[nodiscard]] CallOutcome CallWithEmptyRequest(const std::shared_ptr<grpc::Channel>& channel,
                                               std::string_view rpc);

} // namespace perfboard::test_support
