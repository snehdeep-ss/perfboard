// RootPaths (M8b-T8): one check of a caller's path against the board root, for boards and schematic projects.

#include "perfboard/api/RootPaths.hpp"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <unistd.h>

namespace perfboard::api {
namespace {

namespace fs = std::filesystem;

class RootPathsTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        std::string folder = (fs::temp_directory_path() / "perfboard-rootpaths-XXXXXX").string();
        ASSERT_NE(mkdtemp(folder.data()), nullptr);
        m_top = fs::canonical(folder);
        fs::create_directories(m_top / "root/project");
        std::ofstream(m_top / "root/project/a.kicad_sch") << "x";
        std::ofstream(m_top / "outside.kicad_sch") << "x";
        fs::create_directory_symlink(m_top, m_top / "root/escape");
    }
    void TearDown() override
    {
        std::error_code ignored;
        fs::remove_all(m_top, ignored);
    }
    [[nodiscard]] fs::path Root() const { return m_top / "root"; }
    [[nodiscard]] const fs::path& Top() const { return m_top; }

private:
    fs::path m_top;
};

TEST_F(RootPathsTest, APathInsideTheRootIsMadeCanonical)
{
    const PathInRoot relative = ResolveInRoot("project/a.kicad_sch", Root());
    EXPECT_EQ(relative.problem, PathInRoot::Problem::k_None);
    EXPECT_EQ(relative.path, Root() / "project/a.kicad_sch");
    const PathInRoot absolute = ResolveInRoot((Root() / "project/../project").string(), Root());
    EXPECT_EQ(absolute.problem, PathInRoot::Problem::k_None);
    EXPECT_EQ(absolute.path, Root() / "project");
}

TEST_F(RootPathsTest, AMissingPathOrOneOutsideTheRootIsRefused)
{
    EXPECT_EQ(ResolveInRoot("project/none.kicad_sch", Root()).problem, PathInRoot::Problem::k_NotFound);
    EXPECT_EQ(ResolveInRoot((Top() / "outside.kicad_sch").string(), Root()).problem,
              PathInRoot::Problem::k_OutsideRoot);
    EXPECT_EQ(ResolveInRoot("../outside.kicad_sch", Root()).problem, PathInRoot::Problem::k_OutsideRoot);
    EXPECT_EQ(ResolveInRoot("escape/outside.kicad_sch", Root()).problem, PathInRoot::Problem::k_OutsideRoot);
    EXPECT_TRUE(ResolveInRoot("escape/outside.kicad_sch", Root()).path.empty());
}

} // namespace
} // namespace perfboard::api
