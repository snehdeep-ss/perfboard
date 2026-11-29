// Shared parts of the drawing's integration tests (M8b-T6): symbol texts of our own (a resistor, a capacitor,
// a two-pin connector, in KiCad's file form), transactions written as the worker's JSON lines, a new empty
// project to draw on, and the checks every accepted transaction must pass.
//
// No KiCad here.

#pragma once

#include "perfboard/schematic/SchematicTransaction.hpp"
#include "perfboard/schematic/TransactionReport.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::test_schematics {

// KiCad's resistor and capacitor geometry, drawn by us (pins 1 up, 2 down, 3.81 mm from the origin), and a
// 2-pin connector (pins on the left): each "(symbol \"lib:name\" ...)" as a schematic's lib_symbols has it.
[[nodiscard]] std::string ResistorText();
[[nodiscard]] std::string CapacitorText();
[[nodiscard]] std::string ConnectorText();
// M8b2-T6b: a symbol with no symmetry, so every turn and mirror puts its pins somewhere else: pin 1 on the
// left (-5.08, 2.54) pointing right, pin 2 on the right (5.08, -1.27) pointing left, pin 3 at the top
// (-1.27, 5.08) pointing down; a body rectangle.
[[nodiscard]] std::string OddText();

// A JSON string's quoted form (for writing transactions by hand in a test).
[[nodiscard]] std::string JsonQuote(std::string_view text);

// The transaction a JSON line holds; a failed GoogleTest assertion (and an empty transaction) if it doesn't.
[[nodiscard]] schematic::SchematicTransaction Transaction(std::string_view jsonLine);

// The report's refusal and findings as text, for a failure message.
[[nodiscard]] std::string Describe(const schematic::TransactionReport& report);

// Transactions as the worker's JSON lines: an AddSymbol op with a symbol text, a Connect op (pins as
// (reference or "@op_id", pin)), and a transaction of ops.
[[nodiscard]] std::string AddSymbol(const std::string& opId, const std::string& prefix,
                                    const std::string& text);
[[nodiscard]] std::string Connect(const std::string& opId, const std::string& net,
                                  const std::vector<std::pair<std::string, std::string>>& pins);
[[nodiscard]] std::string Line(const std::vector<std::string>& ops);

// The task's small transactions, in order: [0] R1 and C1 on +3V3, GND and SIG; [1] R2 on GND and SIG; [2] R2
// removed; [3] SIG renamed OUT (its label's text changes); [4] C2 named by its library name ("Device:C", its
// text given in [0]) on OUT, its pin 2 marked no-connect.
[[nodiscard]] std::vector<std::string> SmallTransactions();
// J1, a connector feeding +5V and GND (so both get a PWR_FLAG).
[[nodiscard]] std::string ConnectorFirst();

// The path of the worker program (perfboard-schematic) the tests run as a second process.
[[nodiscard]] std::filesystem::path WorkerProgram();

// Runs the worker program as a second process with `arguments` (each quoted for the shell here), its KiCad
// settings in `dataFolder` (PERFBOARD_ENGINE_DATA), its stdout and stderr into `outputFile`. Returns its exit
// code (-1 if it did not exit normally).
[[nodiscard]] int RunWorker(const std::vector<std::string>& arguments,
                            const std::filesystem::path& dataFolder, const std::filesystem::path& outputFile);

} // namespace perfboard::test_schematics
