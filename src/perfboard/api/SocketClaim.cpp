#include "perfboard/api/SocketClaim.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <iterator>
#include <string>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace perfboard::api {

namespace {

using core::EngineException;
using core::ErrorCode;

std::string ErrnoText(const int error)
{
    return std::error_code(error, std::generic_category()).message();
}

// The socket's address; refused if the path doesn't fit one (gRPC couldn't listen there either).
sockaddr_un AddressOf(const std::string& text)
{
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (text.size() >= sizeof(address.sun_path)) {
        throw EngineException(ErrorCode::k_InvalidArgument,
                              "the socket path " + text + " is too long for a Unix socket (at most " +
                                  std::to_string(sizeof(address.sun_path) - 1) + " characters)");
    }
    std::ranges::copy(text, std::begin(address.sun_path));
    return address;
}

// The lock on `<socket>.lock`, taken without waiting. The lock file is never deleted: a process that deleted
// it and made it again would let two engines each hold a lock on a different file of one name, the race this
// lock is for.
int TakeLock(const std::filesystem::path& socket)
{
    const std::string path = socket.string() + ".lock";
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): POSIX open takes the mode as a vararg
    const int lock = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lock < 0) {
        throw EngineException(ErrorCode::k_IoError,
                              "can't make the lock file " + path + ": " + ErrnoText(errno));
    }
    if (::flock(lock, LOCK_EX | LOCK_NB) != 0) {
        const int error = errno;
        ::close(lock);
        if (error == EWOULDBLOCK) {
            throw EngineException(ErrorCode::k_Conflict,
                                  "another engine holds " + socket.string() +
                                      ": stop it, or give this one another --listen address");
        }
        throw EngineException(ErrorCode::k_IoError, "can't lock " + path + ": " + ErrnoText(error));
    }
    return lock;
}

// Whether a process accepts connections on the socket file now. Only "refused" (and "gone") mean a file
// nobody listens on; any other answer (no permission, busy, ...) is not known, and nothing may be removed
// then.
bool IsSomeoneListening(const std::filesystem::path& socket)
{
    const sockaddr_un address = AddressOf(socket.string());
    const int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (probe < 0) {
        throw EngineException(ErrorCode::k_IoError,
                              "can't make a socket to test " + socket.string() + ": " + ErrnoText(errno));
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the POSIX socket API takes a sockaddr*
    const auto* generic = reinterpret_cast<const sockaddr*>(&address);
    const int result = ::connect(probe, generic, sizeof(address));
    const int error = errno;
    ::close(probe);
    if (result == 0) {
        return true;
    }
    if (error == ECONNREFUSED || error == ENOENT) {
        return false;
    }
    throw EngineException(ErrorCode::k_IoError, "can't tell whether an engine listens on " + socket.string() +
                                                    ": " + ErrnoText(error) + "; nothing was removed");
}

// With the lock held: the path free, or why not.
void FreePath(const std::filesystem::path& socket)
{
    static_cast<void>(AddressOf(socket.string())); // too long: refused before anything else
    std::error_code failed;
    // symlink_status: a symlink at the path is itself refused, never followed.
    const std::filesystem::file_status status = std::filesystem::symlink_status(socket, failed);
    if (status.type() == std::filesystem::file_type::not_found) {
        return;
    }
    if (failed) {
        throw EngineException(ErrorCode::k_IoError,
                              "can't look at " + socket.string() + ": " + failed.message());
    }
    if (status.type() != std::filesystem::file_type::socket) {
        throw EngineException(ErrorCode::k_InvalidArgument,
                              socket.string() + " exists and is not a socket: refusing to replace it");
    }
    if (IsSomeoneListening(socket)) {
        throw EngineException(ErrorCode::k_Conflict,
                              "another engine listens on " + socket.string() +
                                  ": stop it, or give this one another --listen address");
    }
    if (!std::filesystem::remove(socket, failed) && failed) {
        throw EngineException(ErrorCode::k_IoError, "can't remove the stale socket file " + socket.string() +
                                                        ": " + failed.message());
    }
}

} // namespace

SocketClaim::SocketClaim(const std::filesystem::path& socket) : m_lock(TakeLock(socket))
{
    try {
        FreePath(socket);
    } catch (...) {
        ::close(m_lock); // the destructor won't run for a half-made claim
        throw;
    }
}

SocketClaim::~SocketClaim()
{
    if (m_lock >= 0) {
        ::close(m_lock); // ends the lock; the file stays (TakeLock)
    }
}

SocketClaim::SocketClaim(SocketClaim&& other) noexcept : m_lock(std::exchange(other.m_lock, -1))
{
}

SocketClaim& SocketClaim::operator=(SocketClaim&& other) noexcept
{
    if (this != &other) {
        if (m_lock >= 0) {
            ::close(m_lock);
        }
        m_lock = std::exchange(other.m_lock, -1);
    }
    return *this;
}

} // namespace perfboard::api
