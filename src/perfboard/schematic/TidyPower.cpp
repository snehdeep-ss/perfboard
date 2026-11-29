// One unit's power pins in the readable drawing: their stubs, power symbols and PWR_FLAGs (M8b2-T6a-1, T2.9
// A13). See TidyUnit.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyUnit.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace perfboard::schematic::tidy_detail {

std::vector<Direction> PowerWays(const PinPlace& pin)
{
    std::vector<Direction> ways;
    for (const Direction way : {PowerBodyDirection(PowerShapeOf(pin.net)), pin.outward,
                                TurnedQuarter(pin.outward, 1), TurnedQuarter(pin.outward, 3)}) {
        if (way != Opposite(pin.outward) && std::ranges::find(ways, way) == ways.end()) {
            ways.push_back(way);
        }
    }
    return ways;
}

namespace {

// A power symbol's or a flag's place: its body box, its Value field's box and the field's form.
struct SymbolPlace
{
    Box body;
    Box value;
};

// The first free place of a power symbol (`isFlag`: a PWR_FLAG) at `at` pointing `way`: its Value along its
// body when free (no wider than the pitch of two pins, so it stays off its neighbours' lanes), else across it
// (the library's look); none overlapping `avoid`.
std::optional<SymbolPlace> FreeSymbol(const UnitContext& context, const PinPlace& pin, const bool isFlag,
                                      const PointNm at, const Direction way, const std::vector<Box>& avoid)
{
    const Box body = isFlag ? PwrFlagBodyBoxNm(at, way) : PowerBodyBoxNm(pin.net, at, way);
    const auto isClear = [&](const Box& box) {
        return context.IsFree(FootBox{box, BoxKind::k_Power, pin.net, {}}) &&
               std::ranges::none_of(avoid, [&box](const Box& other) { return Overlaps(other, box); });
    };
    if (!isClear(body)) {
        return std::nullopt;
    }
    for (const ValueForm form : {ValueForm::k_Along, ValueForm::k_Across}) {
        const Box value = isFlag ? PwrFlagValueBoxNm(at, way, form) : PowerValueBoxNm(pin.net, at, way, form);
        if (isClear(value)) {
            return SymbolPlace{body, value};
        }
    }
    return std::nullopt;
}

// Puts a power symbol or a flag and its Value field.
void PutSymbol(UnitContext& context, const PinPlace& pin, const DrawnKind kind, const PointNm at,
               const Direction way, const SymbolPlace& place)
{
    context.Put(FootBox{place.body, BoxKind::k_Power, pin.net, {}});
    context.Put(FootBox{place.value, BoxKind::k_Power, pin.net, {}});
    DrawnItem symbol = context.PinItem(kind, pin);
    symbol.aNm = at;
    symbol.direction = way;
    context.out.items.push_back(std::move(symbol));
    DrawnItem field = context.PinItem(DrawnKind::k_Field, pin);
    field.pin = PowerFieldName(kind, pin.pin.pin);
    field.text = kind == DrawnKind::k_PwrFlag ? std::string("PWR_FLAG") : pin.net;
    field.aNm = place.value.minNm;
    field.bNm = place.value.maxNm;
    context.out.items.push_back(std::move(field));
}

// A13: a power pin's stub and power symbol; a flagged pin also its PWR_FLAG on the stub, the symbol farther
// on. The stub grows step by step until both are free (the helper's reading for the lead: at A13's places
// KiCad's boxes would overlap a neighbour's label leaning toward the pin, the part's own body, and the flag
// its power symbol).
// A flag's free place at `at` on the stub: across the stub, one way or the other.
struct FlagPlace
{
    Direction way = Direction::k_Up;
    SymbolPlace place;
};
std::optional<FlagPlace> FreeFlag(const UnitContext& context, const PinPlace& pin, const PointNm at)
{
    for (const std::int32_t quarter : {1, 3}) {
        const Direction way = TurnedQuarter(pin.outward, quarter);
        if (const std::optional<SymbolPlace> place = FreeSymbol(context, pin, true, at, way, {})) {
            return FlagPlace{way, *place};
        }
    }
    return std::nullopt;
}

// A power symbol's free place on the stub at `at` (with a flag there, one step or more past it), in A13's
// ways: the stub's length, the symbol's point and way, its boxes.
struct PowerPlace
{
    std::int32_t stubSteps = 0;
    PointNm atNm;
    Direction way = Direction::k_Up;
    SymbolPlace place;
};
std::optional<PowerPlace> FreePowerPast(const UnitContext& context, const PinPlace& pin,
                                        const std::int32_t at, const std::optional<FlagPlace>& flag)
{
    const std::vector<Box> avoid =
        flag ? std::vector<Box>{flag->place.body, flag->place.value} : std::vector<Box>{};
    const std::int32_t firstGap = flag ? 1 : 0;
    const std::int32_t lastGap = flag ? k_maxFlagGapSteps : 0;
    for (std::int32_t gap = firstGap; gap <= lastGap && StubIsFree(context, pin, at + gap); ++gap) {
        const PointNm symbolNm = Step(pin.atNm, pin.outward, (at + gap) * k_gridNm);
        for (const Direction way : PowerWays(pin)) {
            if (const std::optional<SymbolPlace> place =
                    FreeSymbol(context, pin, false, symbolNm, way, avoid)) {
                return PowerPlace{at + gap, symbolNm, way, *place};
            }
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<SchErrorInfo> AddPower(UnitContext& context, PinPlace& pin, const bool isFlagged)
{
    for (std::int32_t at = k_stubSteps; at <= k_stubSteps + k_maxStubGrowSteps; ++at) {
        const PointNm flagNm = Step(pin.atNm, pin.outward, at * k_gridNm);
        const std::optional<FlagPlace> flag = isFlagged ? FreeFlag(context, pin, flagNm) : std::nullopt;
        if (isFlagged && !flag) {
            continue;
        }
        const std::optional<PowerPlace> power = FreePowerPast(context, pin, at, flag);
        if (!power) {
            continue;
        }
        PutStub(context, pin, power->stubSteps);
        PutSymbol(context, pin, DrawnKind::k_PowerSymbol, power->atNm, power->way, power->place);
        if (flag) {
            PutSymbol(context, pin, DrawnKind::k_PwrFlag, flagNm, flag->way, flag->place);
        }
        return std::nullopt;
    }
    return Overlap(*context.part, std::format("pin {}'s power symbol finds no free place", pin.pin.pin));
}

} // namespace perfboard::schematic::tidy_detail
