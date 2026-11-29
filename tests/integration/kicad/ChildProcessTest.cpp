// ChildProcess (D1-T13) with small shell commands: the exit code, only the given environment, the output in
// the log, a program that can't start, a time limit and a cancel.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ChildProcess.hpp"

#include "perfboard/kicad/ScratchFolder.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::ChildResult;
using perfboard::kicad::ChildSpec;
using perfboard::kicad::RunChild;
using perfboard::kicad::ScratchFolder;

ChildSpec Shell(const ScratchFolder& folder, const std::string& command)
{
    ChildSpec spec;
    spec.argv = {"sh", "-c", command};
    spec.environment = {"PATH=/usr/bin:/bin"};
    spec.workDir = folder.GetPathConst();
    spec.logPath = folder.GetPathConst() / "out.log";
    return spec;
}

std::string Log(const ScratchFolder& folder)
{
    const std::ifstream in(folder.GetPathConst() / "out.log");
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

TEST(ChildProcessTest, ExitCodeAndOutputComeBack)
{
    const ScratchFolder folder("child-test");
    const ChildResult result = RunChild(Shell(folder, "echo to-out; echo to-err >&2; exit 3"));
    EXPECT_TRUE(result.isStarted);
    EXPECT_EQ(result.exitCode, 3);
    EXPECT_TRUE(result.error.empty());
    EXPECT_EQ(Log(folder), "to-out\nto-err\n");
}

TEST(ChildProcessTest, OnlyTheGivenEnvironmentReachesIt)
{
    const ScratchFolder folder("child-test");
    ChildSpec spec = Shell(folder, R"(echo "${FOO:-unset} ${HOME:-unset}"; pwd)");
    spec.environment.emplace_back("FOO=bar");
    ASSERT_EQ(RunChild(spec).exitCode, 0);
    EXPECT_EQ(Log(folder), "bar unset\n" + folder.GetPathConst().string() + "\n"); // and it starts in workDir
}

TEST(ChildProcessTest, AProgramThatIsntThereDoesntStart)
{
    const ScratchFolder folder("child-test");
    ChildSpec spec = Shell(folder, "");
    spec.argv = {"perfboard-no-such-program"};
    const ChildResult result = RunChild(spec);
    EXPECT_FALSE(result.isStarted);
    EXPECT_FALSE(result.error.empty());
    EXPECT_EQ(result.exitCode, -1);
}

TEST(ChildProcessTest, TheTimeLimitStopsTheWholeGroup)
{
    const ScratchFolder folder("child-test");
    ChildSpec spec = Shell(folder, "sleep 30 & sleep 30");
    spec.timeLimitMs = 200;
    const ChildResult result = RunChild(spec);
    EXPECT_TRUE(result.isTimedOut);
    EXPECT_EQ(result.exitCode, -1);
    EXPECT_LT(result.durationMs, 5000.0);
}

TEST(ChildProcessTest, ACancelStopsIt)
{
    const ScratchFolder folder("child-test");
    const std::atomic<bool> cancel{true};
    ChildSpec spec = Shell(folder, "sleep 30");
    spec.cancel = &cancel;
    const ChildResult result = RunChild(spec);
    EXPECT_TRUE(result.isCancelled);
    EXPECT_FALSE(result.isTimedOut);
    EXPECT_LT(result.durationMs, 5000.0);
}

} // namespace
