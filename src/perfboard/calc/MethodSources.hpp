// The documents the calculators' methods come from (SK-T2: docs/research/calc-sources/README.md has each
// one's file, hash, pages and quotes; scripts/get-calc-sources.sh fetches them). One constant per document
// and place, so a reply and its test cite the same text. A method is built only with a worked example from
// a real source.

#pragma once

#include "perfboard/calc/Cited.hpp"

#include <string>
#include <string_view>

namespace perfboard::calc {

// A source as a constant (a Source with no quote).
struct MethodSource
{
    std::string_view kind;
    std::string_view title;
    std::string_view locator;
};

[[nodiscard]] inline Source ToSource(const MethodSource& source)
{
    return Source{std::string(source.kind), std::string(source.title), std::string(source.locator), {}};
}

// Crystal load capacitors: ST AN2867 Rev 25 (13 October 2026) §3.3, CL = CL1·CL2/(CL1 + CL2) + Cs (p. 12);
// its example, CL 15 pF and Cs 5 pF give CL1 = CL2 = 20 pF (p. 13). Rev 10 has the same text and example.
inline constexpr MethodSource k_an2867LoadCapacitance{"app_note", "STMicroelectronics AN2867 Rev 25",
                                                      "§3.3, p. 12–13"};

// Regulator heat, linear: TI SBVA027 §2 (the TPS73401 at 200 °C/W and 250 mA, from 85 °C to 125 °C, needs a
// drop of "less than 0.8 V", p. 3).
inline constexpr std::string_view k_sbva027Title = "TI SBVA027";
inline constexpr MethodSource k_sbva027Procedure{"app_note", k_sbva027Title, "§2, Eq. 1–3, p. 2–3"};
inline constexpr MethodSource k_sbva027Dissipation{"app_note", k_sbva027Title, "§2, Eq. 1, p. 2"};
inline constexpr MethodSource k_sbva027Junction{"app_note", k_sbva027Title, "§2, Eq. 2, p. 2"};
inline constexpr MethodSource k_sbva027SafeArea{"app_note", k_sbva027Title, "§2, Eq. 3, p. 2–3"};
// A linear regulator's input current, its output current plus its own (Figure 2's currents, Eq. 1's power).
inline constexpr MethodSource k_sbva027InputCurrent{"app_note", k_sbva027Title,
                                                    "§2, Figure 2 and Eq. 1, p. 2"};

// Regulator heat, switching: the TI LM26420 datasheet (SNVS579L), Table 3, p. 25 (5 V to 1.2 V at 2 A: 384 mW
// lost, 86.2 %, 304 mW in the chip) and §10.3.2, p. 35 (42.8 °C/W, so 112.0 °C is the hottest ambient for a
// 125 °C junction).
inline constexpr std::string_view k_lm26420Title = "TI LM26420 (SNVS579L)";
inline constexpr MethodSource k_lm26420Efficiency{"datasheet", k_lm26420Title,
                                                  "§8.2.1.2.5, Eq. 17–18, p. 23"};
inline constexpr MethodSource k_lm26420ChipLoss{"datasheet", k_lm26420Title, "§8.2.1.2.5, Eq. 33–34, p. 24"};
inline constexpr MethodSource k_lm26420Losses{"datasheet", k_lm26420Title,
                                              "§8.2.1.2.5, Eq. 17–18 and 33–34, Table 3, p. 23–25"};
inline constexpr MethodSource k_lm26420ThetaJa{"datasheet", k_lm26420Title, "§10.3, Eq. 36, p. 34"};
inline constexpr MethodSource k_lm26420MaxAmbient{"datasheet", k_lm26420Title, "§10.3.2, Eq. 43–44, p. 35"};
inline constexpr MethodSource k_lm26420Thermal{"datasheet", k_lm26420Title,
                                               "§10.3, Eq. 36 and 43–44, p. 33–35"};
// TI SNVA951 §9, p. 17–19 (LMR33630, 24 V to 3.3 V, 3 A at 85 %: "about 1.7 W", 0.13 W in the inductor, θJA
// at most "about 25°C/W"); §3.3, Eq. 2–3, p. 3.
inline constexpr MethodSource k_snva951MaxThetaJa{"app_note", "TI SNVA951", "§9, p. 17–19"};
// A switcher's efficiency at each load: the LM26420's "Efficiency vs Load" curves.
inline constexpr MethodSource k_lm26420EfficiencyCurves{"datasheet", k_lm26420Title,
                                                        "§6.6, Figures 1–10, p. 8–9"};

// Average current, the power budget's averaging and battery life: TI SWRA478D §6.3.3 (a CC26xx Bluetooth Low
// Energy connection: 9.74 µA, Eq. 4; 230 mAh lasts 23613 h, Eq. 6; the spreadsheet's eight states give
// 3.619931546 mA in the event and 0.009741 mA with standby, p. 24).
inline constexpr std::string_view k_swra478Title = "TI SWRA478D";
inline constexpr MethodSource k_swra478Averaging{"app_note", k_swra478Title, "§6.3.3, Eq. 1 and 3, p. 23"};
inline constexpr MethodSource k_swra478AverageCurrent{"app_note", k_swra478Title,
                                                      "§6.3.3, Eq. 1–4 and the spreadsheet, p. 23–24"};
inline constexpr MethodSource k_swra478BatteryLife{"app_note", k_swra478Title,
                                                   "§6.3.3, Eq. 5–6 and the spreadsheet, p. 24"};
// A coin cell's capacity under pulsed loads, its internal resistance, and the cold: TI SWRA349 (p. 4, 6, 9).
inline constexpr MethodSource k_swra349{"app_note", "TI SWRA349", "p. 4–9"};

// Track width: Douglas G. Brooks with Johannes Adam, a fit of IPC-2152's charts. Their calculator (§6,
// Figures 6-1 and 6-2, p. 33): a 100 mil wide, 2 oz track carrying 10 A rises 39.97 °C on an outer layer
// and 33.22 °C on an inner one, with 2 oz taken as 2.70 mil.
inline constexpr std::string_view k_brooksAdamTitle =
    "Brooks and Adam, Trace Currents and Temperatures Revisited (2015)";
inline constexpr MethodSource k_brooksAdamOuter{"paper", k_brooksAdamTitle, "§3, Eq. 3-2, p. 11"};
inline constexpr MethodSource k_brooksAdamInner{"paper", k_brooksAdamTitle, "§3, Table 3-1, p. 15"};
// What else moves a track's rise: narrow tracks, length, planes, the board's material and the copper's
// resistivity (§5, Table 5-1).
inline constexpr MethodSource k_brooksAdamSensitivities{"paper", k_brooksAdamTitle, "§5, p. 25–31"};

// A step that is plain arithmetic on cited numbers (a sum, a product, the largest, hours to days) cites the
// calculation itself: kind "calc", title its method version.
[[nodiscard]] inline Source Arithmetic(const std::string_view methodVersion)
{
    return Source{"calc", std::string(methodVersion), "arithmetic on the cited inputs", {}};
}

} // namespace perfboard::calc
