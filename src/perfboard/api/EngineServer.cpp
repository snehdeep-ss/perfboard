#include "perfboard/api/EngineServer.hpp"

#include "perfboard/api/LastResortStop.hpp"
#include "perfboard/api/SocketClaim.hpp"
#include "perfboard/core/EngineException.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <grpcpp/grpcpp.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace perfboard::api {

namespace {

constexpr std::string_view k_unixPrefix = "unix:";
constexpr std::string_view k_localhostPrefix = "127.0.0.1:";
constexpr auto k_pollEvery = std::chrono::milliseconds(100); // how soon a stop request is noticed
constexpr auto k_shutdownDeadline = std::chrono::seconds(5);

std::filesystem::path SocketPath(const std::string& address)
{
    return address.starts_with(k_unixPrefix) ? std::filesystem::path(address.substr(k_unixPrefix.size()))
                                             : std::filesystem::path();
}

} // namespace

bool IsLocalAddress(const std::string& address)
{
    if (address.starts_with(k_unixPrefix)) {
        return SocketPath(address).is_absolute();
    }
    if (!address.starts_with(k_localhostPrefix)) {
        return false;
    }
    const std::string port = address.substr(k_localhostPrefix.size());
    return !port.empty() && port.size() <= 5 && port.find_first_not_of("0123456789") == std::string::npos;
}

void Serve(EngineService& service, BoardThread& board, const ServerOptions& options,
           const std::atomic<bool>& stopRequested)
{
    if (!IsLocalAddress(options.address)) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "listen only on unix:<absolute path> or 127.0.0.1:<port>, not " +
                                        options.address);
    }
    const std::filesystem::path socket = SocketPath(options.address);
    std::optional<SocketClaim> claim; // held until Serve returns: no second engine takes the path meanwhile
    if (!socket.empty()) {
        std::error_code failed;
        std::filesystem::create_directories(socket.parent_path(),
                                            failed); // e.g. the default folder, first run
        if (failed) {
            throw core::EngineException(core::ErrorCode::k_IoError,
                                        "can't make the socket's folder " + socket.parent_path().string());
        }
        claim.emplace(socket);
    }
    grpc::ServerBuilder builder;
    builder.AddListeningPort(options.address, grpc::InsecureServerCredentials()); // local only (M3-Q8)
    builder.SetMaxReceiveMessageSize(options.maxMessageMb * 1024 * 1024);
    builder.SetMaxSendMessageSize(options.maxMessageMb * 1024 * 1024);
    service.WatchStop(stopRequested); // a running placement job is cancelled when a stop comes
    builder.RegisterService(&service);
    const std::unique_ptr<grpc::Server> server = builder.BuildAndStart();
    if (!server) {
        throw core::EngineException(core::ErrorCode::k_IoError, "gRPC can't listen on " + options.address);
    }
    static_cast<void>(std::fputs(std::format("listening on {}\n", options.address).c_str(), stderr));
    // B601: a job that doesn't end after a stop request must not keep the engine alive (LastResortStop.hpp).
    const LastResortStop lastResort(stopRequested, options.stopGrace, [&socket, &options] {
        static_cast<void>(std::fputs(
            std::format("a job did not end within {} ms of the stop request: the engine ends now\n",
                        options.stopGrace.count())
                .c_str(),
            stderr));
        if (!socket.empty()) {
            std::error_code ignored;
            std::filesystem::remove(socket, ignored);
        }
        std::_Exit(k_exitJobStuckAtStop); // the stuck job's thread can't be stopped or joined
    });

    while (!stopRequested.load() && board.RunOne(k_pollEvery)) {
    }
    board.Stop(); // new calls now get UNAVAILABLE
    while (board.RunOne(std::chrono::milliseconds(0))) {
    }
    service.CloseOnBoardThread();
    server->Shutdown(std::chrono::system_clock::now() + k_shutdownDeadline);
    if (!socket.empty()) {
        std::error_code ignored;
        std::filesystem::remove(socket, ignored);
    }
}

} // namespace perfboard::api
