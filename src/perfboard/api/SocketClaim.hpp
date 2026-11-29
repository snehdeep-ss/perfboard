// SocketClaim (M5-T13, BACKLOG B450): makes a Unix socket path free for a new server, and keeps it this
// server's for as long as the claim lives. A server may take the path only from nobody: two engines of one
// user (two checkouts, or a check run beside a long run) share the default path, and gRPC alone would take it
// from a live engine without a word (it removes the file before it binds), and the first of the two to stop
// would remove the other's socket file. No gRPC, no KiCad: plain POSIX calls, so the unit tests reach it.

#pragma once

#include <filesystem>

namespace perfboard::api {

// The claim on a socket path: an exclusive lock (flock) on `<socket>.lock`, held until the claim is destroyed
// (the server keeps it for its whole life). Move-only.
class SocketClaim
{
public:
    // Takes the lock first, then looks at the path. Nothing there is fine; a socket file nobody listens on
    // (left by a crash: connect says ECONNREFUSED) is removed. Throws core::EngineException, and keeps every
    // file: k_Conflict if another process holds the lock or listens on the socket (another engine);
    // k_InvalidArgument if the path is too long for a Unix socket, or another kind of file (a symlink too) is
    // there; k_IoError if the lock file can't be made, or the test of the socket fails any other way (the
    // reason named), or a stale socket file can't be removed.
    explicit SocketClaim(const std::filesystem::path& socket);
    ~SocketClaim();
    SocketClaim(const SocketClaim&) = delete;
    SocketClaim& operator=(const SocketClaim&) = delete;
    SocketClaim(SocketClaim&& other) noexcept;
    SocketClaim& operator=(SocketClaim&& other) noexcept;

private:
    int m_lock = -1; // the lock file's descriptor; -1 once moved from
};

} // namespace perfboard::api
