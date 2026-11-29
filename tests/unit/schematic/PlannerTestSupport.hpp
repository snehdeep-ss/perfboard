// Made-up symbols, a made-up project library and short ways to build schematic transactions, for the
// planner's tests (M8b-T5).

#pragma once

#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/Validate.hpp"

#include <format>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

// A symbol's text as KiCad writes it, with one unit and these pins ({number, electrical type}); `extra` goes
// in the symbol, `pinExtra` in every pin.
inline std::string SymbolText(const std::string& name,
                              const std::vector<std::pair<std::string, std::string>>& pins,
                              const std::string& extra = "", const std::string& pinExtra = "")
{
    const std::size_t colon = name.find(':');
    const std::string item = colon == std::string::npos ? name : name.substr(colon + 1);
    std::string text =
        std::format("(symbol \"{}\" {}\n  (property \"Reference\" \"X\")\n  (property \"Value\" \"{}\")\n"
                    "  (symbol \"{}_1_1\"\n",
                    name, extra, item, item);
    for (const auto& [number, type] : pins) {
        text += std::format("    (pin {} line (at 0 0 0) (length 2.54) {} (name \"P{}\") (number \"{}\"))\n",
                            type, pinExtra, number, number);
    }
    return text + "  )\n)\n";
}

// The project's made-up library: Device:R, Device:C, Connector:Conn_01x02, Regulator:LDO (1 IN power_in,
// 2 GND power_in, 3 OUT power_out), MCU:Chip (1 VDD power_in, 2 GND power_in, 3 IO bidirectional, 4 IN
// input).
inline std::optional<std::string> MadeUpLibrary(const std::string& libId)
{
    static const std::map<std::string, std::string> library = {
        {"Device:R", SymbolText("Device:R", {{"1", "passive"}, {"2", "passive"}})},
        {"Device:C", SymbolText("Device:C", {{"1", "passive"}, {"2", "passive"}})},
        {"Connector:Conn_01x02", SymbolText("Connector:Conn_01x02", {{"1", "passive"}, {"2", "passive"}})},
        {"Regulator:LDO",
         SymbolText("Regulator:LDO", {{"1", "power_in"}, {"2", "power_in"}, {"3", "power_out"}})},
        {"MCU:Chip",
         SymbolText("MCU:Chip",
                    {{"1", "power_in"}, {"2", "power_in"}, {"3", "bidirectional"}, {"4", "input"}})},
    };
    const auto found = library.find(libId);
    if (found == library.end()) {
        return std::nullopt;
    }
    return found->second;
}

inline SchOp Op(std::string opId, SchOpKind kind)
{
    return SchOp{std::move(opId), "", {}, std::move(kind)};
}

inline SchOp AddFromLibrary(std::string opId, std::string prefix, std::string libId,
                            std::map<std::string, std::string> fields = {}, std::string sheet = "")
{
    return Op(std::move(opId),
              AddSymbol{std::move(prefix), std::move(libId), "", std::move(sheet), std::move(fields)});
}

inline SchematicTransaction Transaction(std::vector<SchOp> ops, const bool isPartialAllowed = false)
{
    SchematicTransaction transaction;
    transaction.ops = std::move(ops);
    transaction.isPartialAllowed = isPartialAllowed;
    return transaction;
}

inline SchematicPlan Plan(const SchematicTransaction& transaction, const Design& design = {})
{
    return PlanSchematicTransaction(transaction, design, 0, MadeUpLibrary);
}

// Plans and checks that every op was accepted and that the design after passes Validate.
inline SchematicPlan PlanAccepted(const SchematicTransaction& transaction, const Design& design = {})
{
    SchematicPlan plan = Plan(transaction, design);
    EXPECT_FALSE(plan.transactionError.has_value());
    for (const SchOpResult& result : plan.results) {
        EXPECT_EQ(result.status, SchOpResult::Status::k_Ok)
            << result.opId << ": " << (result.error ? result.error->code + " " + result.error->message : "");
    }
    EXPECT_EQ(Validate(plan.designAfter), std::vector<DesignProblem>{});
    return plan;
}

// An op's error, or an empty one when it has none (the board planner's tests do the same).
inline SchErrorInfo ErrorOf(const SchOpResult& result)
{
    return result.error.value_or(SchErrorInfo{});
}

// The code a single-op transaction is refused with ("" when accepted).
inline std::string RefusalOf(const SchOp& op, const Design& design = {})
{
    const SchematicPlan plan = Plan(Transaction({op}), design);
    if (plan.transactionError) {
        return "transaction:" + plan.transactionError->code;
    }
    return ErrorOf(plan.results.at(0)).code;
}

} // namespace perfboard::schematic::test_support
