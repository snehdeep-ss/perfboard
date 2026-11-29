#include "perfboard/analysis/Decoupling.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/NaturalOrder.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <tuple>

namespace perfboard::analysis {

namespace {

// "1 pin", "2 pins".
std::string Plural(const std::size_t count, const std::string_view word)
{
    return std::format("{} {}{}", count, word, count == 1 ? "" : "s");
}

std::string Ordinal(const std::size_t n)
{
    const std::size_t lastTwo = n % 100;
    std::string suffix = "th";
    if (lastTwo < 11 || lastTwo > 13) {
        if (n % 10 == 1) {
            suffix = "st";
        } else if (n % 10 == 2) {
            suffix = "nd";
        } else if (n % 10 == 3) {
            suffix = "rd";
        }
    }
    return std::to_string(n) + suffix;
}

// A capacitor between a power and a ground net, not yet paired.
struct Cap
{
    std::uint32_t part = 0;
    std::uint32_t powerPad = 0;
    std::uint32_t groundPad = 0;
    std::uint32_t power = 0;
    std::uint32_t ground = 0;
    bool isValueRead = true; // its value text gave a capacitance
};

// The part's pads on `net`, in pad order (pin-number order: the model keeps a part's pads so).
std::vector<std::uint32_t> PadsOn(const model::Board& board, const model::PartIndex part,
                                  const model::NetIndex net)
{
    std::vector<std::uint32_t> pads;
    const std::uint32_t first = board.GetFirstPad(part).value;
    for (std::uint32_t pad = first; pad < first + board.GetPadCount(part); ++pad) {
        const std::optional<model::NetIndex> padNet = board.GetNet({pad});
        if (padNet && padNet->value == net.value) {
            pads.push_back(pad);
        }
    }
    return pads;
}

// The IC's pins on `net` typed as power or named `role` (power: VDD, VIN; ground: GND, VSS), or every pin on
// it if none is: an EN or a strap pin tied to the rail is no supply pin.
std::vector<std::uint32_t> RailPins(const model::Board& board, const model::PartIndex ic,
                                    const model::NetIndex net, const NetRole role)
{
    const model::Design& design = board.GetDesignConst();
    const std::vector<std::uint32_t> all = PadsOn(board, ic, net);
    std::vector<std::uint32_t> rail;
    for (const std::uint32_t pad : all) {
        const std::string& type = design.padPinTypes[pad];
        if (type == "power_in" || type == "power_out" || RoleFromName(design.padPinNames[pad]) == role) {
            rail.push_back(pad);
        }
    }
    return rail.empty() ? all : rail;
}

// The capacitor's pads if one is on a power net and the other on a ground net.
std::optional<Cap> AsDecouplingCap(const model::Board& board, const std::span<const NetRoleInfo> roles,
                                   const std::uint32_t part)
{
    const model::Design& design = board.GetDesignConst();
    if (!HasRefdesLetters(design.partRefdes[part], "C") || board.GetPadCount({part}) != 2) {
        return std::nullopt;
    }
    const std::uint32_t a = board.GetFirstPad({part}).value;
    const std::uint32_t b = a + 1;
    const std::optional<model::NetIndex> netA = board.GetNet({a});
    const std::optional<model::NetIndex> netB = board.GetNet({b});
    if (!netA || !netB) {
        return std::nullopt;
    }
    const NetRole roleA = roles[netA->value].role;
    const NetRole roleB = roles[netB->value].role;
    if (roleA == NetRole::k_Power && roleB == NetRole::k_Ground) {
        return Cap{part, a, b, netA->value, netB->value};
    }
    if (roleA == NetRole::k_Ground && roleB == NetRole::k_Power) {
        return Cap{part, b, a, netB->value, netA->value};
    }
    return std::nullopt;
}

// The pad of `pads` nearest `to` in the part's own frame (ties to the lower pad).
std::uint32_t NearestInFrame(const model::Board& board, const std::vector<std::uint32_t>& pads,
                             const std::uint32_t to)
{
    const model::Point at = board.GetLibPosition({to});
    std::uint32_t best = pads.front();
    std::int64_t bestSquare = -1;
    for (const std::uint32_t pad : pads) {
        const model::Point p = board.GetLibPosition({pad});
        const std::int64_t dx = (p.x - at.x).GetValue();
        const std::int64_t dy = (p.y - at.y).GetValue();
        const std::int64_t square = dx * dx + dy * dy;
        if (bestSquare < 0 || square < bestSquare) {
            best = pad;
            bestSquare = square;
        }
    }
    return best;
}

std::string PinText(const model::Design& design, const std::uint32_t pad)
{
    const std::string& name = design.padPinNames[pad];
    return "pin " + design.padNumbers[pad] + (name.empty() ? "" : " (" + name + ")");
}

// The supply pin a capacitor goes to, with the ICs it was chosen from.
struct Choice
{
    std::uint32_t ic = 0;
    std::uint32_t power = 0;
    std::int64_t distanceNm = 0; // on the board as opened
};

class Pairer
{
public:
    Pairer(const model::Board& board, std::vector<std::uint32_t> ics) : m_board(&board), m_ics(std::move(ics))
    {
    }

    // The ICs with pins on both nets, on the capacitor's sheet if any are, and whether they are.
    [[nodiscard]] std::pair<std::vector<std::uint32_t>, bool> IcsFor(const Cap& cap) const
    {
        const model::Design& design = m_board->GetDesignConst();
        std::vector<std::uint32_t> both;
        std::vector<std::uint32_t> sameSheet;
        for (const std::uint32_t ic : m_ics) {
            if (!PadsOn(*m_board, {ic}, {cap.power}).empty() &&
                !PadsOn(*m_board, {ic}, {cap.ground}).empty()) {
                both.push_back(ic);
                if (!design.partSheets[cap.part].empty() &&
                    design.partSheets[ic] == design.partSheets[cap.part]) {
                    sameSheet.push_back(ic);
                }
            }
        }
        return sameSheet.empty() ? std::pair(both, false) : std::pair(sameSheet, true);
    }

    // With the board as opened: the supply pin of `ics` nearest the capacitor's power pad there (ties to the
    // lower IC and pin); nothing if the capacitor is not wholly on the board as opened (its spot says
    // nothing).
    [[nodiscard]] std::optional<Choice> NearestAsOpened(const model::Board& asOpened, const Cap& cap,
                                                        const std::vector<std::uint32_t>& ics) const
    {
        if (asOpened.GetOutlineRings().empty() ||
            !model::IsBoxInsideRings(asOpened.GetOutlineRings(), model::CourtyardBox(asOpened, {cap.part}))) {
            return std::nullopt;
        }
        const model::Point at = asOpened.GetBoardPosition({cap.powerPad});
        std::optional<Choice> best;
        for (const std::uint32_t ic : ics) {
            for (const std::uint32_t pad : RailPins(*m_board, {ic}, {cap.power}, NetRole::k_Power)) {
                const model::Point p = asOpened.GetBoardPosition({pad});
                const auto distanceNm =
                    std::llround(std::hypot(static_cast<double>((p.x - at.x).GetValue()),
                                            static_cast<double>((p.y - at.y).GetValue())));
                if (!best || distanceNm < best->distanceNm) {
                    best = Choice{ic, pad, distanceNm};
                }
            }
        }
        return best;
    }

    // One capacitor at the supply pin nearest it on the board as opened.
    [[nodiscard]] DecouplingPair PairNearest(const Cap& cap, const Choice& choice, const std::size_t icCount,
                                             const bool isSameSheet) const
    {
        const model::Design& design = m_board->GetDesignConst();
        const bool isFar = choice.distanceNm > k_farNm.GetValue();
        std::string reason =
            std::format("{}: {}'s {} is the nearest {} supply pin to it on the board as opened ({:.1f} mm; "
                        "of {} with pins "
                        "on both{})",
                        Head(cap), design.partNames[choice.ic], PinText(design, choice.power),
                        design.netNames[cap.power], static_cast<double>(choice.distanceNm) / 1e6,
                        Plural(icCount, "IC"), isSameSheet ? " on its sheet" : "");
        if (isFar) {
            reason += std::format("; far for a decoupling capacitor (over {} mm), so a guess",
                                  k_farNm.GetValue() / 1'000'000);
        }
        return Finish(cap, choice.ic, choice.power, isFar, reason);
    }

    // The capacitors that share their ICs, spread over those ICs' supply pins in pin order.
    void Spread(const std::vector<Cap>& caps, const std::vector<std::uint32_t>& ics, const bool isSameSheet,
                std::vector<DecouplingPair>& pairs) const
    {
        const model::Design& design = m_board->GetDesignConst();
        std::vector<std::pair<std::uint32_t, std::uint32_t>> slots; // (IC, power pad)
        for (const std::uint32_t ic : ics) {
            for (const std::uint32_t pad : RailPins(*m_board, {ic}, {caps.front().power}, NetRole::k_Power)) {
                slots.emplace_back(ic, pad);
            }
        }
        const std::string& net = design.netNames[caps.front().power];
        const std::string owner = ics.size() == 1 ? design.partNames[ics.front()] : Plural(ics.size(), "IC");
        const std::string sheet = isSameSheet ? "on its sheet" : "none on its sheet";
        for (std::size_t k = 0; k < caps.size(); ++k) {
            const auto [ic, icPower] = slots[k % slots.size()];
            const std::string rank = caps.size() == 1
                                         ? "the only capacitor"
                                         : std::format("{} of {} capacitors", Ordinal(k + 1), caps.size());
            std::string reason = std::format("{}: {} over {} of {} ({}), so {}'s {}", Head(caps[k]), rank,
                                             Plural(slots.size(), net + " pin"), owner, sheet,
                                             design.partNames[ic], PinText(design, icPower));
            const bool isGuess = slots.size() > 1;
            if (isGuess) {
                reason += std::format("; a guess: {} could take it", Plural(slots.size(), "pin"));
            }
            pairs.push_back(Finish(caps[k], ic, icPower, isGuess, reason));
        }
    }

private:
    // "C5 (0.1uF) on +3V3 and GND", with "(value not read)" when the value text gave no capacitance.
    [[nodiscard]] std::string Head(const Cap& cap) const
    {
        const model::Design& design = m_board->GetDesignConst();
        return std::format("{} ({}{}) on {} and {}", design.partNames[cap.part], design.partValues[cap.part],
                           cap.isValueRead ? "" : ", value not read", design.netNames[cap.power],
                           design.netNames[cap.ground]);
    }

    // The pair, with the IC's ground pin nearest its power pin in the IC's own frame.
    [[nodiscard]] DecouplingPair Finish(const Cap& cap, const std::uint32_t ic, const std::uint32_t icPower,
                                        const bool isGuess, const std::string& reason) const
    {
        const model::Design& design = m_board->GetDesignConst();
        const std::uint32_t icGround =
            NearestInFrame(*m_board, RailPins(*m_board, {ic}, {cap.ground}, NetRole::k_Ground), icPower);
        return {{cap.part},
                {cap.powerPad},
                {cap.groundPad},
                {ic},
                {icPower},
                {icGround},
                {cap.power},
                {cap.ground},
                isGuess,
                reason + std::format("; ground {} is {}'s nearest to it", PinText(design, icGround),
                                     design.partNames[ic])};
    }

    const model::Board* m_board; // never null
    std::vector<std::uint32_t> m_ics;
};

// The ICs and the decoupling capacitors, in natural refdes order; bulk capacitors go straight to `unpaired`.
std::pair<std::vector<Cap>, std::vector<std::uint32_t>> CollectParts(const model::Board& board,
                                                                     const std::span<const NetRoleInfo> roles,
                                                                     std::vector<UnpairedCap>& unpaired)
{
    const model::Design& design = board.GetDesignConst();
    std::vector<Cap> caps;
    std::vector<std::uint32_t> ics;
    for (const std::uint32_t part : PartsInNaturalOrder(board)) {
        const std::string& refdes = design.partRefdes[part];
        if ((HasRefdesLetters(refdes, "U") || HasRefdesLetters(refdes, "IC")) &&
            board.GetPadCount({part}) >= 3) {
            ics.push_back(part);
        }
        std::optional<Cap> cap = AsDecouplingCap(board, roles, part);
        if (!cap) {
            continue;
        }
        const std::optional<double> farads = CapacitanceFarads(design.partValues[part]);
        if (farads && IsBulk(*farads)) {
            unpaired.push_back(
                {{part},
                 true,
                 std::format("bulk ({}, at least 10 uF) on {} and {}: listed, not pulled to a pin",
                             design.partValues[part], design.netNames[cap->power],
                             design.netNames[cap->ground])});
            continue;
        }
        cap->isValueRead = farads.has_value();
        caps.push_back(*cap);
    }
    return {caps, ics};
}

} // namespace

bool HasRefdesLetters(const std::string_view refdes, const std::string_view letters) noexcept
{
    return refdes.size() > letters.size() && refdes.starts_with(letters) && refdes[letters.size()] >= '0' &&
           refdes[letters.size()] <= '9';
}

std::vector<std::uint32_t> PartsInNaturalOrder(const model::Board& board)
{
    std::vector<std::uint32_t> parts(board.PartCount());
    for (std::uint32_t p = 0; p < parts.size(); ++p) {
        parts[p] = p;
    }
    const std::vector<std::string>& names = board.GetDesignConst().partNames;
    std::ranges::sort(parts, [&names](const std::uint32_t a, const std::uint32_t b) {
        return core::NaturalLess(names[a], names[b]);
    });
    return parts;
}

DecouplingResult FindDecoupling(const model::Board& board, const std::span<const NetRoleInfo> roles,
                                const model::Board* asOpened)
{
    PB_PRECONDITION(roles.size() == board.NetCount(), "FindDecoupling: one role per net");
    PB_PRECONDITION(asOpened == nullptr || (asOpened->PartCount() == board.PartCount() &&
                                            asOpened->PadCount() == board.PadCount()),
                    "FindDecoupling: the board as opened has other parts");
    const model::Design& design = board.GetDesignConst();
    DecouplingResult result;
    const auto [caps, ics] = CollectParts(board, roles, result.unpaired);
    const Pairer pairer(board, ics);
    // Capacitors to spread that share their ICs (and so their rail), in the order the first of them comes.
    using Key = std::tuple<std::uint32_t, std::uint32_t, std::vector<std::uint32_t>>;
    std::map<Key, std::vector<Cap>> groups;
    std::vector<Key> order;
    std::map<Key, bool> isSameSheet;
    for (const Cap& cap : caps) {
        auto [candidates, sameSheet] = pairer.IcsFor(cap);
        if (candidates.empty()) {
            result.unpaired.push_back({{cap.part},
                                       false,
                                       std::format("no IC (refdes U or IC) has pins on both {} and {}",
                                                   design.netNames[cap.power], design.netNames[cap.ground])});
            continue;
        }
        if (const std::optional<Choice> nearest =
                asOpened != nullptr ? pairer.NearestAsOpened(*asOpened, cap, candidates) : std::nullopt) {
            result.pairs.push_back(pairer.PairNearest(cap, *nearest, candidates.size(), sameSheet));
            continue;
        }
        const Key key(cap.power, cap.ground, std::move(candidates));
        if (!groups.contains(key)) {
            order.push_back(key);
            isSameSheet[key] = sameSheet;
        }
        groups[key].push_back(cap);
    }
    for (const Key& key : order) {
        pairer.Spread(groups[key], std::get<2>(key), isSameSheet[key], result.pairs);
    }
    const auto byCap = [&design](const auto& a, const auto& b) {
        return core::NaturalLess(design.partNames[a.cap.value], design.partNames[b.cap.value]);
    };
    std::ranges::stable_sort(result.pairs, byCap);
    std::ranges::stable_sort(result.unpaired, byCap);
    return result;
}

} // namespace perfboard::analysis
