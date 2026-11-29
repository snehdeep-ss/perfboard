// main() for the kicad_sch integration tests: starts KiCad's schematic half (kicad_sch::SchematicProgram)
// once, before the first test runs, and stops it after the last. The board half's tests have their own main
// (../common/IntegrationMain.cpp); the two halves never meet in one program (ADR-0030).
//
// KiCad starts in a GoogleTest "global environment", not at the top of main(), so that listing the tests
// (--gtest_list_tests, which CTest does to find them) never starts KiCad. CTest runs every test case in its
// own process.
//
// Each test process gets its own KiCad settings: PERFBOARD_ENGINE_DATA names a fresh temporary folder before
// SchematicProgram starts (KiCad's config and cache go there, kicad_sch::WorkerDataFolder()), and the folder
// is removed at the end. So a test never writes into the user's real engine data folder, and CTest's parallel
// processes never share KiCad's settings files (as scripts/sch-crosscheck.sh gives every run its own).
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicProgram.hpp"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>

namespace {

// A new folder of this process's own under the system's temporary folder.
std::string MakeDataFolder()
{
    std::string pattern =
        (std::filesystem::temp_directory_path() / "perfboard-kicad-sch-data-XXXXXX").string();
    if (mkdtemp(pattern.data()) == nullptr) {
        throw std::runtime_error("can't make a temporary folder for KiCad's settings");
    }
    return pattern;
}

class SchematicEnvironment : public ::testing::Environment
{
public:
    SchematicEnvironment(const int argc, char** argv) : m_argc(argc), m_argv(argv) {}

    void SetUp() override
    {
        m_dataFolder = MakeDataFolder();
        // NOLINTNEXTLINE(concurrency-mt-unsafe): set once, before KiCad starts any thread.
        ASSERT_EQ(setenv("PERFBOARD_ENGINE_DATA", m_dataFolder.c_str(), /* overwrite */ 1), 0);
        m_program = std::make_unique<perfboard::kicad_sch::SchematicProgram>(m_argc, m_argv);
    }

    void TearDown() override
    {
        m_program.reset();
        std::error_code error;
        std::filesystem::remove_all(m_dataFolder, error);
    }

private:
    int m_argc;
    char** m_argv;
    std::string m_dataFolder;
    std::unique_ptr<perfboard::kicad_sch::SchematicProgram> m_program;
};

} // namespace

int main(int argc, char** argv)
{
    // No exception may leave main (docs/CODING_STANDARD.md §3.3, Zone C).
    try {
        ::testing::InitGoogleTest(&argc, argv);
        // GoogleTest owns and deletes the environment.
        ::testing::AddGlobalTestEnvironment(
            new SchematicEnvironment(argc, argv)); // NOLINT(cppcoreguidelines-owning-memory)
        return RUN_ALL_TESTS();
    } catch (const std::exception& error) {
        static_cast<void>(std::fputs(
            ("integration test program failed: " + std::string(error.what()) + "\n").c_str(), stderr));
    } catch (...) {
        static_cast<void>(std::fputs("integration test program failed: unknown exception\n", stderr));
    }
    return 1;
}
