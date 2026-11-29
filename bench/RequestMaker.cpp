// License: GPL-3.0-or-later (links KiCad).

#include "RequestMaker.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/model/Score.hpp"
#include "perfboard/solvers/EdgeRules.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/Starts.hpp"

#include <algorithm>
#include <format>
#include <nlohmann/json.hpp>
#include <optional>

namespace perfboard::bench {

namespace {

using Json = nlohmann::json;

[[noreturn]] void Refuse(const std::string& message)
{
    throw core::EngineException(core::ErrorCode::k_InvalidArgument, "requests: " + message);
}

model::PartIndex PartByRefdes(const model::Board& board, const std::string& refdes)
{
    const std::span<const std::uint32_t> found = board.FindPartsByRefdes(refdes);
    if (found.size() != 1) {
        Refuse(std::format("{} parts have the refdes {} (one is needed)", found.size(), refdes));
    }
    return {found.front()};
}

// How a request names the part: by refdes if only it has that refdes, else by uuid.
Json RefJson(const model::Board& board, const model::PartIndex part)
{
    const model::Design& design = board.GetDesignConst();
    const std::string& refdes = design.partRefdes[part.value];
    return board.FindPartsByRefdes(refdes).size() == 1 ? Json{{"refdes", refdes}}
                                                       : Json{{"uuid", design.partIds[part.value]}};
}

std::string EdgeName(const model::BoardEdge edge)
{
    switch (edge) {
    case model::BoardEdge::k_Left:
        return "EDGE_LEFT";
    case model::BoardEdge::k_Right:
        return "EDGE_RIGHT";
    case model::BoardEdge::k_Top:
        return "EDGE_TOP";
    case model::BoardEdge::k_Bottom:
        return "EDGE_BOTTOM";
    }
    return "EDGE_UNSPECIFIED";
}

// The sides in counter-clockwise order on the screen (KiCad's y points down, and a positive angle turns a
// part counter-clockwise): a part facing out of the left side faces out of the bottom after +90°.
int QuarterOf(const model::BoardEdge edge)
{
    switch (edge) {
    case model::BoardEdge::k_Left:
        return 0;
    case model::BoardEdge::k_Bottom:
        return 1;
    case model::BoardEdge::k_Right:
        return 2;
    case model::BoardEdge::k_Top:
        return 3;
    }
    return 0;
}

// The rule each connector meets as shipped, if it sits at the board's edge.
std::vector<model::EdgeRule> ConnectorRules(const model::Board& board, const solvers::PlacementJob& job)
{
    const solvers::FixedParts fixed(board, job); // connectors still fixed: their reason says what they are
    const model::Scorer scorer(board);
    std::vector<model::EdgeRule> rules;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        if (fixed.GetReason({p}) != solvers::FixReason::k_Connector) {
            continue;
        }
        if (const std::optional<model::EdgeRule> rule = scorer.EdgeRuleAsPlaced({p}, k_asPlacedReachNm)) {
            rules.push_back(*rule);
        }
    }
    return rules;
}

std::optional<model::BoardEdge> EdgeNamed(const std::string& side)
{
    if (side == "left") {
        return model::BoardEdge::k_Left;
    }
    if (side == "right") {
        return model::BoardEdge::k_Right;
    }
    if (side == "top") {
        return model::BoardEdge::k_Top;
    }
    if (side == "bottom") {
        return model::BoardEdge::k_Bottom;
    }
    return std::nullopt;
}

// "REF:SIDE": that part's rule to another side, anywhere along it, turned to face out of it.
void MoveRule(const model::Board& board, const std::string& text, std::vector<model::EdgeRule>& rules)
{
    const std::size_t colon = text.rfind(':');
    const std::optional<model::BoardEdge> named =
        EdgeNamed(colon == std::string::npos ? "" : text.substr(colon + 1));
    if (!named) {
        Refuse("--edge wants REF:SIDE, SIDE one of left, right, top, bottom: " + text);
    }
    const model::BoardEdge edge = *named;
    const model::PartIndex part = PartByRefdes(board, text.substr(0, colon));
    const auto rule = std::ranges::find(rules, part, &model::EdgeRule::part);
    if (rule == rules.end()) {
        Refuse(text.substr(0, colon) + " has no edge rule (it is not a connector at the board's edge)");
    }
    const int turns = (QuarterOf(edge) - QuarterOf(rule->edge) + 4) % 4;
    std::int32_t angle = rule->angle.value_or(core::Ddeg(0)).GetValue() + 900 * turns;
    while (angle > 1800) {
        angle -= 3600;
    }
    rule->angle = core::Ddeg(angle);
    rule->edge = edge;
    rule->along.reset(); // anywhere it fits: the search chooses
}

Json EdgeRuleJson(const model::Board& board, const model::EdgeRule& rule)
{
    Json json{{"item", RefJson(board, rule.part)},
              {"edge", EdgeName(rule.edge)},
              {"overhang_nm", rule.overhangNm.GetValue()}};
    if (rule.along) {
        json["position_along"] = *rule.along;
    }
    if (rule.angle) {
        json["rotation_ddeg"] = rule.angle->GetValue();
    }
    return json;
}

// The job: the --search options' (its movable lists), with the connectors' rules and the fixed list.
solvers::PlacementJob MakeJob(const model::Board& board, const RequestOptions& options)
{
    solvers::PlacementJob job = MakeBenchJob(board, options.search);
    for (const std::string& refdes : options.fixed) {
        job.fixed.push_back(PartByRefdes(board, refdes));
    }
    if (options.shouldMoveConnectors) {
        job.edgeRules = ConnectorRules(board, job);
        job.shouldMoveConnectors = true;
    }
    if (!options.edge.empty()) {
        MoveRule(board, options.edge, job.edgeRules);
    }
    solvers::CheckJob(board, job);
    return job;
}

// The start as one transaction: a PlaceAt op for each movable part the start moves.
Json StartLine(const model::Board& board, const solvers::Placement& start, const std::string& intent)
{
    Json ops = Json::array();
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const model::SearchPose& pose = start.poses[p];
        if (pose == board.GetPose({p})) {
            continue;
        }
        ops.push_back(
            {{"op_id", "start-" + board.GetDesignConst().partNames[p]},
             {"place_at",
              {{"item", RefJson(board, {p})},
               {"position", {{"x_nm", pose.anchor.x.GetValue()}, {"y_nm", pose.anchor.y.GetValue()}}},
               {"rotation_ddeg", pose.angle.GetValue()}}}});
    }
    return {{"apply", {{"intent", intent}, {"ops", ops}}}};
}

Json JobLine(const model::Board& board, const solvers::PlacementJob& job, const std::string& intent)
{
    Json body{{"intent", intent}, {"seed", job.seed}, {"seeds", job.seeds}};
    if (job.moves > 0) {
        body["moves_per_seed"] = job.moves;
    }
    if (job.shouldMoveConnectors) {
        body["move_connectors"] = true;
    }
    if (job.gapNm.GetValue() != 0) {
        body["gap_nm"] = job.gapNm.GetValue();
    }
    const auto refs = [&board](const std::vector<model::PartIndex>& parts) {
        Json list = Json::array();
        for (const model::PartIndex part : parts) {
            list.push_back(RefJson(board, part));
        }
        return list;
    };
    if (!job.movable.empty()) {
        body["movable"] = refs(job.movable);
    }
    if (!job.fixed.empty()) {
        body["fixed"] = refs(job.fixed);
    }
    if (!job.edgeRules.empty()) {
        Json rules = Json::array();
        for (const model::EdgeRule& rule : job.edgeRules) {
            rules.push_back(EdgeRuleJson(board, rule));
        }
        body["edge_rules"] = rules;
    }
    return {{"optimize_placement", body}};
}

} // namespace

std::vector<std::string> MakeRequests(const std::filesystem::path& boardPath, const RequestOptions& options)
{
    if (options.isHeap && options.search.isScrambled) {
        Refuse("--heap and --scramble don't go together");
    }
    kicad::BoardLoader loaded(boardPath);
    const kicad::ModelBuildResult built = kicad::BuildModel(loaded.GetBoard());
    const model::Board& board = built.model;
    const solvers::PlacementJob job = MakeJob(board, options);
    const solvers::FixedParts fixed(board, job);
    const std::size_t movable = fixed.GetMovable().size();
    std::vector<std::string> lines{
        std::format("# perfboard-engine run requests for {} (D1-T7), made by:", boardPath.string()),
        "#   " + options.commandLine};
    std::string start;
    if (options.isHeap) {
        start = std::format("heap: the {} parts the job moves, in rows left of the board", movable);
        lines.push_back(std::format("# Revision 1: the {}. Revision 2: the search's winner.", start));
        lines.push_back(StartLine(board, solvers::Heap(board, fixed.GetMovable()), start).dump());
    } else if (options.search.isScrambled) {
        start = std::format("scramble: the {} parts the job moves, somewhere random on the board (seed {})",
                            movable, options.search.seed);
        lines.push_back(std::format("# Revision 1: the {}. Revision 2: the search's winner.", start));
        lines.push_back(
            StartLine(board, solvers::Scramble(board, fixed.GetMovable(), options.search.seed), start)
                .dump());
    } else {
        lines.emplace_back("# Revision 1: the search's winner, from the board as shipped.");
    }
    lines.emplace_back(JobLine(board, job, std::format("place the {} parts the job moves", movable)).dump());
    lines.emplace_back(R"({"journal": {}})");
    return lines;
}

} // namespace perfboard::bench
