// What the DetailRouter tests share (DetailRouterKit.hpp says what each part is).
//
// License: GPL-3.0-or-later (links KiCad).

#include "DetailRouterKit.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/solvers/NetTrees.hpp"

#include <gtest/gtest.h>
#include <iostream>

namespace perfboard::kicad::test {

std::filesystem::path ControlBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) /
           "third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb";
}

std::vector<DrawConnection> Connections(BoardLoader& loaded)
{
    const ModelBuildResult built = BuildModel(loaded.GetBoard());
    std::vector<DrawConnection> connections;
    for (const solvers::Connection& connection : solvers::NetTrees(built.model)) {
        connections.push_back({connection.from, connection.to});
    }
    return connections;
}

void ExpectCleanAfterImport(BoardLoader& loaded, const std::vector<TrackData>& tracks,
                            const std::uint64_t loadHash)
{
    BoardEditor editor(loaded.GetBoard());
    const RoutingResult imported = editor.ImportTracks(tracks, loadHash, 1, ExistingTracks::k_Clear);
    std::cout << "[ draw ] taken in: " << imported.createdItems << " items, " << imported.metrics.unconnected
              << " connections still unrouted\n";
    BoardInspector inspector(loaded.GetBoard());
    const BoardInspector::DrcResult drc = inspector.RunFullDrc();
    ASSERT_TRUE(drc.failure.empty()) << drc.failure;
    for (const char* type : k_copperTypes) {
        const auto found = drc.countByType.find(type);
        EXPECT_TRUE(found == drc.countByType.end() || found->second == 0)
            << type << ": " << (found == drc.countByType.end() ? 0 : found->second);
    }
}

core::ErrorCode CodeOf(const std::function<void()>& call)
{
    try {
        call();
    } catch (const core::EngineException& error) {
        return error.GetCode();
    }
    return core::ErrorCode::k_Ok;
}

std::optional<ThroughHoleConnection> FirstThroughHoleConnection(BoardLoader& loaded)
{
    const ModelBuildResult built = BuildModel(loaded.GetBoard());
    const model::Board& model = built.model;
    const model::RoutingFacts facts = ReadRouting(loaded.GetBoard(), model);
    constexpr std::uint64_t k_outer = 0b101; // F.Cu and B.Cu
    for (const solvers::Connection& connection : solvers::NetTrees(model)) {
        const model::Point a = model.GetBoardPosition(connection.from);
        const model::Point b = model.GetBoardPosition(connection.to);
        const std::int64_t dx = (b.x - a.x).GetValue();
        const std::int64_t dy = (b.y - a.y).GetValue();
        if ((facts.padCopperLayers[connection.from.value] & k_outer) == k_outer &&
            (facts.padCopperLayers[connection.to.value] & k_outer) == k_outer &&
            (dx * dx) + (dy * dy) >= 100'000'000'000'000) {
            return ThroughHoleConnection{{connection.from, connection.to}, a, b};
        }
    }
    return std::nullopt;
}

} // namespace perfboard::kicad::test
