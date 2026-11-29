#include "perfboard/api/GrpcErrors.hpp"

#include "perfboard/api/ProtoMapping.hpp"

#include <string>
#include <utility>

namespace perfboard::api {

grpc::Status ErrorStatus(grpc::ServerContext& context, const grpc::StatusCode code,
                         const kernel::ErrorInfo& error)
{
    return ErrorStatus(context, code, ToProto(error));
}

grpc::Status ErrorStatus(grpc::ServerContext& context, const grpc::StatusCode code,
                         const engine::v2::ErrorInfo& error)
{
    context.AddTrailingMetadata(std::string(k_errorMetadataKey), error.SerializeAsString());
    return {code, error.code() + ": " + error.message()};
}

std::optional<engine::v2::ErrorInfo> ErrorInfoOf(const grpc::ClientContext& context)
{
    const auto& trailers = context.GetServerTrailingMetadata();
    const auto found = trailers.find(grpc::string_ref(k_errorMetadataKey.data(), k_errorMetadataKey.size()));
    if (found == trailers.end()) {
        return std::nullopt;
    }
    engine::v2::ErrorInfo error;
    if (!error.ParseFromArray(found->second.data(), static_cast<int>(found->second.size()))) {
        return std::nullopt;
    }
    return error;
}

} // namespace perfboard::api
