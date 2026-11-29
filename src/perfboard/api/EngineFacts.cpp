#include "perfboard/api/EngineFacts.hpp"

#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

std::string OrUnknown(const std::string& text)
{
    return text.empty() ? std::string("unknown") : text;
}

// "version 20261031 (the newest), 20260206 (for KiCad 10.0), 20241229 (for KiCad 9.0)"
std::string WrittenVersions(const kicad::KicadFacts& kicad)
{
    std::string text = std::format("version {} (the newest)", kicad.newestBoardFileVersion);
    for (const kicad::KicadTarget& target : kicad.exportTargets) {
        text += std::format(", {} (for {})", target.boardFileVersion, target.name);
    }
    return text;
}

} // namespace

pb::EngineFacts ToProto(const EngineFacts& facts)
{
    pb::EngineFacts proto;
    proto.set_version(facts.version);
    proto.set_engine_commit(facts.engineCommit);
    proto.set_kicad_version(facts.kicad.versionName);
    proto.set_kicad_commit(facts.kicadCommit);
    proto.set_newest_board_file_version(facts.kicad.newestBoardFileVersion);
    for (const kicad::KicadTarget& target : facts.kicad.exportTargets) {
        pb::KicadRelease& release = *proto.add_export_releases();
        release.set_name(target.name);
        release.set_id(target.id);
        release.set_board_file_version(target.boardFileVersion);
    }
    proto.set_source_address(facts.sourceAddress);
    return proto;
}

std::vector<std::string> VersionLines(const EngineFacts& facts)
{
    return {
        "perfboard-engine " + OrUnknown(facts.version),
        "engine commit: " + OrUnknown(facts.engineCommit),
        "built on: " + facts.kicad.versionName + ", commit " + OrUnknown(facts.kicadCommit),
        std::format("board files it reads: up to version {}", facts.kicad.newestBoardFileVersion),
        "board files it writes: " + WrittenVersions(facts.kicad),
        "source: " + OrUnknown(facts.sourceAddress),
    };
}

} // namespace perfboard::api
