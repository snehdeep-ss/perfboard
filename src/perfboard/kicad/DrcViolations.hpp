// DrcViolations: one finding of KiCad's DRC as our plain BoardInspector::DrcViolation (M5-T5): its items, its
// severity and whether the board excludes it, each worked out as KiCad does. Since M5-T7a also the one way
// both DRCs take their findings (CollectingHandler, AddViolations): the full DRC (BoardInspector) and the
// scoped DRC (ScopedDrc) give the same finding the same severity, exclusion, names and counts.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardInspector.hpp"

#include <board_design_settings.h> // SEVERITY, and the settings FindingSeverity reads
#include <cstdint>
#include <map>
#include <math/vector2d.h>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class BOARD;
class BOARD_ITEM; // NOLINT(readability-identifier-naming): KiCad's class name
class DRC_ENGINE; // NOLINT(readability-identifier-naming): KiCad's class name
class DRC_ITEM;   // NOLINT(readability-identifier-naming): KiCad's class name
class ZONE;       // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad {

// A finding's severity as KiCad's marker gives it before any exclusion (PCB_MARKER::GetSeverity): the two
// generic codes their own, else the broken rule's own when that rule sets one, else the board's for the code.
// RPT_SEVERITY_EXCLUSION when a rule sets that. Safe on KiCad's DRC threads.
[[nodiscard]] SEVERITY FindingSeverity(const DRC_ITEM& item, const BOARD_DESIGN_SETTINGS& settings);

// The board's DRC exclusions.
struct DrcExclusions
{
    std::map<std::string, std::string> commentByKey; // KiCad's key (DRC_EXCLUSION::GetSortKey) -> the comment
    std::set<int> codes; // their DRC codes: a finding of another code needs no key made, so it costs nothing
};

// The exclusions as kicad-cli collects them before its check (BOARD::RecordDRCExclusions): the board's
// excluded markers, which loading made from the project's list (BOARD_LOADER: only those whose items the
// board has). Reads only.
[[nodiscard]] DrcExclusions ReadExclusions(const BOARD& board);

// The comment of the exclusion that matches this finding, if one does, found as kicad-cli finds it: a marker
// for the finding (its violation handler, pcbnew_jobs_handler.cpp), then BOARD::ResolveDRCExclusions. KiCad's
// key holds the marker's exact place, its items in KiCad's order and, for a few types, its layer. The marker
// is never added to the board. Call it on the board's own thread (it stops new KiCad IDs being drawn there
// for its own few lines).
[[nodiscard]] std::optional<std::string> FindExclusion(const DrcExclusions& exclusions,
                                                       const std::shared_ptr<DRC_ITEM>& item,
                                                       const VECTOR2I& pos, int layer);

// What the violation handler keeps of one finding, read after the checks on the board's thread.
struct ReportedFinding
{
    std::shared_ptr<DRC_ITEM> item;
    VECTOR2I pos;
    int layer = -1;
    SEVERITY severity = RPT_SEVERITY_UNDEFINED; // FindingSeverity's
};

// While it lives, `drc` hands every finding whose severity (FindingSeverity) isn't "ignore" to `into`. KiCad
// calls the handler from its DRC threads, one at a time (under its own lock). The handler is taken off the
// engine on every way out, exceptions included: the engine lives as long as the board, and the handler points
// at `into`.
class CollectingHandler
{
public:
    CollectingHandler(DRC_ENGINE& drc, const BOARD_DESIGN_SETTINGS& settings,
                      std::vector<ReportedFinding>& into);
    ~CollectingHandler();

    CollectingHandler(const CollectingHandler&) = delete;
    CollectingHandler& operator=(const CollectingHandler&) = delete;
    CollectingHandler(CollectingHandler&&) = delete;
    CollectingHandler& operator=(CollectingHandler&&) = delete;

private:
    DRC_ENGINE* m_drc; // never null
};

// Turns the reported findings into `result`'s violations and counts, in the order given. A complete run also
// names each item (NameItems), looks up the exclusions (M5-T5) and finds the parts whose footprint library
// can't be used (M5-T6); a partial one doesn't, as the caller refuses it anyway. Counting: a part not checked
// under its library (librariesNotChecked), an excluded finding under excludedByType, any other under errors
// or warnings and countByType. Call it on the board's own thread, after the checks.
void AddViolations(const BOARD& board, const BOARD_DESIGN_SETTINGS& settings,
                   const std::vector<ReportedFinding>& reported, bool isComplete,
                   BoardInspector::DrcResult& result);

// Whether `zone` is a pour: a zone, a part's too, that is no rule area (a teardrop is one). Its fill is made
// for the placement it was filled at, so after a move a finding that names it waits for a refill: the scoped
// DRC leaves such findings out ("pending refill", ScopedDrc::GetPourIdsConst), the API marks the item
// (B723). The one test of it.
[[nodiscard]] bool IsPour(const ZONE& zone);

// KiCad's own words for an item, as kicad-cli's DRC report prints them (RC_ITEM::GetJsonViolation:
// GetItemDescription, full, lengths in mm). Reads only; call it on the board's own thread.
[[nodiscard]] std::string DescribeItem(const BOARD_ITEM& item);

// The types whose count reached KiCad's per-type cut-off (DrcResult::cappedTypes). The engine lifts it
// (patch 0008, HeadlessProgram), far past any real board, so this is empty there.
[[nodiscard]] std::vector<std::string> CappedTypes(const std::map<std::string, std::int64_t>& countByType);

// The rules the board's own settings switch off ("ignore"), by name, sorted (DrcResult::ignoredTypes).
// KiCad's GetSeverity isn't const.
[[nodiscard]] std::vector<std::string> IgnoredTypes(BOARD_DESIGN_SETTINGS& settings);

} // namespace perfboard::kicad
