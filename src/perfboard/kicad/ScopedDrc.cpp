// License: GPL-3.0-or-later (links KiCad).
//
// KiCad's own steps it runs (the narrowed lists, the caches, the set-up, the reach) are in ScopedDrcSteps.*;
// which items each run sees in ScopedDrcView.*. A little over STRUCTURE.md's ~400 lines: the type lists are
// KiCad's codes provider by provider, kept together.

#include "perfboard/kicad/ScopedDrc.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad/DrcRulesFile.hpp"
#include "perfboard/kicad/DrcViolations.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/KicadThreads.hpp"
#include "perfboard/kicad/ScopedDrcSteps.hpp"
#include "perfboard/kicad/ScopedDrcView.hpp"

#include <algorithm>
#include <array>
#include <board.h>
#include <board_design_settings.h>
#include <cctype>
#include <chrono>
#include <drc/drc_engine.h>
#include <drc/drc_item.h>
#include <drc/drc_rule.h>
#include <drc/drc_rule_condition.h>
#include <drc/drc_test_provider.h>
#include <eda_units.h>
#include <exception>
#include <footprint.h>
#include <iterator>
#include <ki_exception.h>
#include <kiid.h>
#include <map>
#include <memory>
#include <netinfo.h>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Which of KiCad's providers run, and on which view (ADR-0019; the M5-T3 results' covered-type table).
// Left out, so their types are "full DRC only":
// - `copper width`, `sliver checker`, `zone connections`, `length`, `microvia_stack` read pads or all copper,
//   and pour fills or whole nets, which a near view can't give;
// - `creepage`: no test board has such a rule, so nothing shows a near view is enough, and a creepage
//   path can run through far items;
// - `segment_length`, `track angle`, `via_stitch_overlap`, `diff_pair_coupling`, the net chain profiles: only
//   tracks and vias, and a re-net could change which class's rule judges one, which nothing here tests;
// - `library_parity` (M5-T7a): a move, turn or flip can't change its answer (KiCad turns and flips its
//   library copy to match first, drc_test_provider_library_parity.cpp:878-893), and that copy draws KiCad IDs
//   on the thread that runs it (B447).
// `solder_mask_issues` runs for `silk_over_copper`. Its `solder_mask_bridge` is full DRC only: a mask shape
// pairs all it exposes at any distance, so a far item under a long strip isn't in the near view.
// `physical_clearance` runs on the near view since M5-T8a (B458): it reports `clearance` and
// `hole_clearance`, which the answer lists as checked, so leaving it out missed them in silence on a board
// with physical rules. It pairs items within the largest physical clearance (part of the board's reach) and
// checks a shape on copper against itself; its Edge.Cuts items are board edges, in every narrowed list.
constexpr std::array<std::string_view, 6> k_needsNear = {
    "clearance",      "courtyard_clearance", "hole_to_hole_clearance",
    "silk_clearance", "solder_mask_issues",  "physical_clearance"};
constexpr std::array<std::string_view, 10> k_needsPartOnly = {
    "disallow",        "edge_clearance", "footprint checks", "hole_size", "miscellaneous",
    "text_dimensions", "text_mirroring", "annular_width",    "width",     "diameter"};
constexpr std::array<std::string_view, 1> k_needsTouchedTracks = {"connectivity"};

// The types those providers report (each one's reportViolation calls), provider by provider, less
// `solder_mask_bridge` and `isolated_copper`. Every other type of KiCad's is "not checked".
constexpr std::array<int, 4> k_clearanceCodes = {DRCE_CLEARANCE, DRCE_HOLE_CLEARANCE, DRCE_SHORTING_ITEMS,
                                                 DRCE_TRACKS_CROSSING};
constexpr std::array<int, 5> k_courtyardCodes = {DRCE_OVERLAPPING_FOOTPRINTS, DRCE_MISSING_COURTYARD,
                                                 DRCE_MALFORMED_COURTYARD, DRCE_PTH_IN_COURTYARD,
                                                 DRCE_NPTH_IN_COURTYARD};
constexpr std::array<int, 2> k_holeToHoleCodes = {DRCE_DRILLED_HOLES_TOO_CLOSE, DRCE_DRILLED_HOLES_COLOCATED};
constexpr std::array<int, 2> k_silkCodes = {DRCE_SILK_CLEARANCE, DRCE_SILK_MASK_CLEARANCE}; // and the mask's
constexpr std::array<int, 2> k_disallowCodes = {DRCE_ALLOWED_ITEMS, DRCE_TEXT_ON_EDGECUTS};
constexpr std::array<int, 3> k_edgeCodes = {DRCE_EDGE_CLEARANCE, DRCE_COPPER_OUTSIDE_BOARD,
                                            DRCE_SILK_EDGE_CLEARANCE};
constexpr std::array<int, 6> k_footprintCodes = {
    DRCE_FOOTPRINT, DRCE_FOOTPRINT_SCALED_WITH_PADS, DRCE_FOOTPRINT_TYPE_MISMATCH,
    DRCE_PADSTACK,  DRCE_PADSTACK_INVALID,           DRCE_PAD_TH_WITH_NO_HOLE};
constexpr std::array<int, 2> k_holeSizeCodes = {DRCE_DRILL_OUT_OF_RANGE, DRCE_MICROVIA_DRILL_OUT_OF_RANGE};
constexpr std::array<int, 7> k_miscCodes = {
    DRCE_ASSERTION_FAILURE, DRCE_DISABLED_LAYER_ITEM, DRCE_GENERIC_ERROR,         DRCE_GENERIC_WARNING,
    DRCE_INVALID_OUTLINE,   DRCE_UNRESOLVED_VARIABLE, DRCE_MISSING_TUNING_PROFILE};
constexpr std::array<int, 4> k_textCodes = {DRCE_TEXT_HEIGHT, DRCE_TEXT_THICKNESS,
                                            DRCE_MIRRORED_TEXT_ON_FRONT_LAYER,
                                            DRCE_UNMIRRORED_TEXT_ON_BACK_LAYER};
constexpr std::array<int, 3> k_sizeCodes = {DRCE_ANNULAR_WIDTH, DRCE_TRACK_WIDTH, DRCE_VIA_DIAMETER};
constexpr std::array<int, 5> k_connectivityCodes = {DRCE_UNCONNECTED_ITEMS, DRCE_DANGLING_TRACK,
                                                    DRCE_DANGLING_VIA, DRCE_TRACK_NOT_CENTERED_ON_VIA,
                                                    DRCE_TRACK_ON_POST_MACHINED_LAYER};
constexpr std::array<std::span<const int>, 12> k_checkedCodes = {
    k_clearanceCodes, k_courtyardCodes, k_holeToHoleCodes, k_silkCodes, k_disallowCodes, k_edgeCodes,
    k_footprintCodes, k_holeSizeCodes,  k_miscCodes,       k_textCodes, k_sizeCodes,     k_connectivityCodes};
// About pour fills: their answer waits for a refill.
constexpr std::array<int, 2> k_pendingRefillCodes = {DRCE_ISOLATED_COPPER, DRCE_STARVED_THERMAL};
// The types the provider `schematic_parity` reports (drc_test_provider_schematic_parity.cpp, each
// reportViolation at our pin), held to that provider's name as the providers above are (the constructor
// stops if KiCad has no provider of that name). It runs only when RunTests is given a netlist to test
// footprints against (`aTestFootprints`, drc_test_provider_schematic_parity.cpp:387); perfboard has no
// schematic, so no DRC of ours, full or scoped, looks for these (k_NeedsSchematic; M5-T8b's review).
constexpr std::string_view k_schematicProvider = "schematic_parity";
constexpr std::array<int, 7> k_schematicCodes = {
    DRCE_MISSING_FOOTPRINT, DRCE_DUPLICATE_FOOTPRINT, DRCE_EXTRA_FOOTPRINT,        DRCE_NET_CONFLICT,
    DRCE_SCHEMATIC_PARITY,  DRCE_FOOTPRINT_FILTERS,   DRCE_SCHEMATIC_FIELDS_PARITY};
// Not a check: KiCad's code for setting the severities of a tuning profile's implicit rules (drc_item.h).
constexpr int k_notACheckCode = DRCE_TUNING_PROFILE_IMPLICIT_RULES;
// The checked types that read the board outline (M5-T7b, from KiCad's providers at our pin). An edit that
// moves a part carrying a board edge changes the outline for every item, near or far, so these are "not
// checked" for that edit (k_BoardEdgeMoved):
// - `edge_clearance` (copper_edge_clearance, copper_outside_board, silk_edge_clearance): every item against
//   the Edge.Cuts and Margin shapes, and the outline polygon (BoardOutline()) for what lies outside;
// - `miscellaneous` (invalid_outline): every Edge.Cuts shape, chained into an outline;
// - `silk_clearance` (silk_overlap, silk_over_copper): a target item counts only where it meets the outline,
//   and silk is paired with Edge.Cuts and Margin items.
// The other providers it runs read no outline: hole_to_hole_clearance uses Edge_Cuts only as an index layer
// of its tree, disallow reads rule areas' outlines, not the board's, and physical_clearance pairs items with
// the Edge.Cuts shapes themselves (a moved edge's own shape is about the edit). `text_on_edge_cuts` is no
// outline type: it is about text that sits on Edge.Cuts, which only a moved part's own text can change (since
// M5-T11's gate it is left to the full DRC anyway: k_notShownYet).
constexpr std::array<int, 6> k_outlineCodes = {DRCE_EDGE_CLEARANCE,      DRCE_COPPER_OUTSIDE_BOARD,
                                               DRCE_SILK_EDGE_CLEARANCE, DRCE_INVALID_OUTLINE,
                                               DRCE_SILK_CLEARANCE,      DRCE_SILK_MASK_CLEARANCE};

// M5-T11's gate (exit check 4, the plan's rule, the lead's call of 2026-11-18): the types the scoped run's
// providers report that the proof did not show (fewer than 20 findings about an edit appeared or went away
// over its boards, and fewer than 3 on a board that plants cases), sorted. Each is "not checked" with
// NotCheckedReason::k_NotShownYet, and its findings are dropped from the answer, as a full-DRC-only type's.
// The providers still run, eight of them now for nothing but these types: skipping them was measured in
// M5-T13 (B627) and showed no gain by the rule written first (the M5 plan's "M5-T13 notes"), so they stay.
// How a type comes back: a planted board (or a planted edit) that makes the proof run
// (`scripts/scoped-drc-check.sh proof`) show it at least 3 times, about an edit, with 0 problems; then take
// it off this list and say so in the plan's M5-T11 notes. The constructor stops if a name here is no type the
// scoped run checks, so a KiCad rename can't drop one silently.
constexpr std::array<std::string_view, 29> k_notShownYet = {"annular_width",
                                                            "assertion_failure",
                                                            "drill_out_of_range",
                                                            "footprint",
                                                            "footprint_scaled_with_pads",
                                                            "footprint_type_mismatch",
                                                            "generic_error",
                                                            "generic_warning",
                                                            "invalid_outline",
                                                            "item_on_disabled_layer",
                                                            "malformed_courtyard",
                                                            "microvia_drill_out_of_range",
                                                            "mirrored_text_on_front_layer",
                                                            "missing_courtyard",
                                                            "missing_tuning_profile",
                                                            "nonmirrored_text_on_back_layer",
                                                            "npth_inside_courtyard",
                                                            "padstack",
                                                            "padstack_invalid",
                                                            "text_height",
                                                            "text_on_edge_cuts",
                                                            "text_thickness",
                                                            "through_hole_pad_without_hole",
                                                            "track_not_centered_on_via",
                                                            "track_on_post_machined_layer",
                                                            "track_width",
                                                            "tracks_crossing",
                                                            "unresolved_variable",
                                                            "via_diameter"};

bool IsOutlineCode(const int code)
{
    return std::ranges::find(k_outlineCodes, code) != k_outlineCodes.end();
}

bool IsChecked(const int code)
{
    return std::ranges::any_of(k_checkedCodes, [code](const std::span<const int> codes) {
        return std::ranges::find(codes, code) != codes.end();
    });
}

// The constraints only providers the scoped run leaves out read (lengths, skews, pairs, thermal spokes,
// slivers, stacks, and the like): a rule that sets only these can't change an answer here. Any other
// constraint, one a later KiCad adds among them, can.
constexpr std::array<DRC_CONSTRAINT_T, 20> k_fullDrcOnlyConstraints = {CREEPAGE_CONSTRAINT,
                                                                       TRACK_SEGMENT_LENGTH_CONSTRAINT,
                                                                       ZONE_CONNECTION_CONSTRAINT,
                                                                       THERMAL_RELIEF_GAP_CONSTRAINT,
                                                                       THERMAL_SPOKE_WIDTH_CONSTRAINT,
                                                                       MIN_RESOLVED_SPOKES_CONSTRAINT,
                                                                       LENGTH_CONSTRAINT,
                                                                       NET_CHAIN_LENGTH_CONSTRAINT,
                                                                       NET_CHAIN_STUB_LENGTH_CONSTRAINT,
                                                                       NET_CHAIN_RETURN_PATH_CONSTRAINT,
                                                                       SKEW_CONSTRAINT,
                                                                       DIFF_PAIR_GAP_CONSTRAINT,
                                                                       MAX_UNCOUPLED_CONSTRAINT,
                                                                       DIFF_PAIR_INTRA_SKEW_CONSTRAINT,
                                                                       VIA_COUNT_CONSTRAINT,
                                                                       CONNECTION_WIDTH_CONSTRAINT,
                                                                       TRACK_ANGLE_CONSTRAINT,
                                                                       SOLDER_MASK_SLIVER_CONSTRAINT,
                                                                       MICROVIA_STACK_DEPTH_CONSTRAINT,
                                                                       HOLE_ASPECT_RATIO_CONSTRAINT};

// Whether a rule's condition calls fromTo(): its text, any case, spaces left out.
bool UsesFromTo(const DRC_RULE& rule)
{
    if (rule.m_Condition == nullptr) {
        return false;
    }
    std::string text;
    for (const char c : rule.m_Condition->GetExpression().utf8_string()) {
        if (std::isspace(static_cast<unsigned char>(c)) == 0) {
            text.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return text.find("fromto(") != std::string::npos;
}

// Whether one of the rules is a fromTo() rule that can change what the scoped run checks: its answer comes
// from a cache only a full DRC builds, and can change for tracks and pads far along a touched net. A rule
// with no constraint (a severity alone) counts.
bool HasFromToRuleThatMatters(const std::vector<std::shared_ptr<DRC_RULE>>& rules)
{
    return std::ranges::any_of(rules, [](const std::shared_ptr<DRC_RULE>& rule) {
        return UsesFromTo(*rule) &&
               (rule->m_Constraints.empty() ||
                std::ranges::any_of(rule->m_Constraints, [](const DRC_CONSTRAINT& constraint) {
                    return std::ranges::find(k_fullDrcOnlyConstraints, constraint.m_Type) ==
                           k_fullDrcOnlyConstraints.end();
                }));
    });
}

// Why nothing is checked on this board, if so: its rules file didn't read (KiCad's engine refused it, so a
// full DRC runs with KiCad's own rules only; or it doesn't parse again here), or one of its rules is a
// fromTo() rule that matters. Never throws for the file: a board with a bad file still opens.
std::optional<NotCheckedReason> BoardWideReason(BOARD& board, DRC_ENGINE* drc)
{
    if (drc == nullptr || !HasRulesFile(board)) {
        return std::nullopt;
    }
    if (!drc->RulesValid()) {
        return NotCheckedReason::k_RulesUnreadable;
    }
    try {
        if (HasFromToRuleThatMatters(ParseRulesFile(board))) {
            return NotCheckedReason::k_FromToRule;
        }
    } catch (const core::EngineException&) {
        return NotCheckedReason::k_RulesUnreadable; // KiCad read it, we can't: don't guess which rules hold
    }
    return std::nullopt;
}

// The providers named, in the engine's order. Throws if KiCad has no provider of one of the names (a KiCad
// upgrade renamed it): a check that silently ran nothing would promise what it never looked at.
std::vector<DRC_TEST_PROVIDER*> Providers(DRC_ENGINE& drc, const std::span<const std::string_view> names)
{
    std::vector<DRC_TEST_PROVIDER*> found;
    for (DRC_TEST_PROVIDER* provider : drc.GetTestProviders()) {
        if (std::ranges::find(names, std::string_view(ToText(provider->GetName()))) != names.end()) {
            found.push_back(provider);
        }
    }
    if (found.size() != names.size()) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "scoped DRC: KiCad lacks one of the DRC providers it runs");
    }
    return found;
}

// Runs each provider in turn, and stops at the first that says it stopped, as KiCad's RunTests does. Returns
// that provider's name, or nothing when all ran to the end.
std::optional<std::string> RunAll(const std::vector<DRC_TEST_PROVIDER*>& providers)
{
    for (DRC_TEST_PROVIDER* provider : providers) {
        if (!provider->RunTests(EDA_UNITS::MM)) {
            return ToText(provider->GetName());
        }
    }
    return std::nullopt;
}

// The three narrowed runs, the findings into `reported`, on this thread with nil KiCad IDs. A KiCad failure
// is kept in result.drc.failure. `special`: on a board with place rules the courtyard index is of every
// footprint; a barcode anywhere sets the largest physical clearance (NearCaches::SetHasBarcode).
void RunNarrowed(BOARD& board, DRC_ENGINE& drc, const NearItems& items, const int maxClearanceNm,
                 const SpecialParts& special, std::vector<ReportedFinding>& reported, ScopedDrcResult& result)
{
    const std::vector<DRC_TEST_PROVIDER*> near = Providers(drc, k_needsNear);
    const std::vector<DRC_TEST_PROVIDER*> partOnly = Providers(drc, k_needsPartOnly);
    const std::vector<DRC_TEST_PROVIDER*> touched = Providers(drc, k_needsTouchedTracks);
    const CollectingHandler handler(drc, board.GetDesignSettings(), reported);
    // B447: a provider that reports a finding with two points makes a throw-away shape for it
    // (DRC_TEST_PROVIDER::reportTwoPointGeometry), and a new shape draws a KiCad ID on the thread that makes
    // it: on this one for the providers that run here. With nil IDs on this thread (KiCad's own switch, per
    // thread) the board thread's seeded generator isn't moved, so later items get the same IDs whether a
    // check ran or not. Nothing made here is kept: the shapes go with the call, and the board's items keep
    // theirs.
    const KIID_NIL_SET_RESET nilIds;
    try {
        const NarrowedLists narrowed(board);
        narrowed.Show(items.nearTracks, items.nearFootprints, items.nearDrawings, items.zones);
        const Clock::time_point cachesStart = Clock::now();
        NearCaches caches;
        caches.SetDRCEngine(&drc);
        caches.SetMaxClearance(maxClearanceNm);
        caches.SetHasBarcode(special.hasBarcode);
        if (!caches.RunTests(EDA_UNITS::MM)) {
            result.drc.failure = "the scoped DRC's caches stopped part-way";
            return;
        }
        if (special.hasPlaceRules) {
            narrowed.IndexEveryCourtyard();
        }
        result.cachesMs = MsSince(cachesStart);

        const Clock::time_point providersStart = Clock::now();
        std::optional<std::string> stopped = RunAll(near);
        if (!stopped) {
            narrowed.Show(items.partOnlyTracks, items.partOnly, items.partOnlyDrawings, items.zones);
            stopped = RunAll(partOnly);
        }
        if (!stopped) {
            // Moving a pad can leave a track of its net dangling far from where the part is now.
            narrowed.Show(items.touchedTracks, items.partOnly, items.partOnlyDrawings, items.zones);
            stopped = RunAll(touched);
        }
        result.providersMs = MsSince(providersStart);
        if (stopped) {
            result.drc.failure = "KiCad's DRC provider '" + *stopped + "' stopped part-way";
        }
    } catch (const IO_ERROR& error) {
        result.drc.failure = KicadErrorText(error);
    } catch (const std::exception& error) {
        result.drc.failure = error.what();
    }
}

// What KeepAnswered leaves out besides the types no provider here reports: the pours, the types not shown
// yet, and with `parts` the findings no part named.
struct AnswerFilter
{
    const std::set<std::string>* pourIds;
    const std::set<int>* notShownCodes;
    const std::optional<PartsFilter>* parts;
};

// The findings the answer gives: of a checked type (not an outline type when the edit moved a board edge, and
// none not shown yet), naming no pour; with `parts` (a check of parts named, M5-T8b), only those it keeps
// (IsKeptByParts), the rest counted in `nearLeftOut`.
std::vector<ReportedFinding> KeepAnswered(const BOARD& board, const std::vector<ReportedFinding>& reported,
                                          const AnswerFilter& filter, ScopedDrcResult& result)
{
    std::vector<ReportedFinding> kept;
    const std::set<std::string>& pourIds = *filter.pourIds;
    const std::optional<PartsFilter>& parts = *filter.parts;
    for (const ReportedFinding& one : reported) {
        const int code = one.item->GetErrorCode();
        if (!IsChecked(code) || filter.notShownCodes->contains(code) ||
            (result.isBoardEdgeMoved && IsOutlineCode(code))) {
            continue; // e.g. solder_mask_bridge: full DRC only
        }
        const std::vector<KIID> ids = one.item->GetIDs();
        if (std::ranges::any_of(ids, [&pourIds](const KIID& id) { return pourIds.contains(IdText(id)); })) {
            ++result.pourFindingsLeftOut;
            continue;
        }
        if (parts && !IsKeptByParts(board, *one.item, *parts)) {
            ++result.nearFindingsLeftOut; // a finding of near items, none of them named
            continue;
        }
        kept.push_back(one);
    }
    return kept;
}

// The IDs of the board's pours: every zone, a footprint's too, that isn't a rule area.
std::set<std::string> PourIds(const BOARD& board)
{
    std::set<std::string> ids;
    const auto add = [&ids](const ZONE* zone) {
        if (IsPour(*zone)) {
            ids.insert(IdText(zone->m_Uuid));
        }
    };
    for (const FOOTPRINT* footprint : board.Footprints()) {
        std::ranges::for_each(footprint->Zones(), add);
    }
    std::ranges::for_each(board.Zones(), add);
    return ids;
}

} // namespace

std::span<const std::string_view> NotShownYetTypes() noexcept
{
    return k_notShownYet;
}

ScopedDrc::ScopedDrc(BOARD& board, const std::size_t threads)
    : m_board(&board), m_threads(threads), m_pourIds(PourIds(board))
{
    PB_ASSERT_ALWAYS(threads >= 1, "ScopedDrc: KiCad's pool needs at least one thread");
    const std::shared_ptr<DRC_ENGINE> drc = board.GetDesignSettings().m_DRCEngine;
    const bool hasPlaceRules = drc && drc->HasGeometryDependentRules();
    m_special = std::make_unique<const SpecialParts>(ReadSpecialParts(board, hasPlaceRules));
    for (const FOOTPRINT* footprint : m_special->outline) {
        m_edgePartIds.insert(IdText(footprint->m_Uuid));
    }
    for (const FOOTPRINT* footprint : m_special->keepout) {
        m_keepoutPartIds.insert(IdText(footprint->m_Uuid));
    }
    m_boardWideReason = BoardWideReason(board, drc.get());
    if (drc) { // a KiCad upgrade that renames the parity provider must look at k_schematicCodes again
        static_cast<void>(Providers(*drc, std::array<std::string_view, 1>{k_schematicProvider}));
    }
    ReadTypes(m_boardWideReason);
}

std::vector<std::string> ScopedDrc::GetProvidersRun()
{
    std::vector<std::string> names(k_needsNear.begin(), k_needsNear.end());
    names.insert(names.end(), k_needsPartOnly.begin(), k_needsPartOnly.end());
    names.insert(names.end(), k_needsTouchedTracks.begin(), k_needsTouchedTracks.end());
    return names;
}

ScopedDrc::~ScopedDrc() = default;
ScopedDrc::ScopedDrc(ScopedDrc&&) noexcept = default;
ScopedDrc& ScopedDrc::operator=(ScopedDrc&&) noexcept = default;

std::optional<NotCheckedReason> ScopedDrc::CheckedTypeReason(const int code, const std::string& type,
                                                             const std::optional<NotCheckedReason> boardWide)
{
    const bool isNotShown = std::ranges::find(k_notShownYet, type) != k_notShownYet.end();
    if (isNotShown) {
        m_notShownCodes.insert(code);
    }
    if (boardWide) {
        return boardWide;
    }
    return isNotShown ? std::optional(NotCheckedReason::k_NotShownYet) : std::nullopt;
}

void ScopedDrc::ReadTypes(const std::optional<NotCheckedReason> boardWide)
{
    std::map<std::string, NotCheckedReason> notChecked;
    std::set<std::string> checked;
    std::set<std::string> all;
    for (int code = DRCE_FIRST; code <= DRCE_LAST; ++code) {
        const std::shared_ptr<DRC_ITEM> item = DRC_ITEM::Create(code);
        if (!item || code == k_notACheckCode) {
            continue;
        }
        const std::string type = ToText(item->GetSettingsKey());
        all.insert(type);
        if (std::ranges::find(k_schematicCodes, code) != k_schematicCodes.end()) {
            notChecked.emplace(type, NotCheckedReason::k_NeedsSchematic);
            m_schematicTypes.push_back(type);
        } else if (IsChecked(code)) {
            if (IsOutlineCode(code)) {
                m_outlineTypes.push_back({.type = type, .reason = NotCheckedReason::k_BoardEdgeMoved});
            }
            if (const std::optional<NotCheckedReason> reason = CheckedTypeReason(code, type, boardWide)) {
                notChecked[type] = *reason;
            } else {
                checked.insert(type);
            }
        } else {
            const bool isPending =
                std::ranges::find(k_pendingRefillCodes, code) != k_pendingRefillCodes.end();
            notChecked.emplace(type, isPending ? NotCheckedReason::k_PendingRefill
                                               : NotCheckedReason::k_FullDrcOnly);
        }
    }
    // A bad build (a KiCad upgrade renamed a type), never a user's board: every board reads the same types.
    if (m_notShownCodes.size() != k_notShownYet.size()) {
        throw core::EngineException(
            core::ErrorCode::k_Internal,
            "scoped DRC: a type of the not-shown list is no type the scoped run checks; "
            "read k_notShownYet again against this KiCad");
    }
    m_checkedTypes.assign(checked.begin(), checked.end());
    m_allTypes.assign(all.begin(), all.end());
    for (const auto& [type, reason] : notChecked) { // sorted by type
        if (!checked.contains(type)) {
            m_typesNotChecked.push_back({.type = type, .reason = reason});
        }
    }
    std::ranges::sort(m_outlineTypes, {}, &TypeNotChecked::type);
    std::ranges::sort(m_schematicTypes);
}

void ScopedDrc::ListTypes(const bool isEdgeMoved, ScopedDrcResult& result) const
{
    result.isBoardEdgeMoved = isEdgeMoved;
    result.checkedTypes = m_checkedTypes;
    result.typesNotChecked = m_typesNotChecked;
    if (!isEdgeMoved) {
        return;
    }
    // The outline types take the edge's reason, also where another reason held them (a board where nothing is
    // checked).
    const auto isOutlineType = [this](const std::string& type) {
        return std::ranges::find(m_outlineTypes, type, &TypeNotChecked::type) != m_outlineTypes.end();
    };
    std::erase_if(result.checkedTypes, isOutlineType);
    std::erase_if(result.typesNotChecked,
                  [&isOutlineType](const TypeNotChecked& type) { return isOutlineType(type.type); });
    result.typesNotChecked.insert(result.typesNotChecked.end(), m_outlineTypes.begin(), m_outlineTypes.end());
    std::ranges::sort(result.typesNotChecked, {}, &TypeNotChecked::type);
}

ScopedDrcResult ScopedDrc::Run(const ScopedDrcEdit& edit) const
{
    return Check(edit, /* isPartsCheck */ false);
}

ScopedDrcResult ScopedDrc::Check(const ScopedDrcEdit& edit, const bool isPartsCheck) const
{
    const Clock::time_point start = Clock::now();
    BOARD& board = *m_board;
    BOARD_DESIGN_SETTINGS& settings = board.GetDesignSettings();
    const std::shared_ptr<DRC_ENGINE> drc = settings.m_DRCEngine; // made by the board loader
    if (!drc) {
        throw core::EngineException(core::ErrorCode::k_Internal, "scoped DRC: the board has no DRC engine");
    }
    const std::vector<FOOTPRINT*> moved = FindParts(board, edit.movedParts);
    ScopedDrcResult result;
    ListTypes(
        std::ranges::any_of(
            moved, [this](const FOOTPRINT* footprint) { return m_special->outline.contains(footprint); }),
        result);
    std::vector<ReportedFinding> reported;
    std::optional<PartsFilter> parts;
    if (!m_boardWideReason) { // else nothing is checked: no finding to look for
        SizeKicadThreadPool(m_threads);
        SetUpAsRunTests(*drc);
        const int maxClearanceNm = board.GetMaxClearanceValue(); // on the whole board, before narrowing
        const EditPlaces places =
            MakeEditPlaces(board, moved, edit, BoardReachNm(*drc, board, maxClearanceNm), *m_special);
        NearItems items = SelectItems(board, moved, places, *m_special);
        result.danglingScope = std::move(items.danglingScope);
        std::ranges::sort(result.danglingScope);
        result.pairViewItems = static_cast<std::int64_t>(
            items.nearTracks.size() + items.nearFootprints.size() + items.nearDrawings.size());
        result.boardItems = static_cast<std::int64_t>(board.Tracks().size() + board.Footprints().size() +
                                                      board.Drawings().size());
        result.placeScope = std::move(items.placeScope);
        std::ranges::sort(result.placeScope);
        result.placeScope.erase(std::ranges::unique(result.placeScope).begin(), result.placeScope.end());
        for (const int code : places.nets) {
            if (const NETINFO_ITEM* net = board.FindNet(code)) {
                result.touchedNets.push_back(ToText(net->GetNetname()));
            }
        }
        std::ranges::sort(result.touchedNets);
        if (isPartsCheck) {
            parts = PartsFilterOf(moved, result.placeScope, places.nets);
        }
        result.selectMs = MsSince(start);
        RunNarrowed(board, *drc, items, maxClearanceNm, *m_special, reported, result);
    }
    // The board's lists are whole again: the findings are named and their exclusions looked up on this
    // thread.
    const bool isComplete = result.drc.failure.empty();
    const AnswerFilter filter{.pourIds = &m_pourIds, .notShownCodes = &m_notShownCodes, .parts = &parts};
    AddViolations(board, settings, KeepAnswered(board, reported, filter, result), isComplete, result.drc);
    std::ranges::sort(result.drc.violations, IsDrcOrderBefore);
    if (isComplete) {
        result.drc.cappedTypes = CappedTypes(result.drc.countByType);
        result.drc.ignoredTypes = IgnoredTypes(settings);
    }
    result.drc.durationMs = MsSince(start);
    return result;
}

} // namespace perfboard::kicad
