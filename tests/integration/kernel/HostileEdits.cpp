// License: GPL-3.0-or-later (links KiCad).

#include "HostileEdits.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Design.hpp"
#include "perfboard/model/Geometry.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::oracle {

namespace {

constexpr std::int64_t k_triesPerKind = 6;           // parts tried before a kind is passed over
constexpr std::int64_t k_pointTries = 8;             // points tried inside a keepout's box
constexpr std::int64_t k_marginNm = core::k_nmPerMm; // how far past the edge a part off the board lies
constexpr std::int64_t k_flipNudgeNm = core::k_nmPerMm;
constexpr std::int64_t k_tieOffsetNm = core::k_nmPerMm / 2;
constexpr std::int32_t k_ddeg45 = 450;
constexpr std::int32_t k_oddStepDdeg = 7; // off a 45-degree step

bool IsNetTie(const std::string& libraryId)
{
    std::string lower;
    lower.reserve(libraryId.size());
    for (const char c : libraryId) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return lower.find("nettie") != std::string::npos || lower.find("net_tie") != std::string::npos;
}

std::optional<model::PartIndex> PartOf(const kernel::Session& session, const kicad::FootprintInfo& part)
{
    return session.GetModelConst().FindPart(part.id);
}

bool IsTie(const kernel::Session& session, const kicad::FootprintInfo& part)
{
    const std::optional<model::PartIndex> index = PartOf(session, part);
    const std::vector<std::string>& libraryIds = session.GetModelConst().GetDesignConst().partLibIds;
    return index && index->value < libraryIds.size() && IsNetTie(libraryIds[index->value]);
}

// A keepout of the board's: a rule area that forbids something (not a placement area).
bool IsKeepout(const model::RuleArea& area)
{
    return !area.isPlacementArea &&
           (area.noFootprints || area.noPads || area.noTracks || area.noVias || area.noZoneFills);
}

kernel::PlaceAt At(const kicad::FootprintInfo& part, const kicad::PointNm position, const core::Ddeg angle,
                   const kernel::Side side = kernel::Side::k_Unspecified)
{
    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
    place.position = position;
    place.rotation = angle;
    place.side = side;
    return place;
}

bool IsPourOnly(const model::RuleArea& area)
{
    return area.noZoneFills && !area.noFootprints && !area.noPads && !area.noTracks && !area.noVias;
}

} // namespace

std::int64_t HostileMaker::CountKeepouts(const kernel::Session& session)
{
    return std::ranges::count_if(session.GetModelConst().GetDesignConst().ruleAreas, IsKeepout);
}

std::int64_t HostileMaker::CountPourOnlyKeepouts(const kernel::Session& session)
{
    return std::ranges::count_if(
        session.GetModelConst().GetDesignConst().ruleAreas,
        [](const model::RuleArea& area) { return IsKeepout(area) && IsPourOnly(area); });
}

std::string_view HostileKindName(const HostileKind kind) noexcept
{
    switch (kind) {
    case HostileKind::k_OntoPart:
        return "onto_part";
    case HostileKind::k_AcrossEdge:
        return "across_edge";
    case HostileKind::k_OffBoard:
        return "off_board";
    case HostileKind::k_IntoKeepout:
        return "into_keepout";
    case HostileKind::k_PadOnVia:
        return "pad_on_via";
    case HostileKind::k_OddAngle:
        return "odd_angle";
    case HostileKind::k_FlipOddAngle:
        return "flip_odd_angle";
    case HostileKind::k_NetTie:
        return "net_tie";
    }
    return "?";
}

HostileMaker::HostileMaker(kernel::Session& session, const std::uint64_t seed) : m_generator(seed)
{
    const kicad::BoardEditor editor(session.GetBoardForTests());
    try {
        for (kicad::TrackData& track : editor.ListTracks()) {
            if (track.kind == kicad::TrackKind::k_Via) {
                m_vias.push_back(std::move(track));
            }
        }
    } catch (const core::EngineException& error) {
        // Only ListTracks' refusal of an item plain data can't hold (a blind via, one that leaves out its
        // copper on unused layers, ...): no via is known, so pad_on_via is passed over on this board. On the
        // ListTracks path k_OutOfRange is that refusal alone (BoardEditorTracks.cpp, ToTrackData); the other
        // k_OutOfRange refusals there are ImportTracks'.
        if (error.GetCode() != core::ErrorCode::k_OutOfRange) {
            throw;
        }
        m_vias.clear();
        m_areViasUnreadable = true;
    }
}

std::int64_t HostileMaker::Between(const std::int64_t low, const std::int64_t high)
{
    const auto span = static_cast<std::uint64_t>(high - low + 1);
    return low + static_cast<std::int64_t>(m_generator() % span);
}

core::Ddeg HostileMaker::OddAngle()
{
    auto angle = static_cast<std::int32_t>(Between(-1799, 1800));
    if (angle % k_ddeg45 == 0) {
        angle += k_oddStepDdeg;
    }
    return core::Ddeg{angle};
}

std::optional<kernel::PlaceAt> HostileMaker::OntoEdge(const kernel::Session& session,
                                                      const kicad::FootprintInfo& part, const bool isOutside)
{
    const std::optional<model::Box> outline = session.GetModelConst().GetOutlineBox();
    if (!outline) {
        return std::nullopt;
    }
    const core::Nm out{isOutside ? part.reach.GetValue() + k_marginNm : 0};
    const core::Nm alongX{Between(outline->min.x.GetValue(), outline->max.x.GetValue())};
    const core::Nm alongY{Between(outline->min.y.GetValue(), outline->max.y.GetValue())};
    kicad::PointNm anchor;
    switch (Between(0, 3)) {
    case 0:
        anchor = {.x = outline->min.x - out, .y = alongY};
        break;
    case 1:
        anchor = {.x = outline->max.x + out, .y = alongY};
        break;
    case 2:
        anchor = {.x = alongX, .y = outline->min.y - out};
        break;
    default:
        anchor = {.x = alongX, .y = outline->max.y + out};
        break;
    }
    return At(part, anchor, part.placement.angle);
}

std::optional<kernel::PlaceAt> HostileMaker::IntoKeepout(const kernel::Session& session,
                                                         const kicad::FootprintInfo& part)
{
    std::vector<const model::RuleArea*> keepouts;
    for (const model::RuleArea& area : session.GetModelConst().GetDesignConst().ruleAreas) {
        if (IsKeepout(area)) {
            keepouts.push_back(&area);
        }
    }
    if (keepouts.empty()) {
        return std::nullopt;
    }
    const model::RuleArea& area =
        *keepouts[static_cast<std::size_t>(Between(0, static_cast<std::int64_t>(keepouts.size()) - 1))];
    model::Point point{.x = core::Nm{(area.box.min.x.GetValue() + area.box.max.x.GetValue()) / 2},
                       .y = core::Nm{(area.box.min.y.GetValue() + area.box.max.y.GetValue()) / 2}};
    bool isInside = false;
    for (std::int64_t i = 0; i < k_pointTries && !isInside; ++i) {
        const model::Point tried{.x = core::Nm{Between(area.box.min.x.GetValue(), area.box.max.x.GetValue())},
                                 .y =
                                     core::Nm{Between(area.box.min.y.GetValue(), area.box.max.y.GetValue())}};
        if (model::IsInside(area, tried)) {
            point = tried;
            isInside = true;
        }
    }
    // An odd (L-shaped) keepout where no random point fell inside: its box's centre, which may lie outside
    // it; counted, so the report says how many such anchors weren't truly in the keepout.
    if (!isInside && !model::IsInside(area, point)) {
        ++m_anchorsOutside;
    }
    return At(part, {.x = point.x, .y = point.y}, part.placement.angle);
}

std::optional<kernel::PlaceAt> HostileMaker::PadOnVia(const kernel::Session& session,
                                                      const kicad::FootprintInfo& part)
{
    const model::Board& model = session.GetModelConst();
    const std::optional<model::PartIndex> index = PartOf(session, part);
    if (!index || model.GetPadCount(*index) == 0) {
        return std::nullopt;
    }
    std::set<std::string> nets;
    for (const std::uint32_t net : model.GetPartNets(*index)) {
        nets.insert(model.GetDesignConst().netNames[net]);
    }
    std::vector<const kicad::TrackData*> others;
    for (const kicad::TrackData& via : m_vias) {
        if (!nets.contains(via.net)) {
            others.push_back(&via);
        }
    }
    if (others.empty()) {
        return std::nullopt;
    }
    const kicad::TrackData& via =
        *others[static_cast<std::size_t>(Between(0, static_cast<std::int64_t>(others.size()) - 1))];
    const model::Point pad = model.GetBoardPosition(model.GetFirstPad(*index));
    const kicad::PointNm anchor{.x = part.placement.anchor.x + (via.start.x - pad.x),
                                .y = part.placement.anchor.y + (via.start.y - pad.y)};
    return At(part, anchor, part.placement.angle);
}

std::optional<kernel::PlaceAt> HostileMaker::MakeOp(const HostileKind kind, const kernel::Session& session,
                                                    const kicad::FootprintInfo& part,
                                                    const std::vector<kicad::FootprintInfo>& movable)
{
    const auto other = [&]() -> const kicad::FootprintInfo& {
        return movable[static_cast<std::size_t>(Between(0, static_cast<std::int64_t>(movable.size()) - 1))];
    };
    const kicad::PointNm anchor = part.placement.anchor;
    switch (kind) {
    case HostileKind::k_OntoPart:
        return At(part, other().placement.anchor, part.placement.angle);
    case HostileKind::k_AcrossEdge:
        return OntoEdge(session, part, false);
    case HostileKind::k_OffBoard:
        return OntoEdge(session, part, true);
    case HostileKind::k_IntoKeepout:
        return IntoKeepout(session, part);
    case HostileKind::k_PadOnVia:
        return PadOnVia(session, part);
    case HostileKind::k_OddAngle:
        return At(part, anchor, OddAngle());
    case HostileKind::k_FlipOddAngle: {
        const kicad::PointNm nudged{.x = anchor.x + core::Nm{Between(-k_flipNudgeNm, k_flipNudgeNm)},
                                    .y = anchor.y + core::Nm{Between(-k_flipNudgeNm, k_flipNudgeNm)}};
        return At(part, nudged, OddAngle(),
                  part.placement.isOnBottom ? kernel::Side::k_Top : kernel::Side::k_Bottom);
    }
    case HostileKind::k_NetTie: {
        const kicad::PointNm target = other().placement.anchor;
        return At(part,
                  {.x = target.x + core::Nm{Between(-k_tieOffsetNm, k_tieOffsetNm)},
                   .y = target.y + core::Nm{Between(-k_tieOffsetNm, k_tieOffsetNm)}},
                  part.placement.angle);
    }
    }
    return std::nullopt;
}

std::optional<Edit> HostileMaker::Next(const kernel::Session& session, EditMaker& maker)
{
    const std::vector<kicad::FootprintInfo> movable = MovableParts(session);
    std::vector<kicad::FootprintInfo> ties;
    std::ranges::copy_if(movable, std::back_inserter(ties),
                         [&session](const kicad::FootprintInfo& part) { return IsTie(session, part); });
    for (std::size_t turn = 0; turn < k_hostileKinds.size(); ++turn) {
        const std::size_t at = (m_next + turn) % k_hostileKinds.size();
        const HostileKind kind = k_hostileKinds.at(at);
        const std::string name(HostileKindName(kind));
        const std::vector<kicad::FootprintInfo>& from = kind == HostileKind::k_NetTie ? ties : movable;
        for (std::int64_t attempt = 0; attempt < k_triesPerKind && !from.empty(); ++attempt) {
            const kicad::FootprintInfo& part =
                from[static_cast<std::size_t>(Between(0, static_cast<std::int64_t>(from.size()) - 1))];
            std::optional<kernel::PlaceAt> op = MakeOp(kind, session, part, movable);
            if (!op) {
                continue;
            }
            Edit edit;
            edit.kind = EditKind::k_Hostile;
            edit.label = name;
            edit.parts.push_back({.footprintId = part.id, .refdes = part.refdes});
            edit.transaction.intent = "oracle: hostile " + name;
            edit.transaction.ops.push_back(
                {.opId = "edit", .rationale = {}, .sources = {}, .kind = std::move(*op)});
            if (IsAccepted(session, edit.transaction)) {
                m_next = (at + 1) % k_hostileKinds.size();
                ++m_made[name];
                return maker.Remember(session, std::move(edit));
            }
        }
        ++m_skipped[name];
    }
    return std::nullopt;
}

} // namespace perfboard::oracle
