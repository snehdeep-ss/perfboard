#include "DrawingSupport.hpp"

#include "perfboard/schematic/TransactionJson.hpp"

#include <cstdlib>
#include <format>
#include <gtest/gtest.h>
#include <string>
#include <sys/wait.h>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::test_schematics {

namespace {

// One property as KiCad writes it, in one line.
std::string Property(const std::string_view name, const std::string_view value, const std::string_view at,
                     const bool isHidden)
{
    return std::format("\t(property \"{}\" \"{}\" (at {}) (effects (font (size 1.27 1.27)){}))\n", name,
                       value, at, isHidden ? " (hide yes)" : "");
}

std::string Pin(const std::string_view at, const std::string_view length, const std::string_view number)
{
    return std::format(
        "\t\t(pin passive line (at {}) (length {}) (name \"~\" (effects (font (size 1.27 1.27)))) "
        "(number \"{}\" (effects (font (size 1.27 1.27)))))\n",
        at, length, number);
}

// A two-pin symbol: its properties, a body rectangle and two pins.
std::string TwoPinSymbol(const std::string_view libId, const std::string_view reference,
                         const std::string_view value, const std::string_view body, const std::string& pins)
{
    const std::string_view item = libId.substr(libId.find(':') + 1);
    return std::format("(symbol \"{}\"\n\t(pin_names (offset 0))\n\t(exclude_from_sim no)\n\t(in_bom yes)\n"
                       "\t(on_board yes)\n",
                       libId) +
           Property("Reference", reference, "2.54 0 90", false) +
           Property("Value", value, "-2.54 0 90", false) + Property("Footprint", "", "0 0 0", true) +
           Property("Datasheet", "~", "0 0 0", true) +
           Property("Description", std::string(value) + ", drawn for perfboard's tests", "0 0 0", true) +
           std::format(
               "\t(symbol \"{}_0_1\"\n\t\t(rectangle (start {}) (stroke (width 0.254) (type default)) "
               "(fill (type none)))\n\t)\n",
               item, body) +
           std::format("\t(symbol \"{}_1_1\"\n", item) + pins + "\t)\n\t(embedded_fonts no)\n)\n";
}

} // namespace

std::string ResistorText()
{
    return TwoPinSymbol("Device:R", "R", "R", "-1.016 -2.54) (end 1.016 2.54",
                        Pin("0 3.81 270", "1.27", "1") + Pin("0 -3.81 90", "1.27", "2"));
}

std::string CapacitorText()
{
    return TwoPinSymbol("Device:C", "C", "C", "-2.032 -0.508) (end 2.032 0.508",
                        Pin("0 3.81 270", "2.794", "1") + Pin("0 -3.81 90", "2.794", "2"));
}

std::string ConnectorText()
{
    return TwoPinSymbol("Connector:Conn_01x02", "J", "Conn_01x02", "-1.27 -3.81) (end 1.27 1.27",
                        Pin("-5.08 0 0", "3.81", "1") + Pin("-5.08 -2.54 0", "3.81", "2"));
}

std::string OddText()
{
    return TwoPinSymbol("Test:Odd", "U", "Odd", "-2.54 -2.54) (end 2.54 2.54",
                        Pin("-5.08 2.54 0", "2.54", "1") + Pin("5.08 -1.27 180", "2.54", "2") +
                            Pin("-1.27 5.08 270", "2.54", "3"));
}

std::string JsonQuote(const std::string_view text)
{
    std::string quoted = "\"";
    for (const char c : text) {
        switch (c) {
        case '"':
            quoted += "\\\"";
            break;
        case '\\':
            quoted += "\\\\";
            break;
        case '\n':
            quoted += "\\n";
            break;
        case '\t':
            quoted += "\\t";
            break;
        default:
            quoted += c;
            break;
        }
    }
    return quoted + "\"";
}

schematic::SchematicTransaction Transaction(const std::string_view jsonLine)
{
    auto read = schematic::ReadTransactionJson(jsonLine);
    if (const auto* reason = std::get_if<std::string>(&read)) {
        ADD_FAILURE() << "not a transaction: " << *reason << "\n" << jsonLine;
        return {};
    }
    return std::get<schematic::SchematicTransaction>(std::move(read));
}

std::string Describe(const schematic::TransactionReport& report)
{
    return schematic::ToJsonLine(0, report);
}

std::string AddSymbol(const std::string& opId, const std::string& prefix, const std::string& text)
{
    return std::format(R"({{"op_id":"{}","add_symbol":{{"refdes_prefix":"{}","symbol_text":{}}}}})", opId,
                       prefix, JsonQuote(text));
}

std::string Connect(const std::string& opId, const std::string& net,
                    const std::vector<std::pair<std::string, std::string>>& pins)
{
    std::string list;
    for (const auto& [ref, pin] : pins) {
        list += std::format(R"({}{{"ref":"{}","pin":"{}"}})", list.empty() ? "" : ",", ref, pin);
    }
    return std::format(R"({{"op_id":"{}","connect":{{"net":"{}","pins":[{}]}}}})", opId, net, list);
}

std::string Line(const std::vector<std::string>& ops)
{
    std::string list;
    for (const std::string& op : ops) {
        list += (list.empty() ? "" : ",") + op;
    }
    return R"({"intent":"test","ops":[)" + list + "]}";
}

// The task's small transactions, as the worker reads them: a resistor and a capacitor on +3V3, GND and SIG; a
// second resistor; it removed again; SIG renamed OUT (its label's text changes); a capacitor named by its
// library name (its text was given before), on OUT, its other pin marked no-connect.
std::vector<std::string> SmallTransactions()
{
    return {
        Line({AddSymbol("r", "R", ResistorText()), AddSymbol("c", "C", CapacitorText()),
              Connect("supply", "+3V3", {{"@r", "1"}, {"@c", "1"}}), Connect("ground", "GND", {{"@r", "2"}}),
              Connect("signal", "SIG", {{"@c", "2"}})}),
        Line({AddSymbol("r2", "R", ResistorText()), Connect("g2", "GND", {{"@r2", "2"}}),
              Connect("s2", "SIG", {{"@r2", "1"}})}),
        Line({R"({"op_id":"rm","remove_symbol":{"symbol":"R2"}})"}),
        Line({R"({"op_id":"rename","name_net":{"old_name":"SIG","new_name":"OUT"}})"}),
        Line({R"({"op_id":"c2","add_symbol":{"refdes_prefix":"C","symbol_lib_id":"Device:C"}})",
              Connect("o", "OUT", {{"@c2", "1"}}),
              R"({"op_id":"nc","mark_no_connect":{"pin":{"ref":"@c2","pin":"2"}}})"}),
    };
}

// The task's small transactions need the connector's text once before it is named by its library name.
std::string ConnectorFirst()
{
    return Line({AddSymbol("j0", "J", ConnectorText()), Connect("p", "+5V", {{"@j0", "1"}}),
                 Connect("g", "GND", {{"@j0", "2"}})});
}

std::filesystem::path WorkerProgram()
{
    return PERFBOARD_SCHEMATIC_PROGRAM;
}

int RunWorker(const std::vector<std::string>& arguments, const std::filesystem::path& dataFolder,
              const std::filesystem::path& outputFile)
{
    std::string command =
        std::format("PERFBOARD_ENGINE_DATA='{}' '{}'", dataFolder.string(), WorkerProgram().string());
    for (const std::string& argument : arguments) {
        command += std::format(" '{}'", argument);
    }
    command += std::format(" > '{}' 2>&1", outputFile.string());
    // A second process of the worker, by the test's own shell line (no input from outside).
    // NOLINTNEXTLINE(cert-env33-c,concurrency-mt-unsafe): one process at a time, on the test's own files.
    const int status = std::system(command.c_str());
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1; // NOLINT(hicpp-signed-bitwise): POSIX's macros
}

} // namespace perfboard::test_schematics
