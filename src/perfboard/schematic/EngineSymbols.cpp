// The engine's own symbols (power symbols and PWR_FLAG) and the angles kicad_sch gives drawn items. See
// SchematicDrawing.hpp for the KiCad facts behind them.

#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"

#include <format>

namespace perfboard::schematic {

namespace {

// A string as KiCad's s-expression files write it: in double quotes, with \" \\ \n \r \t.
std::string QuoteForKicad(const std::string_view text)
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
        case '\r':
            quoted += "\\r";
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

// A property as KiCad's demo writes one, in one line.
std::string Property(const std::string_view name, const std::string_view value, const std::string_view at,
                     const bool isHidden)
{
    return std::format("\t(property {} {}\n\t\t(at {})\n\t\t(effects\n\t\t\t(font\n\t\t\t\t(size 1.27 1.27)\n"
                       "\t\t\t)\n{}\t\t)\n\t)\n",
                       QuoteForKicad(name), QuoteForKicad(value), at, isHidden ? "\t\t\t(hide yes)\n" : "");
}

// The unturned body direction of PWR_FLAG: its diamond goes up the page (library y +3.81, as KiCad's). The
// power symbols' are PowerBodyDirection's.
constexpr Direction k_flagBodyDirection = Direction::k_Up;

// The drawn shapes of each power symbol shape, in the library's axes (y up), each a polyline of width 0.
std::string Polyline(const std::string_view points)
{
    return std::format("\t\t(polyline\n\t\t\t(pts\n\t\t\t\t{}\n\t\t\t)\n"
                       "\t\t\t(stroke\n\t\t\t\t(width 0)\n\t\t\t\t(type default)\n\t\t\t)\n"
                       "\t\t\t(fill\n\t\t\t\t(type none)\n\t\t\t)\n\t\t)\n",
                       points);
}

std::string ShapeLines(const PowerShape shape)
{
    switch (shape) {
    case PowerShape::k_Ground: // a line down and a bar (KiCad's demo GND as part 1 drew it)
        return Polyline("(xy 0 0) (xy 0 -1.27)") + Polyline("(xy -1.27 -1.27) (xy 1.27 -1.27)");
    case PowerShape::k_NegativeRail: // a line down and a triangle pointing down
        return Polyline("(xy 0 0) (xy 0 -1.27)") +
               Polyline("(xy -0.762 -1.27) (xy 0.762 -1.27) (xy 0 -2.54) (xy -0.762 -1.27)");
    case PowerShape::k_PositiveRail: // a line up and an arrow head (KiCad's +3V3)
        return Polyline("(xy -0.762 1.27) (xy 0 2.54) (xy 0.762 1.27)") + Polyline("(xy 0 0) (xy 0 2.54)");
    }
    return {};
}
constexpr std::int32_t k_quarterTurnDdeg = 900;

} // namespace

std::string PowerSymbolLibId(const std::string_view netName)
{
    constexpr std::string_view k_libIdForbidden = "<>\"\\:\t\n\r_"; // KiCad's, and our own escape
    constexpr std::string_view k_hexDigits = "0123456789ABCDEF";
    constexpr unsigned char k_firstPrintable = 0x20;
    constexpr unsigned char k_delete = 0x7f;
    constexpr unsigned k_hexBase = 16;
    std::string libId = std::string(k_powerLibrary) + ":";
    for (const char c : netName) {
        const auto byte = static_cast<unsigned char>(c);
        if (k_libIdForbidden.find(c) != std::string_view::npos || byte < k_firstPrintable ||
            byte == k_delete) {
            libId += "_x";
            libId += k_hexDigits.at(byte / k_hexBase);
            libId += k_hexDigits.at(byte % k_hexBase);
        } else {
            libId += c;
        }
    }
    return libId;
}

PowerShape PowerShapeOf(const std::string_view netName) noexcept
{
    if (IsGroundNetName(netName)) {
        return PowerShape::k_Ground;
    }
    if (netName.starts_with('-') || netName == "VEE") {
        return PowerShape::k_NegativeRail;
    }
    return PowerShape::k_PositiveRail;
}

Direction PowerBodyDirection(const PowerShape shape) noexcept
{
    return shape == PowerShape::k_PositiveRail ? Direction::k_Up : Direction::k_Down;
}

std::string MakePowerSymbolText(const std::string_view netName)
{
    const std::string name = std::string(netName);
    const PowerShape shape = PowerShapeOf(netName);
    const bool isUp = PowerBodyDirection(shape) == Direction::k_Up;
    const std::string libId = PowerSymbolLibId(netName);
    const std::string itemName = libId.substr(k_powerLibrary.size() + 1);
    std::string text = std::format("(symbol {}\n\t(power)\n\t(pin_names\n\t\t(offset 0)\n\t)\n"
                                   "\t(exclude_from_sim no)\n\t(in_bom yes)\n\t(on_board yes)\n",
                                   QuoteForKicad(libId));
    text += Property("Reference", k_powerReferencePrefix, isUp ? "0 -3.81 0" : "0 -6.35 0", true);
    text += Property("Value", name, isUp ? "0 3.556 0" : "0 -3.81 0", false);
    text += Property("Footprint", "", "0 0 0", true);
    text += Property("Datasheet", "", "0 0 0", true);
    text += Property("Description", std::format("Power symbol of the net {}, made by perfboard", name),
                     "0 0 0", true);
    text += std::format("\t(symbol {}\n{}\t)\n", QuoteForKicad(itemName + "_0_1"), ShapeLines(shape));
    text +=
        std::format("\t(symbol {}\n\t\t(pin power_in line\n\t\t\t(at 0 0 270)\n\t\t\t(length 0)\n"
                    "\t\t\t(hide yes)\n\t\t\t(name {}\n\t\t\t\t(effects\n\t\t\t\t\t(font\n"
                    "\t\t\t\t\t\t(size 1.27 1.27)\n\t\t\t\t\t)\n\t\t\t\t)\n\t\t\t)\n"
                    "\t\t\t(number \"1\"\n\t\t\t\t(effects\n\t\t\t\t\t(font\n\t\t\t\t\t\t(size 1.27 1.27)\n"
                    "\t\t\t\t\t)\n\t\t\t\t)\n\t\t\t)\n\t\t)\n\t)\n",
                    QuoteForKicad(itemName + "_1_1"), QuoteForKicad(name));
    return text + "\t(embedded_fonts no)\n)\n";
}

std::string MakePwrFlagSymbolText()
{
    std::string text = std::format("(symbol {}\n\t(power)\n\t(pin_numbers\n\t\t(hide yes)\n\t)\n"
                                   "\t(pin_names\n\t\t(offset 0)\n\t\t(hide yes)\n\t)\n"
                                   "\t(exclude_from_sim no)\n\t(in_bom yes)\n\t(on_board yes)\n",
                                   QuoteForKicad(k_pwrFlagLibId));
    text += Property("Reference", k_flagReferencePrefix, "0 2.413 0", true);
    text += Property("Value", "PWR_FLAG", "0 4.572 0", false);
    text += Property("Footprint", "", "0 0 0", true);
    text += Property("Datasheet", "", "0 0 0", true);
    text += Property("Description", "Special symbol for telling ERC where power comes from", "0 0 0", true);
    text += "\t(symbol \"PWR_FLAG_0_0\"\n\t\t(pin power_out line\n\t\t\t(at 0 0 90)\n\t\t\t(length 0)\n"
            "\t\t\t(name \"pwr\"\n\t\t\t\t(effects\n\t\t\t\t\t(font\n\t\t\t\t\t\t(size 0.508 0.508)\n"
            "\t\t\t\t\t)\n\t\t\t\t)\n\t\t\t)\n"
            "\t\t\t(number \"1\"\n\t\t\t\t(effects\n\t\t\t\t\t(font\n\t\t\t\t\t\t(size 0.508 0.508)\n"
            "\t\t\t\t\t)\n\t\t\t\t)\n\t\t\t)\n\t\t)\n\t)\n";
    text += "\t(symbol \"PWR_FLAG_0_1\"\n\t\t(polyline\n\t\t\t(pts\n"
            "\t\t\t\t(xy 0 0) (xy 0 1.27) (xy -1.905 2.54) (xy 0 3.81) (xy 1.905 2.54) (xy 0 1.27)\n"
            "\t\t\t)\n\t\t\t(stroke\n\t\t\t\t(width 0)\n\t\t\t\t(type default)\n\t\t\t)\n"
            "\t\t\t(fill\n\t\t\t\t(type none)\n\t\t\t)\n\t\t)\n\t)\n";
    return text + "\t(embedded_fonts no)\n)\n";
}

std::int32_t KicadAngleDdeg(const DrawnItem& item) noexcept
{
    switch (item.kind) {
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel:
        // 0 right, 90 up, 180 left, 270 down: the Direction's own counter-clockwise order from k_Right.
        return k_quarterTurnDdeg * QuarterTurns(Direction::k_Right, item.direction);
    case DrawnKind::k_PowerSymbol:
        return k_quarterTurnDdeg * QuarterTurns(PowerBodyDirection(PowerShapeOf(item.text)), item.direction);
    case DrawnKind::k_PwrFlag:
        return k_quarterTurnDdeg * QuarterTurns(k_flagBodyDirection, item.direction);
    case DrawnKind::k_Symbol:
    case DrawnKind::k_SheetSymbol:
    case DrawnKind::k_Wire:
    case DrawnKind::k_NoConnect:
    case DrawnKind::k_Junction:
    case DrawnKind::k_Field:
    case DrawnKind::k_Title:
        return 0;
    }
    return 0;
}

} // namespace perfboard::schematic
