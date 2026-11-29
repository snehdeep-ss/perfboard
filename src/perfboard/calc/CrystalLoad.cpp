#include "perfboard/calc/CrystalLoad.hpp"

#include "perfboard/calc/InputChecks.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <array>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace perfboard::calc {

CalcOutcome<CrystalLoadResult> CalculateCrystalLoad(const CrystalLoadRequest& request)
{
    const std::array slots{
        InputSlot{"crystal_load.load_capacitance_pf", "pF", &request.loadCapacitancePf, InputUse::k_Required,
                  Range::k_AboveZero, "CL is on the crystal's datasheet"},
        InputSlot{"crystal_load.stray_capacitance_pf", "pF", &request.strayCapacitancePf,
                  InputUse::k_Required, Range::k_ZeroOrMore,
                  "Cs is a few pF: the microcontroller's datasheet gives its pins', and the board adds some"},
    };
    if (std::optional<Refusal> refusal = CheckSources(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckGiven(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckRanges(slots)) {
        return std::move(*refusal);
    }
    const double loadPf = GivenValue(request.loadCapacitancePf);
    const double strayPf = GivenValue(request.strayCapacitancePf);
    if (strayPf >= loadPf) {
        return RefuseValue(
            slots[1], std::format("it must be below the load capacitance, {} pF", loadPf),
            "no pair of capacitors can give this crystal its load on this board: check Cs, or pick "
            "a crystal with a larger CL");
    }

    const double eachPf = 2.0 * (loadPf - strayPf);
    if (!std::isfinite(eachPf)) {
        return RefuseTooLarge("crystal_load");
    }
    Calculation<CrystalLoadResult> calculation;
    calculation.result.eachCapacitorPf = eachPf;
    CalcReport& report = calculation.report;
    report.methodVersion = k_crystalLoadVersion;
    report.methodSources = {ToSource(k_an2867LoadCapacitance)};
    report.steps = {CalcStep{"each_capacitor_pf",
                             "CL1 = CL2 = 2 × (CL − Cs), from CL = CL1·CL2/(CL1 + CL2) + Cs", eachPf, "pF",
                             ToSource(k_an2867LoadCapacitance)}};
    report.inputs = EchoInputs(slots);
    report.warnings = {
        "Cs is the microcontroller's pin capacitance plus the board's (ST AN2867 Rev 25, p. 11), and it "
        "varies with \"PCB manufacturing process deviation\" (p. 28): take the pins' value from the "
        "microcontroller's datasheet and add the board's.",
        "The circuit must show the crystal the load capacitance it was adjusted for (AN2867 Rev 25, p. 12), "
        "or its frequency is off.",
        "(practice) Pick the nearest standard capacitor value, then check the frequency on the board.",
    };
    return calculation;
}

} // namespace perfboard::calc
