// api::SocketClaim (M5-T13, BACKLOG B450): a new server may take a socket path only from nobody, and keeps it
// while its claim lives. Two engines of one user (two checkouts, or a check run beside a long run) share the
// default path, and gRPC alone would take it from a live engine without a word. No KiCad, no gRPC: plain Unix
// sockets and files.

#include "perfboard/api/SocketClaim.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

using perfboard::api::SocketClaim;
using perfboard::core::EngineException;
using perfboard::core::ErrorCode;

// A Unix socket bound at `path`; listening if asked. Closed (its file stays) when it goes.
class BoundSocket
{
public:
    BoundSocket(const std::filesystem::path& path, const bool shouldListen)
        : m_handle(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0))
    {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        const std::string text = path.string();
        std::ranges::copy(text, std::begin(address.sun_path));
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the POSIX socket API takes a sockaddr*
        const auto* generic = reinterpret_cast<const sockaddr*>(&address);
        m_isReady = m_handle >= 0 && ::bind(m_handle, generic, sizeof(address)) == 0 &&
                    (!shouldListen || ::listen(m_handle, 1) == 0);
    }
    ~BoundSocket()
    {
        if (m_handle >= 0) {
            ::close(m_handle);
        }
    }
    BoundSocket(const BoundSocket&) = delete;
    BoundSocket& operator=(const BoundSocket&) = delete;
    BoundSocket(BoundSocket&&) = delete;
    BoundSocket& operator=(BoundSocket&&) = delete;

    [[nodiscard]] bool IsReady() const { return m_isReady; }

private:
    int m_handle;
    bool m_isReady = false;
};

class ClaimSocketPathTest : public testing::Test
{
protected:
    void SetUp() override
    {
        m_folder = std::filesystem::temp_directory_path() / ("perfboard-claim-" + std::to_string(::getpid()));
        std::filesystem::create_directories(m_folder);
    }
    void TearDown() override { std::filesystem::remove_all(m_folder); }

    [[nodiscard]] std::filesystem::path Socket() const { return m_folder / "engine.sock"; }

private:
    std::filesystem::path m_folder;
};

ErrorCode CodeOfClaim(const std::filesystem::path& socket)
{
    try {
        const SocketClaim claim(socket); // let go again at once
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

TEST_F(ClaimSocketPathTest, ASocketFileNobodyListensOnIsRemoved)
{
    {
        const BoundSocket left(Socket(), /* shouldListen */ false); // a crashed engine's file
        ASSERT_TRUE(left.IsReady());
    }
    ASSERT_TRUE(std::filesystem::exists(Socket()));
    EXPECT_EQ(CodeOfClaim(Socket()), ErrorCode::k_Ok);
    EXPECT_FALSE(std::filesystem::exists(Socket()));
    EXPECT_EQ(CodeOfClaim(Socket()), ErrorCode::k_Ok); // nothing there: free
}

TEST_F(ClaimSocketPathTest, ASocketAnotherEngineListensOnIsRefusedAndKept)
{
    const BoundSocket live(Socket(), /* shouldListen */ true);
    ASSERT_TRUE(live.IsReady());
    EXPECT_EQ(CodeOfClaim(Socket()), ErrorCode::k_Conflict);
    EXPECT_TRUE(std::filesystem::exists(Socket()));
}

TEST_F(ClaimSocketPathTest, AnotherKindOfFileIsRefusedAndKept)
{
    std::ofstream(Socket()) << "not a socket";
    EXPECT_EQ(CodeOfClaim(Socket()), ErrorCode::k_InvalidArgument);
    EXPECT_TRUE(std::filesystem::exists(Socket()));
}

// The lock: while one claim lives, a second on the same path is refused, also when no socket file is there
// yet (two engines started at the same moment would both find no listener); once it is gone, the path is free
// again.
TEST_F(ClaimSocketPathTest, ASecondClaimWhileTheFirstLivesIsRefused)
{
    ASSERT_FALSE(std::filesystem::exists(Socket()));
    {
        const SocketClaim first(Socket());
        EXPECT_EQ(CodeOfClaim(Socket()), ErrorCode::k_Conflict);
    }
    EXPECT_EQ(CodeOfClaim(Socket()), ErrorCode::k_Ok);
    EXPECT_TRUE(std::filesystem::exists(Socket().string() + ".lock")); // never deleted (SocketClaim.cpp)
}

// A symlink at the path is refused and kept, never followed (here one that points nowhere).
TEST_F(ClaimSocketPathTest, ASymlinkIsRefusedAndKept)
{
    std::filesystem::create_symlink(Socket().string() + ".nowhere", Socket());
    EXPECT_EQ(CodeOfClaim(Socket()), ErrorCode::k_InvalidArgument);
    EXPECT_TRUE(std::filesystem::is_symlink(Socket()));
}

// A path too long for a Unix socket is a plain refusal, not a free path gRPC fails on later.
TEST_F(ClaimSocketPathTest, APathTooLongForASocketIsRefused)
{
    EXPECT_EQ(CodeOfClaim(Socket().parent_path() / (std::string(120, 'x') + ".sock")),
              ErrorCode::k_InvalidArgument);
}

// A socket file the test of which fails another way than "refused" (no permission here: EACCES) is not known
// to be stale, so it is kept and the claim fails. Root may connect anyway, so the case is skipped as root.
TEST_F(ClaimSocketPathTest, ASocketFileItCantTestIsKept)
{
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root ignores the file's permissions";
    }
    {
        const BoundSocket left(Socket(), /* shouldListen */ false);
        ASSERT_TRUE(left.IsReady());
    }
    std::filesystem::permissions(Socket(), std::filesystem::perms::none);
    EXPECT_EQ(CodeOfClaim(Socket()), ErrorCode::k_IoError);
    EXPECT_TRUE(std::filesystem::exists(Socket()));
    std::filesystem::permissions(Socket(), std::filesystem::perms::owner_all);
}

} // namespace
