// The fair run of the step-by-step drawing (M8b2-T8c, Part 1 of the task; BACKLOG B914): a measuring mode
// where the design's path does not depend on the drawing, so two builds with two step rules meet the same
// changes in the same order and their refusals can be ranked. When the step refuses a change, the run counts
// the refusal, then applies the change anyway and lays out at once the pages it touches (the re-layout op's
// pure half, RelayoutSheets, on the design after), and goes on. Here: which pages a change touches, and the
// digest of the design's path that the tests pin. Test code only, no KiCad.
#pragma once

#include "perfboard/core/Hash.hpp"
#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"
#include "perfboard/schematic/TidyParts.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace perfboard::schematic::test_support {

namespace fair_run_detail {

// What one page of `design` holds, for a compare: its parts, each net with a pin on it (the whole net, so a
// net changed anywhere touches every page it reaches, as the step draws it again whole), whether that net is
// a power net or crosses sheets, the page's pins marked no-connect or given a PWR_FLAG, and on the root page
// the sheets.
struct PageHolds
{
    std::vector<Part> parts;
    std::vector<Net> nets;
    std::vector<std::string> powerNets;
    std::vector<std::string> crossSheetNets;
    std::vector<PinRef> noConnects;
    std::vector<PinRef> flagPins;
    std::vector<Sheet> sheets;

    auto operator<=>(const PageHolds&) const = default;
};

inline PageHolds HoldsOf(const Design& design, const tidy_detail::NetFacts& facts, const std::string& page)
{
    PageHolds holds;
    std::set<std::string> onPage;
    for (const Part& part : design.parts) {
        if (part.sheet == page) {
            holds.parts.push_back(part);
            onPage.insert(part.refdes);
        }
    }
    const auto isOnPage = [&onPage](const PinRef& pin) { return onPage.contains(pin.refdes); };
    for (const Net& net : design.nets) {
        if (std::ranges::any_of(net.pins, isOnPage)) {
            holds.nets.push_back(net);
            if (facts.powerNets.contains(net.name)) {
                holds.powerNets.push_back(net.name);
            }
            if (facts.crossSheetNets.contains(net.name)) {
                holds.crossSheetNets.push_back(net.name);
            }
        }
    }
    std::ranges::copy_if(facts.noConnects, std::back_inserter(holds.noConnects), isOnPage);
    std::ranges::copy_if(facts.flagPins, std::back_inserter(holds.flagPins), isOnPage);
    if (page.empty()) {
        holds.sheets = design.sheets;
    }
    return holds;
}

} // namespace fair_run_detail

// The pages a change from `before` to `after` touches, by the re-layout op's names ("/" the root page, a
// sheet by its name), in the design's order: each page of either design whose holds differ (HoldsOf). A page
// the design after no longer has is left out (the op lays out only pages that exist).
inline std::vector<std::string> ChangedPages(const Design& before, const Design& after)
{
    const tidy_detail::NetFacts factsBefore = tidy_detail::FactsOfDesign(before);
    const tidy_detail::NetFacts factsAfter = tidy_detail::FactsOfDesign(after);
    std::vector<std::string> pages{""};
    for (const Sheet& sheet : after.sheets) {
        pages.push_back(sheet.name);
    }
    std::vector<std::string> changed;
    for (const std::string& page : pages) {
        if (fair_run_detail::HoldsOf(before, factsBefore, page) !=
            fair_run_detail::HoldsOf(after, factsAfter, page)) {
            changed.push_back(page.empty() ? std::string(k_rootPageName) : page);
        }
    }
    return changed;
}

// The design's path so far with one more design mixed in: FNV-1a over the path's number and the design's
// Digest, byte by byte. Equal paths give equal numbers in every build and on every machine.
inline std::uint64_t WithDesign(std::uint64_t path, const Design& design)
{
    const std::uint64_t digest = Digest(design);
    constexpr std::uint32_t k_bitsInByte = 8;
    constexpr std::uint64_t k_byteMask = 0xFFU;
    for (std::uint32_t byte = 0; byte < sizeof(digest); ++byte) {
        path = core::Fnv1a64Step(path,
                                 static_cast<std::uint8_t>((digest >> (byte * k_bitsInByte)) & k_byteMask));
    }
    return path;
}

} // namespace perfboard::schematic::test_support
