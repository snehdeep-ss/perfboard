// The M8b plan's exit check 5 generator (M8b-T7), shared by the KiCad-free step-by-step test (M8b2-T7,
// StepDrawingPropertyTest.cpp) and the worker's undo and replay test (tests/integration/kicad_sch/
// UndoReplayTest.cpp): seeded transactions on the design as it is, as the worker reads them (JSON lines):
// adds of resistors and capacitors with the design's own symbol texts, removes, connects, renames, no-connect
// marks. The planner refuses some. Only the raw output of the engine is used (std::mt19937_64 is the same
// everywhere; the standard's distributions are not), so the same seed gives the same lines. No KiCad.
#pragma once

#include "perfboard/schematic/Design.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_generator {

// `text` as a JSON string, quotes included.
inline std::string JsonQuote(const std::string_view text)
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
        }
    }
    return quoted + "\"";
}

// A connect op of `pins` (ref, pin) to `net`.
inline std::string ConnectOp(const std::string& opId, const std::string& net,
                             const std::vector<std::pair<std::string, std::string>>& pins)
{
    std::string list;
    for (const auto& [ref, pin] : pins) {
        list += std::format(R"({}{{"ref":"{}","pin":"{}"}})", list.empty() ? "" : ",", ref, pin);
    }
    return std::format(R"({{"op_id":"{}","connect":{{"net":"{}","pins":[{}]}}}})", opId, net, list);
}

// A transaction's JSON line of `ops`.
inline std::string TransactionLine(const std::vector<std::string>& ops)
{
    std::string list;
    for (const std::string& op : ops) {
        list += (list.empty() ? "" : ",") + op;
    }
    return R"({"intent":"test","ops":[)" + list + "]}";
}

class Generator
{
public:
    Generator(const std::uint64_t seed, std::string resistor, std::string capacitor)
        : m_random(seed), m_resistor(std::move(resistor)), m_capacitor(std::move(capacitor))
    {
    }

    // A number from 0 to n - 1 (n > 0).
    std::uint64_t Pick(const std::uint64_t n) { return m_random() % n; }

    // One transaction as a JSON line.
    std::string Next(const Design& design)
    {
        switch (Pick(6)) {
        case 0:
            return AddPart(design, "R", m_resistor);
        case 1:
            return AddPart(design, "C", m_capacitor);
        case 2:
            return Remove(design);
        case 3:
            return ConnectPin(design);
        case 4:
            return Rename(design);
        default:
            return MarkNoConnect(design);
        }
    }

    // One op alone (exit check 7's "one op"): a resistor or capacitor added with no net, or one pin put on a
    // net.
    std::string NextSingleOp(const Design& design)
    {
        if (Pick(2) == 0) {
            return TransactionLine(
                {std::format(R"({{"op_id":"a","add_symbol":{{"refdes_prefix":"{}","symbol_text":{}}}}})",
                             Pick(2) == 0 ? "R" : "C", JsonQuote(Pick(2) == 0 ? m_resistor : m_capacitor))});
        }
        return ConnectPin(design);
    }

private:
    std::string NewNetName() { return std::format("T7N{}", ++m_names); }

    // An existing net with a name (3 times in 4) or a new one. A net with no name (an engine name, "N$3",
    // Q99) can't be named in a Connect, so it is not picked here.
    std::string SomeNet(const Design& design)
    {
        std::vector<const Net*> named;
        for (const Net& net : design.nets) {
            if (!IsEngineNetName(net.name)) {
                named.push_back(&net);
            }
        }
        if (named.empty() || Pick(4) == 0) {
            return NewNetName();
        }
        return named[Pick(named.size())]->name;
    }

    std::string AddPart(const Design& design, const std::string& prefix, const std::string& text)
    {
        std::string sheet;
        if (!design.sheets.empty() && Pick(3) != 0) {
            sheet = design.sheets[Pick(design.sheets.size())].name;
        }
        const std::string add = std::format(
            R"({{"op_id":"a","add_symbol":{{"refdes_prefix":"{}","symbol_text":{},"sheet":"{}"}}}})", prefix,
            JsonQuote(text), sheet);
        return TransactionLine({add, ConnectOp("p1", SomeNet(design), {{"@a", "1"}}),
                                ConnectOp("p2", SomeNet(design), {{"@a", "2"}})});
    }

    std::string Remove(const Design& design)
    {
        std::vector<std::string> passives;
        for (const Part& part : design.parts) {
            if (part.refdes.starts_with('R') || part.refdes.starts_with('C')) {
                passives.push_back(part.refdes);
            }
        }
        if (passives.empty()) {
            return AddPart(design, "R", m_resistor);
        }
        return TransactionLine({std::format(R"({{"op_id":"rm","remove_symbol":{{"symbol":"{}"}}}})",
                                            passives[Pick(passives.size())])});
    }

    // A random pin of a random part, or nothing when the design has no part with a pin.
    std::optional<std::pair<std::string, std::string>> SomePin(const Design& design)
    {
        if (design.parts.empty()) {
            return std::nullopt;
        }
        const Part& part = design.parts[Pick(design.parts.size())];
        if (part.pins.empty()) {
            return std::nullopt;
        }
        return std::pair{part.refdes, part.pins[Pick(part.pins.size())].number};
    }

    std::string ConnectPin(const Design& design)
    {
        const auto pin = SomePin(design);
        if (!pin) {
            return AddPart(design, "C", m_capacitor);
        }
        return TransactionLine({ConnectOp("c", SomeNet(design), {*pin})});
    }

    std::string Rename(const Design& design)
    {
        if (design.nets.empty()) {
            return AddPart(design, "R", m_resistor);
        }
        return TransactionLine(
            {std::format(R"({{"op_id":"n","name_net":{{"old_name":{},"new_name":"{}"}}}})",
                         JsonQuote(design.nets[Pick(design.nets.size())].name), NewNetName())});
    }

    std::string MarkNoConnect(const Design& design)
    {
        const auto pin = SomePin(design);
        if (!pin) {
            return AddPart(design, "R", m_resistor);
        }
        return TransactionLine(
            {std::format(R"({{"op_id":"nc","mark_no_connect":{{"pin":{{"ref":"{}","pin":"{}"}}}}}})",
                         pin->first, pin->second)});
    }

    std::mt19937_64 m_random;
    std::string m_resistor;
    std::string m_capacitor;
    std::uint64_t m_names = 0;
};

} // namespace perfboard::schematic::test_generator
