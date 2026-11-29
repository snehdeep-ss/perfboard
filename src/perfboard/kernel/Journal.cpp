#include "perfboard/kernel/Journal.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kernel/RouteRequest.hpp"

#include <algorithm>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>

namespace perfboard::kernel {

namespace {

// Bytes of footprint snapshots; adds their IDs and texts to `bytes` too.
std::size_t SnapshotBytes(const std::vector<kicad::FootprintSnapshot>& snapshots, EntryBytes& bytes)
{
    std::size_t total = 0;
    for (const kicad::FootprintSnapshot& snapshot : snapshots) {
        total += sizeof(snapshot) + snapshot.id.size();
        bytes.ids += snapshot.id.size();
        for (const kicad::TextSnapshot& text : snapshot.texts) {
            const std::size_t textBytes = sizeof(text) + text.id.size();
            total += textBytes;
            bytes.texts += textBytes;
            bytes.ids += text.id.size();
        }
    }
    return total;
}

std::size_t OpBytes(const JournalOp& applied)
{
    const Op& op = applied.op;
    std::size_t total = sizeof(applied) + op.opId.size() + op.rationale.size() + applied.footprintId.size();
    for (const Source& source : op.sources) {
        total += sizeof(source) + source.kind.size() + source.title.size() + source.locator.size() +
                 source.quote.size();
    }
    std::visit(
        [&total](const auto& kind) {
            if constexpr (requires { kind.item; }) {
                total += kind.item.value.size();
            } else {
                total += kind.kind.size(); // UnsupportedOp (never journaled; counted for completeness)
            }
        },
        op.kind);
    return total;
}

std::size_t StringsBytes(const std::vector<std::string>& texts)
{
    std::size_t total = 0;
    for (const std::string& text : texts) {
        total += sizeof(std::string) + text.size();
    }
    return total;
}

std::size_t DigestsBytes(const std::vector<kicad::ZoneLayerDigest>& digests)
{
    std::size_t total = 0;
    for (const kicad::ZoneLayerDigest& digest : digests) {
        total += sizeof(digest) + digest.zoneId.size();
    }
    return total;
}

// A routing record's plain lists besides its items (L1-F2: the tracks' order alone is one ID a track): the
// tracks' order, the fills' hashes, every pad's and via's zone override, the nets KiCad changed and the
// groups' members.
std::size_t RecordListsBytes(const kicad::RoutingRecord& record)
{
    std::size_t total = StringsBytes(record.trackOrderBefore) + DigestsBytes(record.fillDigestsBefore) +
                        DigestsBytes(record.fillDigestsAfter);
    for (const kicad::ZoneOverrideRecord& saved : record.zoneOverridesBefore) {
        total += sizeof(saved) + saved.itemId.size();
    }
    for (const kicad::NetChange& change : record.netChanges) {
        total += sizeof(change) + change.itemId.size();
    }
    for (const kicad::GeneratorMembership& members : record.generatorMembersBefore) {
        total += sizeof(members) + members.generatorId.size() + StringsBytes(members.memberIds);
    }
    return total;
}

std::size_t RoutingBytes(const RoutingStep& step, EntryBytes& bytes)
{
    std::size_t total = sizeof(step) + step.summary.textsSha256.size() +
                        step.summary.fillDigestsAfter.size() * sizeof(kicad::ZoneLayerDigest);
    for (const std::vector<std::string>* ids : {&step.summary.createdIds, &step.summary.removedIds}) {
        for (const std::string& id : *ids) {
            total += sizeof(std::string) + id.size();
            bytes.ids += id.size();
        }
    }
    if (step.record) {
        total += step.record->fillsBeforeBytes + RecordListsBytes(*step.record);
        for (const std::vector<kicad::RoutingItem>* items : {&step.record->created, &step.record->removed}) {
            for (const kicad::RoutingItem& item : *items) {
                total += sizeof(item) + item.id.size() + item.text.size();
            }
        }
    }
    return total;
}

// Adds the undo steps' bytes to `bytes`: a placement record's to `before`, a routing step's to `routing`.
void AddStepBytes(const std::vector<UndoStep>& steps, EntryBytes& bytes)
{
    for (const UndoStep& step : steps) {
        if (const auto* record = std::get_if<kicad::UndoRecord>(&step)) {
            bytes.before += SnapshotBytes(record->footprints, bytes) + record->partFillsBytes;
            for (const kicad::NetChange& change : record->netChanges) {
                bytes.before += sizeof(change) + change.itemId.size();
                bytes.ids += change.itemId.size();
            }
        } else {
            bytes.routing += RoutingBytes(std::get<RoutingStep>(step), bytes);
        }
    }
}

std::size_t RouterBytes(const JournalEntry& entry)
{
    const kicad::RouterRun& run = entry.router;
    std::size_t total = entry.session.size() + run.router.size() + run.version.size() +
                        run.binarySha256.size() + run.dsnSha256.size() + run.outputSha256.size();
    for (const std::vector<std::string>* texts : {&run.arguments, &run.dsnEdits}) {
        for (const std::string& text : *texts) {
            total += sizeof(std::string) + text.size();
        }
    }
    total += run.allowedLayers.size() * sizeof(std::int32_t);
    for (const kicad::TrackData& track : entry.tracks) {
        total += sizeof(kicad::TrackData) + track.net.size();
    }
    return total;
}

// Placement records merged as UndoPath says: `records` in the order they would be applied (newest first),
// each footprint and net item once, as the OLDEST record has it, in order of first appearance from the
// oldest.
kicad::UndoRecord MergePlacements(const std::vector<const kicad::UndoRecord*>& records)
{
    // Footprints are restored in list order, so a later copy would win: keeping only the oldest is needed.
    // Nets are set newest first, so the oldest wins anyway; keeping one per item keeps records small (listing
    // every change made each undo's record, and every later path, grow with the whole history). Only
    // membership is asked (order comes from the records), so a hash set can't change the result.
    kicad::UndoRecord merged;
    std::unordered_set<std::string_view> seenFootprints; // views into the records, which outlive the call
    std::unordered_set<std::string_view> seenNetItems;
    for (const kicad::UndoRecord* record : std::views::reverse(records)) {
        for (const kicad::FootprintSnapshot& before : record->footprints) {
            if (seenFootprints.insert(before.id).second) {
                merged.footprints.push_back(before);
            }
        }
        for (const kicad::NetChange& change : record->netChanges) {
            if (seenNetItems.insert(change.itemId).second) {
                merged.netChanges.push_back(change);
            }
        }
        // B477: every saved part fill, oldest first; a zone saved twice gets the oldest save when put back,
        // as a footprint gets its oldest snapshot. A save shared by two records (copies of one) is kept and
        // counted once.
        const bool isNew = std::ranges::none_of(record->partFills, [&merged](const auto& save) {
            return save != nullptr && std::ranges::find(merged.partFills, save) != merged.partFills.end();
        });
        if (isNew) {
            merged.partFills.insert(merged.partFills.end(), record->partFills.begin(),
                                    record->partFills.end());
            merged.partFillsBytes += record->partFillsBytes;
        }
    }
    return merged;
}

// A refill's Decision: what it filled (M5-T10).
std::string RefillRationale(const JournalEntry& entry)
{
    std::size_t layers = 0;
    for (const UndoStep& step : entry.undo) {
        if (const auto* routing = std::get_if<RoutingStep>(&step)) {
            layers += routing->summary.fillDigestsAfter.size();
        }
    }
    return "refilled every copper pour (" + std::to_string(layers) + " zone layers with copper after)";
}

} // namespace

EntryBytes MeasureEntry(const JournalEntry& entry)
{
    EntryBytes bytes;
    AddStepBytes(entry.undo, bytes);
    bytes.routing += RouterBytes(entry);
    bytes.after = SnapshotBytes(entry.after, bytes);
    for (const JournalOp& applied : entry.ops) {
        bytes.ops += OpBytes(applied);
        bytes.ids += applied.footprintId.size();
    }
    bytes.other = sizeof(entry) + entry.intent.size();
    return bytes;
}

std::size_t MeasureSteps(const std::vector<UndoStep>& steps)
{
    EntryBytes bytes;
    AddStepBytes(steps, bytes);
    return bytes.before + bytes.routing;
}

std::uint64_t Journal::Append(JournalEntry entry)
{
    const std::uint64_t revision = GetHeadRevision() + 1;
    PB_ASSERT_ALWAYS(entry.kind != JournalEntry::Kind::k_Undo || entry.undoneToRevision < revision,
                     "Journal::Append: an undo must bring back an existing revision");
    entry.revision = revision;
    const std::size_t bytes = MeasureEntry(entry).Total();
    m_entries.push_back(std::move(entry));
    m_bytes += bytes; // after the push: a failed push leaves the count right
    return revision;
}

core::Result<std::vector<UndoStep>> Journal::UndoPath(const std::uint64_t toRevision) const
{
    if (toRevision > GetHeadRevision()) {
        return core::Result<std::vector<UndoStep>>::FromError(core::ErrorCode::k_OutOfRange);
    }
    // The entries after `toRevision`, newest first: m_entries[head - 1 .. toRevision].
    const auto later = std::span(m_entries).subspan(static_cast<std::size_t>(toRevision));
    std::vector<UndoStep> path;
    std::vector<const kicad::UndoRecord*> placements; // the run of placement steps not merged yet
    const auto mergeRun = [&path, &placements] {
        if (!placements.empty()) {
            path.emplace_back(MergePlacements(placements));
            placements.clear();
        }
    };
    for (const JournalEntry& entry : std::views::reverse(later)) {
        for (const UndoStep& step : entry.undo) {
            if (const auto* record = std::get_if<kicad::UndoRecord>(&step)) {
                placements.push_back(record);
            } else {
                mergeRun();
                path.push_back(step);
            }
        }
    }
    mergeRun();
    return core::Result<std::vector<UndoStep>>::FromValue(std::move(path));
}

std::vector<Decision> Journal::ToDecisions() const
{
    std::vector<Decision> decisions;
    for (const JournalEntry& entry : m_entries) {
        switch (entry.kind) {
        case JournalEntry::Kind::k_Apply:
            for (const JournalOp& applied : entry.ops) {
                decisions.push_back({entry.revision,
                                     entry.intent,
                                     applied.op.rationale,
                                     applied.op.sources,
                                     {{ItemRef::Kind::k_Uuid, applied.footprintId}}});
            }
            break;
        case JournalEntry::Kind::k_Undo: {
            Decision undo{entry.revision,
                          entry.intent,
                          "undo to revision " + std::to_string(entry.undoneToRevision),
                          {},
                          {}};
            for (const UndoStep& step : entry.undo) {
                if (const auto* record = std::get_if<kicad::UndoRecord>(&step)) {
                    for (const kicad::FootprintSnapshot& footprint : record->footprints) {
                        undo.items.push_back({ItemRef::Kind::k_Uuid, footprint.id});
                    }
                }
            }
            decisions.push_back(std::move(undo));
            break;
        }
        case JournalEntry::Kind::k_Route:
            decisions.push_back(
                {entry.revision,
                 entry.intent,
                 "routed by " + entry.router.router + " " + entry.router.version +
                     (entry.router.router == k_loomName ? " (tracks sha256 " : " (session sha256 ") +
                     entry.router.outputSha256 + ")",
                 {},
                 {}});
            break;
        case JournalEntry::Kind::k_Refill:
            decisions.push_back({entry.revision, entry.intent, RefillRationale(entry), {}, {}});
            break;
        }
    }
    return decisions;
}

} // namespace perfboard::kernel
