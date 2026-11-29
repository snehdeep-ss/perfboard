// main() for every integration test program: starts KiCad (HeadlessProgram) once, before the first
// test runs, and stops it after the last.
//
// KiCad starts in a GoogleTest "global environment", not at the top of main(), so that listing the
// tests (--gtest_list_tests, which CTest does to find them) never starts KiCad.
//
// CTest runs every test case in its own process, so each case starts KiCad and loads its own board.
// KiCad keeps process-wide state: load one board at a time.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/HeadlessProgram.hpp"

#include <cstdio>
#include <exception>
#include <gtest/gtest.h>
#include <memory>
#include <string>

namespace {

class KicadEnvironment : public ::testing::Environment
{
public:
    KicadEnvironment(const int argc, char** argv) : m_argc(argc), m_argv(argv) {}

    void SetUp() override { m_program = std::make_unique<perfboard::kicad::HeadlessProgram>(m_argc, m_argv); }
    void TearDown() override { m_program.reset(); }

private:
    int m_argc;
    char** m_argv;
    std::unique_ptr<perfboard::kicad::HeadlessProgram> m_program;
};

} // namespace

int main(int argc, char** argv)
{
    // No exception may leave main (docs/CODING_STANDARD.md §3.3, Zone C).
    try {
        ::testing::InitGoogleTest(&argc, argv);
        // GoogleTest owns and deletes the environment.
        ::testing::AddGlobalTestEnvironment(
            new KicadEnvironment(argc, argv)); // NOLINT(cppcoreguidelines-owning-memory)
        return RUN_ALL_TESTS();
    } catch (const std::exception& error) {
        static_cast<void>(std::fputs(
            ("integration test program failed: " + std::string(error.what()) + "\n").c_str(), stderr));
    } catch (...) {
        static_cast<void>(std::fputs("integration test program failed: unknown exception\n", stderr));
    }
    return 1;
}
