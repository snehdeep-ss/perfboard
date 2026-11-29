#include "perfboard/api/ProtoMapping.hpp"

#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/NaturalOrder.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

std::optional<kernel::Side> SideToKernel(const pb::Side side)
{
    switch (side) {
    case pb::SIDE_UNSPECIFIED:
        return kernel::Side::k_Unspecified;
    case pb::SIDE_TOP:
        return kernel::Side::k_Top;
    case pb::SIDE_BOTTOM:
        return kernel::Side::k_Bottom;
    default: // proto3 keeps numbers the enum doesn't define
        return std::nullopt;
    }
}

kicad::PointNm PointToKernel(const pb::Vec2& in)
{
    return {core::Nm(in.x_nm()), core::Nm(in.y_nm())};
}

// The item a supported op kind acts on, and that kind's field name; nullptr for any other kind.
std::pair<const pb::ItemRef*, std::string_view> ItemOf(const pb::Op& op)
{
    switch (op.kind_case()) {
    case pb::Op::kPlaceAt:
        return {&op.place_at().item(), "place_at"};
    case pb::Op::kRotate:
        return {&op.rotate().item(), "rotate"};
    case pb::Op::kFlip:
        return {&op.flip().item(), "flip"};
    case pb::Op::kLock:
        return {&op.lock().item(), "lock"};
    default:
        return {nullptr, ""};
    }
}

// The op's kind, or the problem with it. `where` names the op in messages ("ops[2]").
std::variant<kernel::OpKind, kernel::ErrorInfo> KindToKernel(const pb::Op& op, const std::string& where)
{
    if (op.kind_case() == pb::Op::KIND_NOT_SET) {
        return MakeErrorInfo(error_code::k_emptyOpKind, where + ": no op kind set",
                             "set one op kind, e.g. place_at, rotate, flip or lock");
    }
    const auto [item, kindName] = ItemOf(op);
    // A kind M3 doesn't do yet: the planner answers UNSUPPORTED_OP, as for the JSON reader.
    if (item == nullptr) {
        return kernel::UnsupportedOp{pb::Op::descriptor()->FindFieldByNumber(op.kind_case())->name()};
    }
    std::optional<kernel::ItemRef> ref = ToKernel(*item);
    if (!ref) {
        return MakeErrorInfo(error_code::k_emptyRef,
                             where + "." + std::string(kindName) + ".item: no reference set",
                             "set one of uuid, refdes, net, group or region");
    }
    switch (op.kind_case()) {
    case pb::Op::kPlaceAt: {
        const std::optional<kernel::Side> side = SideToKernel(op.place_at().side());
        if (!side) {
            return MakeErrorInfo(error_code::k_badEnum,
                                 where + ".place_at.side: " + std::to_string(op.place_at().side()) +
                                     " is not a Side value",
                                 "use SIDE_UNSPECIFIED (keep the side), SIDE_TOP or SIDE_BOTTOM");
        }
        return kernel::PlaceAt{*std::move(ref), PointToKernel(op.place_at().position()),
                               core::Ddeg(op.place_at().rotation_ddeg()), *side};
    }
    case pb::Op::kRotate:
        return kernel::Rotate{*std::move(ref), core::Ddeg(op.rotate().rotation_ddeg())};
    case pb::Op::kFlip:
        return kernel::Flip{*std::move(ref)};
    default: // kLock: ItemOf knows only these four kinds
        return kernel::Lock{*std::move(ref), op.lock().locked()};
    }
}

kernel::Source SourceToKernel(const pb::Source& in)
{
    return {in.kind(), in.title(), in.locator(), in.quote()};
}

pb::OpResult::Status StatusToProto(const kernel::OpResult::Status status)
{
    switch (status) {
    case kernel::OpResult::Status::k_Ok:
        return pb::OpResult::STATUS_OK;
    case kernel::OpResult::Status::k_Rejected:
        return pb::OpResult::STATUS_REJECTED;
    case kernel::OpResult::Status::k_Skipped:
        return pb::OpResult::STATUS_SKIPPED;
    }
    return pb::OpResult::STATUS_UNSPECIFIED;
}

} // namespace

std::variant<kernel::Transaction, kernel::ErrorInfo> ToKernel(const engine::v2::Transaction& in)
{
    kernel::Transaction out;
    out.branchId = in.branch().branch_id(); // session_id is checked by the service (M3-T5)
    if (in.has_expect_revision()) {
        out.expectRevision = in.expect_revision();
    }
    out.isAtomic = !in.allow_partial();
    out.isDryRun = in.dry_run();
    // The ratsnest is always updated (an unset proto bool can't be told from false): as in JsonCodec.
    out.checks = {true, in.checks().scoped_drc(), in.checks().refill_zones(), in.checks().render_thumbnail()};
    out.intent = in.intent();
    out.ops.reserve(static_cast<std::size_t>(in.ops_size()));
    for (int i = 0; i < in.ops_size(); ++i) {
        const pb::Op& op = in.ops(i);
        auto kind = KindToKernel(op, "ops[" + std::to_string(i) + "]");
        if (auto* error = std::get_if<kernel::ErrorInfo>(&kind)) {
            return std::move(*error);
        }
        kernel::Op converted{op.op_id(), op.rationale(), {}, std::get<kernel::OpKind>(std::move(kind))};
        converted.sources.reserve(static_cast<std::size_t>(op.sources_size()));
        for (const pb::Source& source : op.sources()) {
            converted.sources.push_back(SourceToKernel(source));
        }
        out.ops.push_back(std::move(converted));
    }
    return out;
}

std::optional<kernel::ItemRef> ToKernel(const engine::v2::ItemRef& in)
{
    using Kind = kernel::ItemRef::Kind;
    switch (in.ref_case()) {
    case pb::ItemRef::kUuid:
        return kernel::ItemRef{Kind::k_Uuid, in.uuid()};
    case pb::ItemRef::kRefdes:
        return kernel::ItemRef{Kind::k_Refdes, in.refdes()};
    case pb::ItemRef::kNet:
        return kernel::ItemRef{Kind::k_Net, in.net()};
    case pb::ItemRef::kGroup:
        return kernel::ItemRef{Kind::k_Group, in.group()};
    case pb::ItemRef::kRegion:
        return kernel::ItemRef{Kind::k_Region, in.region()};
    case pb::ItemRef::REF_NOT_SET:
        break;
    }
    return std::nullopt;
}

kernel::ErrorInfo MakeErrorInfo(const std::string_view code, std::string message, std::string hint)
{
    return {std::string(code), std::move(message), {}, std::move(hint)};
}

LoadRefusal ToLoadRefusal(const std::exception_ptr& caught)
{
    try {
        std::rethrow_exception(caught);
    } catch (const kicad::SharedPartIdsError& error) {
        return {true, MakeErrorInfo(kernel::error_code::k_sharedItemIds, error.what(),
                                    std::string(kicad::k_sharedIdsFix))};
    } catch (const core::EngineException& error) { // the file is there but isn't a board KiCad loads
        return {false, MakeErrorInfo(error_code::k_boardLoadFailed, error.what(),
                                     "check that the file is a KiCad board this KiCad version reads")};
    }
}

UndoCall ToKernel(const engine::v2::UndoRequest& in)
{
    const pb::CheckPolicy& checks = in.checks();
    return {in.to_revision(),
            in.intent(),
            {true, checks.scoped_drc(), checks.refill_zones(), checks.render_thumbnail()}};
}

engine::v2::PourAge ToProto(const kernel::PourAge& in)
{
    pb::PourAge out;
    out.set_has_pours(in.hasPours);
    out.set_stale(in.IsStale());
    out.set_filled_at_revision(in.filledAtRevision);
    out.set_stale_since_revision(in.hasPours ? in.staleSince.value_or(0) : 0);
    return out;
}

engine::v2::ItemRef ToProto(const kernel::ItemRef& in)
{
    pb::ItemRef out;
    switch (in.kind) {
    case kernel::ItemRef::Kind::k_Uuid:
        out.set_uuid(in.value);
        break;
    case kernel::ItemRef::Kind::k_Refdes:
        out.set_refdes(in.value);
        break;
    case kernel::ItemRef::Kind::k_Net:
        out.set_net(in.value);
        break;
    case kernel::ItemRef::Kind::k_Group:
        out.set_group(in.value);
        break;
    case kernel::ItemRef::Kind::k_Region:
        out.set_region(in.value);
        break;
    }
    return out;
}

engine::v2::ErrorInfo ToProto(const kernel::ErrorInfo& in)
{
    pb::ErrorInfo out;
    out.set_code(in.code);
    out.set_message(in.message);
    out.set_hint(in.hint);
    for (const kernel::ItemRef& ref : in.involved) {
        *out.add_involved() = ToProto(ref);
    }
    return out;
}

engine::v2::DesignMetrics ToProto(const kicad::BoardMetrics& in)
{
    pb::DesignMetrics out;
    // The proto field is int32; a board has far fewer than 2^31 unrouted connections.
    out.set_unrouted_connections(static_cast<std::int32_t>(in.unconnected));
    out.set_ratsnest_length_nm(in.ratsnestLength.GetValue());
    out.set_routed_length_nm(in.routedLength.GetValue()); // D1-T14
    out.set_via_count(static_cast<std::int32_t>(in.vias));
    return out; // drc_errors / drc_warnings stay unset: no DRC runs with an edit (M5)
}

engine::v2::ApplyResult ToProto(const kernel::ApplyResult& in)
{
    pb::ApplyResult out;
    out.set_new_revision(in.newRevision);
    out.set_committed(in.isCommitted);
    if (in.transactionError) {
        *out.mutable_transaction_error() = ToProto(*in.transactionError);
    }
    for (const kernel::OpResult& result : in.results) {
        pb::OpResult* converted = out.add_results();
        converted->set_op_id(result.opId);
        converted->set_status(StatusToProto(result.status));
        if (result.error) {
            *converted->mutable_error() = ToProto(*result.error);
        }
    }
    for (const std::string& refdes : in.modifiedRefdes) {
        out.mutable_diff()->add_modified(refdes);
    }
    *out.mutable_metrics() = ToProto(in.metrics);
    (*out.mutable_metrics_delta())["unrouted_connections"] = static_cast<double>(in.metricsDelta.unconnected);
    (*out.mutable_metrics_delta())["ratsnest_length_nm"] =
        static_cast<double>(in.metricsDelta.ratsnestLength.GetValue());
    for (const std::string& zone : in.staleZoneIds) {
        out.add_stale_zone_ids(zone);
    }
    out.set_nets_not_restored(in.netsNotRestored);
    out.set_duration_us(std::llround(in.durationMs * 1000.0));
    *out.mutable_pours() = ToProto(in.pours);
    *out.mutable_metrics()->mutable_pours() = ToProto(in.pours);
    if (in.refill) { // M5-T10
        pb::RefillReport& refill = *out.mutable_refill();
        refill.set_revision(in.refill->revision);
        // The proto fields are int32; a board has far fewer than 2^31 zones.
        refill.set_zones(static_cast<std::int32_t>(in.refill->zones));
        refill.set_zone_layers(static_cast<std::int32_t>(in.refill->zoneLayers));
        refill.set_zone_layers_changed(static_cast<std::int32_t>(in.refill->zoneLayersChanged));
        *refill.mutable_pours_before() = ToProto(in.refill->poursBefore);
        *refill.mutable_metrics_before() = ToProto(in.refill->metricsBefore);
        refill.set_duration_us(std::llround(in.refill->refillMs * 1000.0));
    }
    return out;
}

namespace {

using Violation = kicad::BoardInspector::DrcViolation;
using ItemKind = kicad::BoardInspector::ItemKind;

pb::DrcItem::Kind KindToProto(const ItemKind kind)
{
    switch (kind) {
    case ItemKind::k_Unknown:
        return pb::DrcItem::KIND_UNSPECIFIED;
    case ItemKind::k_Pad:
        return pb::DrcItem::KIND_PAD;
    case ItemKind::k_Track:
        return pb::DrcItem::KIND_TRACK;
    case ItemKind::k_ArcTrack:
        return pb::DrcItem::KIND_ARC_TRACK;
    case ItemKind::k_Via:
        return pb::DrcItem::KIND_VIA;
    case ItemKind::k_Zone:
        return pb::DrcItem::KIND_ZONE;
    case ItemKind::k_Teardrop:
        return pb::DrcItem::KIND_TEARDROP;
    case ItemKind::k_RuleArea:
        return pb::DrcItem::KIND_RULE_AREA;
    case ItemKind::k_Footprint:
        return pb::DrcItem::KIND_FOOTPRINT;
    case ItemKind::k_ReferenceText:
        return pb::DrcItem::KIND_REFERENCE_TEXT;
    case ItemKind::k_ValueText:
        return pb::DrcItem::KIND_VALUE_TEXT;
    case ItemKind::k_FootprintText:
        return pb::DrcItem::KIND_FOOTPRINT_TEXT;
    case ItemKind::k_BoardText:
        return pb::DrcItem::KIND_BOARD_TEXT;
    case ItemKind::k_GraphicShape:
        return pb::DrcItem::KIND_GRAPHIC_SHAPE;
    case ItemKind::k_BoardEdge:
        return pb::DrcItem::KIND_BOARD_EDGE;
    case ItemKind::k_Dimension:
        return pb::DrcItem::KIND_DIMENSION;
    case ItemKind::k_Other:
        return pb::DrcItem::KIND_OTHER;
    }
    return pb::DrcItem::KIND_UNSPECIFIED; // not reached: every kind is above
}

void FillFinding(pb::Finding& finding, const Violation& violation, std::string id, const bool areFillsStale)
{
    finding.set_id(std::move(id));
    finding.set_checker("drc");
    finding.set_type(violation.type);
    finding.set_severity(violation.isError ? pb::Finding::SEVERITY_ERROR : pb::Finding::SEVERITY_WARNING);
    finding.set_message(violation.message);
    // Every item (M5-T5), as a refdes when it is (part of) a part, else its KiCad ID; its net beside it.
    for (const kicad::BoardInspector::ViolationItem& item : violation.items) {
        if (!item.refdes.empty()) {
            finding.add_items()->set_refdes(item.refdes);
        } else {
            finding.add_items()->set_uuid(item.id);
        }
        finding.add_nets(item.net);
        pb::DrcItem& described = *finding.add_drc_items(); // B723
        described.set_kind(KindToProto(item.kind));
        described.set_description(item.description);
        described.set_locked(item.isLocked);
        described.set_fill_pending(item.isPour && areFillsStale);
    }
    finding.mutable_location()->set_x_nm(violation.xNm);
    finding.mutable_location()->set_y_nm(violation.yNm);
    finding.set_layer(violation.layer);
    finding.set_exclusion_comment(violation.exclusionComment);
}

void AddCount(pb::FindingCount& count, const Violation& violation)
{
    count.set_type(violation.type);
    if (violation.isError) {
        count.set_errors(count.errors() + 1);
    } else {
        count.set_warnings(count.warnings() + 1);
    }
}

bool IsBefore(const Violation* a, const Violation* b)
{
    return kicad::IsDrcOrderBefore(*a, *b);
}

// Adds sorted findings to `out`: the counted ones to `findings` and `counts` (with errors and warnings), or
// the excluded ones to `excluded_findings` and `excluded_counts`. At most `maxPerType` of each type (0 =
// all), the first ones; counts and ids ("drc-1", or "drc-excluded-1", ...) as if all were kept.
void AddFindings(const std::vector<const Violation*>& sorted, const std::int32_t maxPerType,
                 const bool areExcluded, const bool areFillsStale, pb::CheckReport& out)
{
    std::map<std::string, pb::FindingCount> counts; // sorted by type
    std::int32_t keptOfType = 0;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const Violation& violation = *sorted[i];
        keptOfType = i > 0 && sorted[i - 1]->type == violation.type ? keptOfType + 1 : 1;
        AddCount(counts[violation.type], violation);
        if (maxPerType > 0 && keptOfType > maxPerType) {
            continue;
        }
        FillFinding(areExcluded ? *out.add_excluded_findings() : *out.add_findings(), violation,
                    (areExcluded ? "drc-excluded-" : "drc-") + std::to_string(i + 1), areFillsStale);
    }
    for (const auto& [type, count] : counts) {
        *(areExcluded ? out.add_excluded_counts() : out.add_counts()) = count;
        if (!areExcluded) {
            out.set_errors(out.errors() + count.errors());
            out.set_warnings(out.warnings() + count.warnings());
        }
    }
}

} // namespace

engine::v2::Finding ToProto(const Violation& in, std::string id, const bool areFillsStale)
{
    pb::Finding out;
    FillFinding(out, in, std::move(id), areFillsStale);
    return out;
}

engine::v2::BoardLayer ToProto(const kicad::BoardInspector::BoardLayer& in)
{
    pb::BoardLayer out;
    out.set_number(in.number);
    out.set_name(in.name);
    out.set_is_copper(in.isCopper);
    out.set_is_used(in.isUsed);
    return out;
}

engine::v2::Box2 ToProto(const model::Box& in)
{
    pb::Box2 out;
    out.mutable_min()->set_x_nm(in.min.x.GetValue());
    out.mutable_min()->set_y_nm(in.min.y.GetValue());
    out.mutable_max()->set_x_nm(in.max.x.GetValue());
    out.mutable_max()->set_y_nm(in.max.y.GetValue());
    return out;
}

engine::v2::BoardHashes ToProto(const kicad::BoardHashes& in)
{
    pb::BoardHashes out;
    out.set_fingerprint(in.fingerprint.hash);
    out.set_text_bytes(in.fingerprint.textBytes);
    out.set_sha256(in.sha256);
    return out;
}

namespace {

pb::SharedIdItem::Kind KindToProto(const kicad::SharedIdItem::Kind in)
{
    switch (in) {
    case kicad::SharedIdItem::Kind::k_Footprint:
        return pb::SharedIdItem::KIND_PART;
    case kicad::SharedIdItem::Kind::k_Track:
        return pb::SharedIdItem::KIND_TRACK;
    case kicad::SharedIdItem::Kind::k_Arc:
        return pb::SharedIdItem::KIND_ARC;
    case kicad::SharedIdItem::Kind::k_Via:
        return pb::SharedIdItem::KIND_VIA;
    }
    return pb::SharedIdItem::KIND_UNSPECIFIED; // not reached: every kind is handled above
}

} // namespace

engine::v2::OpenFacts ToProto(const kicad::OpenFacts& in, const model::Board& board)
{
    pb::OpenFacts out;
    out.set_project_file(in.projectFile);
    out.set_rules_file(in.rulesFile);
    out.set_is_rules_file_read(in.isRulesFileRead);
    for (const kicad::PairLengthRule& rule : in.pairLengthRules) {
        pb::PairLengthRule& added = *out.add_pair_length_rules();
        added.set_source(rule.source == kicad::PairLengthRule::Source::k_NetClass
                             ? pb::PairLengthRule::SOURCE_NET_CLASS
                             : pb::PairLengthRule::SOURCE_RULES_FILE);
        added.set_name(rule.name);
        added.mutable_kinds()->Add(rule.kinds.begin(), rule.kinds.end());
        added.set_diff_pair_width_nm(rule.diffPairWidthNm);
        added.set_diff_pair_gap_nm(rule.diffPairGapNm);
        added.set_tuning_profile(rule.tuningProfile);
        added.mutable_pairs()->Add(rule.pairs.begin(), rule.pairs.end());
    }
    std::vector<pb::GridPart> parts;
    for (const kicad::GridPart& part : in.gridParts) {
        pb::GridPart& added = parts.emplace_back();
        const std::optional<model::PartIndex> index = board.FindPart(part.partId);
        added.set_part(index ? board.GetDesignConst().partNames[index->value] : part.partId);
        added.set_pads(part.pads);
        added.set_pads_under(part.under.pads);
        added.set_nets_under(part.under.nets);
    }
    std::ranges::sort(parts, [](const pb::GridPart& a, const pb::GridPart& b) {
        return core::NaturalLess(a.part(), b.part());
    });
    out.mutable_grid_parts()->Add(parts.begin(), parts.end());
    for (const kicad::PourOrder& order : in.pourOrders) {
        pb::PourTie& added = *out.add_pour_ties();
        added.set_first_net(order.firstNet);
        added.set_second_net(order.secondNet);
        added.set_layer(order.layer);
    }
    for (const kicad::SharedIdItem& item : in.sharedIdItems) {
        pb::SharedIdItem& added = *out.add_shared_id_items();
        added.set_kind(KindToProto(item.kind));
        added.set_id(item.id);
        added.set_name(item.name);
        added.set_is_zero_id(item.isZeroId);
    }
    return out;
}

engine::v2::OpenFacts OpenFactsNotRead(const std::string& why)
{
    pb::OpenFacts out;
    pb::ErrorInfo& error = *out.mutable_read_error();
    error.set_code(std::string(error_code::k_openFactsFailed));
    error.set_message("the facts of the board at open could not be read: " + why);
    error.set_hint("the board is open; treat it as outside what perfboard is made for");
    return out;
}

engine::v2::CheckReport ToProto(const kicad::BoardInspector::DrcResult& in,
                                const std::int32_t maxFindingsPerType, const bool areFillsStale)
{
    std::vector<const Violation*> counted;
    std::vector<const Violation*> excluded;
    counted.reserve(in.violations.size());
    for (const Violation& violation : in.violations) {
        if (violation.uncheckedLibrary.empty()) { // a part not checked isn't a finding (M5-T6)
            (violation.isExcluded ? excluded : counted).push_back(&violation);
        }
    }
    std::ranges::sort(counted, IsBefore);
    std::ranges::sort(excluded, IsBefore);

    pb::CheckReport out;
    AddFindings(counted, maxFindingsPerType, /* areExcluded */ false, areFillsStale, out);
    AddFindings(excluded, maxFindingsPerType, /* areExcluded */ true, areFillsStale, out);
    std::vector<std::string> skipped; // M5-T6: the library checks, when they couldn't check every part
    if (!in.librariesNotChecked.empty()) {
        skipped.assign(k_libraryDrcTypes.begin(), k_libraryDrcTypes.end());
    }
    std::vector<std::string> disabled = in.ignoredTypes;
    disabled.insert(disabled.end(), skipped.begin(), skipped.end());
    std::ranges::sort(disabled);
    disabled.erase(std::unique(disabled.begin(), disabled.end()), disabled.end());
    for (const std::string& type : disabled) {
        out.add_disabled_rules(type);
    }
    for (const std::string& type : in.ignoredTypes) {
        out.add_board_disabled_rules(type);
    }
    for (std::string& type : skipped) {
        out.add_engine_skipped_rules(std::move(type));
    }
    for (const std::string& type : in.cappedTypes) {
        out.add_capped_types(type);
    }
    for (const kicad::BoardInspector::LibraryNotChecked& library : in.librariesNotChecked) {
        pb::LibraryNotChecked& added = *out.add_libraries_not_checked();
        added.set_library(library.library);
        added.set_reason(library.reason);
        added.set_parts(static_cast<std::int32_t>(library.parts));
    }
    out.set_duration_us(std::llround(in.durationMs * 1000.0));
    return out;
}

} // namespace perfboard::api
