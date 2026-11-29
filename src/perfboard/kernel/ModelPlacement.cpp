#include "perfboard/kernel/ModelPlacement.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <variant>
#include <vector>

namespace perfboard::kernel {

namespace {

// Compared with the angle folded, as the op sets it: a target at 360° for a part at 0° is no change.
bool Differs(const model::Board& model, const PartTarget& target)
{
    const model::SearchPose folded{target.pose.anchor, model::NormalizeDdeg(target.pose.angle)};
    return model.GetPose(target.part) != folded || model.IsBottom(target.part) != target.isBottom;
}

// The part by its unique name, as the views name it; by its ID if the name doesn't lead back to it (a refdes
// with "@" that two parts share can equal another part's name, and a name can be too long to look up).
ItemRef NameOf(const model::Board& model, const model::PartIndex part)
{
    const model::Design& design = model.GetDesignConst();
    const ItemRef named{ItemRef::Kind::k_Refdes, design.partNames[part.value]};
    const std::variant<model::PartIndex, ErrorInfo> found = ResolvePart(named, model);
    const auto* index = std::get_if<model::PartIndex>(&found);
    return index != nullptr && *index == part ? named
                                              : ItemRef{ItemRef::Kind::k_Uuid, design.partIds[part.value]};
}

Op PlaceOp(const model::Board& model, const PartTarget& target)
{
    const std::string& id = model.GetDesignConst().partIds[target.part.value];
    PlaceAt place;
    place.item = NameOf(model, target.part);
    place.position = {target.pose.anchor.x, target.pose.anchor.y};
    place.rotation = model::NormalizeDdeg(target.pose.angle);
    place.side = target.isBottom ? Side::k_Bottom : Side::k_Top;
    return {"model:" + id, {}, {}, place};
}

} // namespace

Transaction MakePlacementTransaction(const model::Board& model, const std::span<const PartTarget> targets,
                                     const std::string& intent)
{
    std::vector<const PartTarget*> ordered;
    ordered.reserve(targets.size());
    for (const PartTarget& target : targets) {
        PB_ASSERT_ALWAYS(target.part.value < model.PartCount(), "MakePlacementTransaction: no such part");
        ordered.push_back(&target);
    }
    std::ranges::sort(ordered, {}, [](const PartTarget* target) { return target->part.value; });
    PB_ASSERT_ALWAYS(std::ranges::adjacent_find(
                         ordered, {}, [](const PartTarget* target) { return target->part.value; }) ==
                         ordered.end(),
                     "MakePlacementTransaction: a part has two targets");

    Transaction transaction;
    transaction.intent = intent;
    for (const PartTarget* target : ordered) {
        if (Differs(model, *target)) {
            transaction.ops.push_back(PlaceOp(model, *target));
        }
    }
    return transaction;
}

} // namespace perfboard::kernel
