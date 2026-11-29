// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/OpenFacts.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/DrcRulesFile.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/PartFrame.hpp"

#include <algorithm>
#include <array>
#include <board.h>
#include <board_design_settings.h>
#include <board_item.h>
#include <cstddef>
#include <drc/drc_engine.h>
#include <drc/drc_rule.h>
#include <footprint.h>
#include <functional>
#include <iterator>
#include <kiid.h>
#include <map>
#include <memory>
#include <netclass.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_generator.h>
#include <pcb_track.h>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <wildcards_and_files_ext.h>
#include <wx/filename.h>

namespace perfboard::kicad {

namespace {

// The rules file's constraint kinds that are pair or length rules, by KiCad's keywords (drc_rule_parser.cpp).
constexpr std::array<std::pair<DRC_CONSTRAINT_T, std::string_view>, 6> k_pairLengthKinds{{
    {LENGTH_CONSTRAINT, "length"},
    {SKEW_CONSTRAINT, "skew"},
    {DIFF_PAIR_GAP_CONSTRAINT, "diff_pair_gap"},
    {MAX_UNCOUPLED_CONSTRAINT, "diff_pair_uncoupled"},
    {NET_CHAIN_LENGTH_CONSTRAINT, "net_chain_length"},
    {NET_CHAIN_STUB_LENGTH_CONSTRAINT, "stub_length"},
}};

// The diff pair width and gap KiCad gives every net class unless the designer changes them.
struct PairDefaults
{
    int widthNm = 0;
    int gapNm = 0;
};

// KiCad's own (common/netclass.cpp: DEFAULT_DIFF_PAIR_WIDTH, DEFAULT_DIFF_PAIR_GAP, in no header), read from
// a class KiCad fills with its defaults. A NETCLASS is no board item: making one draws no item ID.
PairDefaults KicadPairDefaults()
{
    const NETCLASS probe(wxT("probe"), /* aInitWithDefaults */ true);
    return {probe.GetDiffPairWidth(), probe.GetDiffPairGap()};
}

std::string FileBeside(const BOARD& board, const wxString& extension)
{
    wxFileName path(board.GetFileName());
    path.SetExt(extension);
    return path.GetFullName().utf8_string();
}

// The rules file's pair and length rules, in its order: each rule with such a constraint, its kinds each
// once.
std::vector<PairLengthRule> ReadRulesFileRules(BOARD& board)
{
    std::vector<PairLengthRule> rules;
    for (const std::shared_ptr<DRC_RULE>& rule : ParseRulesFile(board)) {
        PairLengthRule found;
        found.name = rule->m_Name.utf8_string();
        for (const auto& [type, keyword] : k_pairLengthKinds) {
            if (std::ranges::any_of(rule->m_Constraints,
                                    [type](const DRC_CONSTRAINT& c) { return c.m_Type == type; })) {
                found.kinds.emplace_back(keyword);
            }
        }
        if (!found.kinds.empty()) {
            rules.push_back(std::move(found));
        }
    }
    return rules;
}

// The name of the class a net's value comes from (KiCad's effective class can be made of several).
std::string OwnerName(const NETCLASS& effective, const NETCLASS* parent)
{
    return (parent != nullptr ? parent->GetName() : effective.GetName()).utf8_string();
}

// One net of a pair, against its effective net class: each value the designer set away from KiCad's default,
// under the class it comes from; and the pair, under each such class.
void AddNetOfPair(const NETINFO_ITEM& net, const std::string& pair, const PairDefaults& defaults,
                  std::map<std::string, PairLengthRule>& classes)
{
    const NETCLASS* effective = net.GetNetClass();
    if (effective == nullptr) {
        return;
    }
    const auto entry = [&](const NETCLASS* parent) -> PairLengthRule& {
        PairLengthRule& rule = classes[OwnerName(*effective, parent)];
        rule.source = PairLengthRule::Source::k_NetClass;
        rule.name = OwnerName(*effective, parent);
        rule.pairs.push_back(pair);
        return rule;
    };
    if (effective->HasDiffPairWidth() && effective->GetDiffPairWidth() != defaults.widthNm) {
        entry(effective->GetDiffPairWidthParent()).diffPairWidthNm = effective->GetDiffPairWidth();
    }
    if (effective->HasDiffPairGap() && effective->GetDiffPairGap() != defaults.gapNm) {
        entry(effective->GetDiffPairGapParent()).diffPairGapNm = effective->GetDiffPairGap();
    }
    if (effective->HasTuningProfile()) {
        entry(effective->GetTuningProfileParent()).tuningProfile =
            effective->GetTuningProfile().utf8_string();
    }
}

// The net classes that set pair rules for the board's pairs (KiCad's own pair rule, both nets on the board),
// by class name.
std::vector<PairLengthRule> ReadNetClassRules(BOARD& board)
{
    const PairDefaults defaults = KicadPairDefaults();
    std::map<std::string, PairLengthRule> classes;
    for (const NETINFO_ITEM* net : board.GetNetInfo()) {
        int positive = 0;
        int negative = 0;
        if (net->GetNetCode() <= 0 || !DRC_ENGINE::IsNetADiffPair(&board, net, positive, negative) ||
            net->GetNetCode() != positive) {
            continue;
        }
        const NETINFO_ITEM* other = board.FindNet(negative);
        const std::string pair = net->GetNetname().utf8_string() + " / " + other->GetNetname().utf8_string();
        AddNetOfPair(*net, pair, defaults, classes);
        AddNetOfPair(*other, pair, defaults, classes);
    }
    std::vector<PairLengthRule> rules;
    for (auto& entry : classes) {
        PairLengthRule& rule = entry.second;
        std::ranges::sort(rule.pairs);
        rule.pairs.erase(std::ranges::unique(rule.pairs).begin(), rule.pairs.end());
        for (const auto& [isSet, kind] : {std::pair{rule.diffPairWidthNm != 0, "diff_pair_width"},
                                          std::pair{rule.diffPairGapNm != 0, "diff_pair_gap"},
                                          std::pair{!rule.tuningProfile.empty(), "tuning_profile"}}) {
            if (isSet) {
                rule.kinds.emplace_back(kind);
            }
        }
        rules.push_back(std::move(rule));
    }
    return rules;
}

// The parts with a grid of pads under them (model::CountPadsUnder). A pad's net counts only if another pad of
// the board is on it: KiCad gives each unconnected pin a net of its own ("unconnected-(U1-Pad5)"), which
// needs no way out.
std::vector<GridPart> ReadGridParts(const BOARD& board)
{
    std::map<int, int> padsOnNet;
    for (const FOOTPRINT* footprint : board.Footprints()) {
        for (const PAD* pad : footprint->Pads()) {
            ++padsOnNet[pad->GetNetCode()];
        }
    }
    std::vector<GridPart> parts;
    std::vector<model::GridPad> pads;
    for (const FOOTPRINT* footprint : board.Footprints()) {
        pads.clear();
        for (const PAD* pad : footprint->Pads()) {
            const int net = pad->GetNetCode();
            pads.push_back({ToModelPoint(pad->GetLibraryPosition()), !pad->HasHole(),
                            net > 0 && padsOnNet[net] > 1 ? net : -1});
        }
        if (const model::PadsUnder under = model::CountPadsUnder(pads); under.IsBgaClass()) {
            parts.push_back({IdText(footprint->m_Uuid), static_cast<std::uint32_t>(pads.size()), under});
        }
    }
    return parts;
}

// The kind of a track, arc or via, by KiCad's own Type().
SharedIdItem::Kind KindOf(const PCB_TRACK& track)
{
    if (track.Type() == PCB_VIA_T) {
        return SharedIdItem::Kind::k_Via;
    }
    return track.Type() == PCB_ARC_T ? SharedIdItem::Kind::k_Arc : SharedIdItem::Kind::k_Track;
}

// The IDs that more than one item of the board has: every item KiCad's ID index can hold
// (BOARD::RunOnChildren with its parts' children, and the generators, which it leaves out), each item once
// however often it is met. Not BOARD::GetItemSet: its set is ordered by ID, so it keeps only one item of each
// ID.
std::set<KIID> IdsOfMoreThanOneItem(const BOARD& board)
{
    std::vector<std::pair<KIID, const BOARD_ITEM*>> items;
    const auto add = [&items](const BOARD_ITEM* item) { items.emplace_back(item->m_Uuid, item); };
    board.RunOnChildren(add, RECURSE_MODE::RECURSE);
    for (const PCB_GENERATOR* generator : board.Generators()) {
        add(generator);
    }
    const auto byIdThenItem = [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : std::less<>{}(a.second, b.second);
    };
    std::ranges::sort(items, byIdThenItem);
    items.erase(std::ranges::unique(items).begin(), items.end()); // an item met twice is still one item
    std::set<KIID> shared;
    for (std::size_t i = 1; i < items.size(); ++i) {
        if (items[i].first == items[i - 1].first) {
            shared.insert(items[i].first);
        }
    }
    return shared;
}

} // namespace

std::vector<SharedIdItem> FindSharedIdItems(const BOARD& board)
{
    const std::set<KIID> shared = IdsOfMoreThanOneItem(board);
    std::vector<SharedIdItem> found;
    const auto addIfNotOwn = [&](const BOARD_ITEM& item, const SharedIdItem::Kind kind, std::string name) {
        const bool isZeroId = item.m_Uuid == niluuid;
        if (isZeroId || shared.contains(item.m_Uuid)) {
            found.push_back({kind, IdText(item.m_Uuid), std::move(name), isZeroId});
        }
    };
    for (const FOOTPRINT* footprint : board.Footprints()) {
        addIfNotOwn(*footprint, SharedIdItem::Kind::k_Footprint, footprint->GetReference().utf8_string());
    }
    for (const PCB_TRACK* track : board.Tracks()) {
        addIfNotOwn(*track, KindOf(*track), track->GetNetname().utf8_string());
    }
    return found;
}

std::string SharedIdItemsText(const std::vector<SharedIdItem>& items)
{
    constexpr std::size_t k_maxNamed = 5;
    if (items.empty()) {
        return {};
    }
    std::string text;
    for (std::size_t i = 0; i < items.size() && i < k_maxNamed; ++i) {
        const SharedIdItem& item = items[i];
        const std::string net = item.name.empty() ? "with no net" : "on " + item.name;
        switch (item.kind) {
        case SharedIdItem::Kind::k_Footprint:
            text += "part " + item.name;
            break;
        case SharedIdItem::Kind::k_Track:
            text += "track " + net;
            break;
        case SharedIdItem::Kind::k_Arc:
            text += "arc " + net;
            break;
        case SharedIdItem::Kind::k_Via:
            text += "via " + net;
            break;
        }
        text += item.isZeroId ? " (all-zero ID), " : " (shared ID), ";
    }
    text.resize(text.size() - std::string_view(", ").size());
    if (items.size() > k_maxNamed) {
        text += " and " + std::to_string(items.size() - k_maxNamed) + " more";
    }
    return text;
}

OpenFacts ReadOpenFacts(BoardLoader& loaded, std::vector<SharedIdItem> sharedIdItems)
{
    BOARD& board = loaded.GetBoard();
    OpenFacts facts;
    if (loaded.IsProjectFileRead()) {
        facts.projectFile = FileBeside(board, FILEEXT::ProjectFileExtension);
    }
    if (HasRulesFile(board)) {
        facts.rulesFile = FileBeside(board, FILEEXT::DesignRulesFileExtension);
        const std::shared_ptr<DRC_ENGINE> drc = board.GetDesignSettings().m_DRCEngine;
        facts.isRulesFileRead = drc != nullptr && drc->RulesValid();
    }
    if (facts.isRulesFileRead) {
        try {
            facts.pairLengthRules = ReadRulesFileRules(board);
        } catch (const core::EngineException&) {
            // KiCad's DRC read the file but our second read of it failed (never seen: the same parser). Its
            // rules can't be listed, so it counts as not read: the answer then says the custom rules are not
            // known, never that there are none.
            facts.isRulesFileRead = false;
        }
    }
    std::vector<PairLengthRule> classes = ReadNetClassRules(board);
    facts.pairLengthRules.insert(facts.pairLengthRules.end(), std::make_move_iterator(classes.begin()),
                                 std::make_move_iterator(classes.end()));
    facts.gridParts = ReadGridParts(board);
    facts.pourOrders = FindPourOrdersChosenAtLoad(board, loaded.GetZonesGivenIdsConst());
    facts.sharedIdItems = std::move(sharedIdItems);
    return facts;
}

} // namespace perfboard::kicad
