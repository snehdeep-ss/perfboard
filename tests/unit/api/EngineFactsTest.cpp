// L1-T10 (B667): the engine's facts as SessionInfo carries them (api::ToProto) and as `--version` prints them
// (api::VersionLines). The real engine's facts against its real `--version` are SessionsTest's
// (tests/integration/api); KiCad's own facts, KicadFactsTest's (tests/integration/kicad).

#include "perfboard/api/EngineFacts.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::api::EngineFacts;
namespace pb = perfboard::engine::v2;

EngineFacts MadeUp()
{
    return {.version = "0.1.0",
            .engineCommit = "abc1234",
            .kicadCommit = "def5678",
            .sourceAddress = "not published yet",
            .kicad = {.versionName = "KiCad nightly 10.99.0",
                      .newestBoardFileVersion = 20261031,
                      .exportTargets = {{"KiCad 10.0", "10.0", 20260206}, {"KiCad 9.0", "9.0", 20241229}}}};
}

TEST(EngineFactsTest, VersionPrintsEachFactOnItsOwnPlainLine)
{
    const std::string written = std::string("board files it writes: version 20261031 (the newest), ") +
                                "20260206 (for KiCad 10.0), 20241229 (for KiCad 9.0)";
    EXPECT_EQ(perfboard::api::VersionLines(MadeUp()), (std::vector<std::string>{
                                                          "perfboard-engine 0.1.0",
                                                          "engine commit: abc1234",
                                                          "built on: KiCad nightly 10.99.0, commit def5678",
                                                          "board files it reads: up to version 20261031",
                                                          written,
                                                          "source: not published yet",
                                                      }));
}

TEST(EngineFactsTest, AFactTheBuildDidNotHaveReadsUnknown)
{
    EngineFacts facts = MadeUp();
    facts.engineCommit.clear();
    facts.kicadCommit.clear();
    facts.sourceAddress.clear();
    facts.kicad.exportTargets.clear();
    const std::vector<std::string> lines = perfboard::api::VersionLines(facts);
    EXPECT_EQ(lines[1], "engine commit: unknown");
    EXPECT_EQ(lines[2], "built on: KiCad nightly 10.99.0, commit unknown");
    EXPECT_EQ(lines[4], "board files it writes: version 20261031 (the newest)");
    EXPECT_EQ(lines[5], "source: unknown");
}

TEST(EngineFactsTest, TheSessionInfosFactsAreTheSameFacts)
{
    const pb::EngineFacts proto = perfboard::api::ToProto(MadeUp());
    EXPECT_EQ(proto.version(), "0.1.0");
    EXPECT_EQ(proto.engine_commit(), "abc1234");
    EXPECT_EQ(proto.kicad_version(), "KiCad nightly 10.99.0");
    EXPECT_EQ(proto.kicad_commit(), "def5678");
    EXPECT_EQ(proto.newest_board_file_version(), 20261031);
    EXPECT_EQ(proto.source_address(), "not published yet");
    ASSERT_EQ(proto.export_releases_size(), 2);
    EXPECT_EQ(proto.export_releases(0).name(), "KiCad 10.0"); // KiCad's order, newest first
    EXPECT_EQ(proto.export_releases(0).id(), "10.0");
    EXPECT_EQ(proto.export_releases(0).board_file_version(), 20260206);
    EXPECT_EQ(proto.export_releases(1).id(), "9.0");
    EXPECT_EQ(proto.export_releases(1).board_file_version(), 20241229);
}

} // namespace
