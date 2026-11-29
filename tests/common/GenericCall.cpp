#include "GenericCall.hpp"

#include "perfboard/api/GrpcErrors.hpp"

#include <chrono>
#include <grpcpp/generic/generic_stub.h>
#include <string>

namespace perfboard::test_support {

CallOutcome CallWithEmptyRequest(const std::shared_ptr<grpc::Channel>& channel, const std::string_view rpc)
{
    grpc::GenericStub stub(channel);
    grpc::ClientContext context;
    context.set_deadline(std::chrono::system_clock::now() + std::chrono::seconds(20));
    grpc::CompletionQueue queue;
    const grpc::Slice emptySlice;
    const grpc::ByteBuffer request(&emptySlice, 1);
    const std::unique_ptr<grpc::GenericClientAsyncResponseReader> call = stub.PrepareUnaryCall(
        &context, "/perfboard.engine.v2.EngineService/" + std::string(rpc), request, &queue);
    call->StartCall();
    grpc::ByteBuffer response;
    grpc::Status status;
    int marker = 0;
    call->Finish(&response, &status, &marker);
    void* tag = nullptr;
    bool isOk = false;
    static_cast<void>(queue.Next(&tag, &isOk));
    queue.Shutdown();
    while (queue.Next(&tag, &isOk)) {
    }
    return {status.error_code(), api::ErrorInfoOf(context)};
}

} // namespace perfboard::test_support
