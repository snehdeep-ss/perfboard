// SchematicLayout: what the drawing has put where: each part's origin and turn, each sheet symbol's box on
// the root page, and every item drawn (symbols, wires, junctions, labels, power symbols, PWR_FLAGs,
// no-connect flags, fields, group titles, sheet symbols). It is the drawing's memory from one transaction to
// the next: a new part never moves an old one, so the drawing is a function of the journal, not of the design
// alone (ADR-0030, point 5). Plain data, so the journal (M8b-T7) keeps it as text: ToLayoutText writes it one
// item a line in a fixed order, ReadLayoutText reads it back, and the two round-trip exactly.
//
// Version 2 (M8b2-T6a-1, T2.9 "The layout's memory"): a part's place is its origin and its turn, no longer a
// run of cells (part 1's plain drawing, gone since M8b2-T7, worked its cells out from the origin); new item
// kinds local_label, junction, field and title; wires, junctions and labels of the readable drawing belong to
// a net and are told apart by the net, the kind and their points; part 1's names for unnamed nets are gone
// (a net with no name has its engine name in the design, Q99).
//
// Version 3 (M8b2-T6a-1b's last step, Q103 a): a sheet may be drawn on a page bigger than A3; a `page` record
// names it. A layout whose every page is A3 is still written as version 2, byte for byte as before, so a
// version only moves when its form does.
//
// Positions are integer nm on the page (SchematicGeometry.hpp).

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/SchematicPage.hpp"

#include <compare>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

namespace perfboard::schematic {

// Where a part is: its page (the sheet's name; empty: the root), the origin of its first unit's symbol (the
// other units' origins are in their symbol items) and the turn of all its units.
struct PartPlacement
{
    std::string refdes;
    std::string sheet;
    PointNm originNm;
    SymbolTurn turn;

    auto operator<=>(const PartPlacement&) const = default;
};

// A sheet's symbol on the root page (one level of sheets): its box's top-left and bottom-right corners.
struct SheetPlacement
{
    std::string name;
    PointNm minNm;
    PointNm maxNm;

    auto operator<=>(const SheetPlacement&) const = default;
};

// A sheet drawn on a page bigger than A3 (Q103 a): its name (empty: the root page) and its page.
struct SheetPage
{
    std::string sheet;
    PageSize page = k_firstPage;

    auto operator<=>(const SheetPage&) const = default;
};

// The kinds of drawn item, in their canonical order.
enum class DrawnKind : std::uint8_t {
    k_Symbol,      // one unit of a part
    k_SheetSymbol, // a sheet's box on the root page
    k_Wire,        // a straight wire: part 1's stub of a pin, or a run of the readable drawing's net
    k_GlobalLabel, // a net's global label
    k_PowerSymbol, // a power net's symbol on a stub's or a rail row wire's end
    k_PwrFlag,     // KiCad's PWR_FLAG on a feed pin's stub
    k_NoConnect,   // KiCad's no-connect flag on a pin's end
    k_LocalLabel,  // M8b2-T6a-1: a net's local label (a net that stays on its sheet, Q97 a)
    k_Junction,    // M8b2-T6a-1: a junction dot where 3 or more exits meet (K4)
    k_Field, // M8b2-T6a-1: a part's shown field (Reference, Value; D3: its marks), placed by the layout (A6)
    k_Title, // M8b2-T6a-1: a group's title, plain text over its block (A16)
};

// "symbol", "sheet_symbol", "wire", "global_label", "power_symbol", "pwr_flag", "no_connect", "local_label",
// "junction", "field", "title".
[[nodiscard]] std::string_view ToString(DrawnKind kind) noexcept;

// One drawn item. Which fields mean something depends on the kind ("owner" is the part, or the sheet for a
// sheet symbol; "pin" the part's pin it serves):
// - k_Symbol: owner, unit, text = its libId, aNm = its origin, turn.
// - k_SheetSymbol: owner = the sheet, aNm = top-left, bNm = bottom-right.
// - k_Wire: text = its net, aNm and bNm its ends. Part 1's stub also has owner and pin, aNm = the pin's end,
//   bNm = the stub's end, direction = out from the pin; the readable drawing's wires have no owner (a run may
//   serve several pins), their ends in YxLess order.
// - k_GlobalLabel, k_LocalLabel: owner, pin (the pin it names), text = the net, aNm = its point, direction =
//   the way its text runs from there.
// - k_PowerSymbol: owner, pin, text = the net, reference (#PWRnn), aNm = its point, direction = the way its
//   body goes from there.
// - k_PwrFlag: owner, pin, reference (#FLGnn), aNm = its point, direction = the way its body goes.
// - k_NoConnect: owner, pin, aNm = the pin's end.
// - k_Junction: text = its net, aNm = its point.
// - k_Field: owner, pin = the field's name ("Reference", "Value", or a shown user field's: D3), text =
//   what it shows, aNm and bNm = the corners of its box (the text sits centred in it, along x).
// - k_Title: owner = the block's anchor, text = what it shows ("U3 nPM1300"), aNm and bNm = its box.
// Unused fields stay at their defaults. A wire's and a junction's net is the drawing's own note (for the
// checks and the next diff); KiCad's wire has no name.
struct DrawnItem
{
    DrawnKind kind = DrawnKind::k_Symbol;
    std::string sheet; // the page: a sheet's name; empty: the root
    std::string owner;
    std::string pin;
    std::int32_t unit = 0;
    std::string text;
    std::string reference;
    PointNm aNm;
    PointNm bNm;
    Direction direction = Direction::k_Right;
    SymbolTurn turn; // k_Symbol only

    // What names the item from one transaction to the next: (sheet, owner, kind, pin, unit, aNm, bNm).
    // Unique in a layout; the canonical order is by it. (Part 1's items are told apart by the first five; the
    // readable drawing's wires and junctions, which have no owner, by their points.)
    [[nodiscard]] auto Key() const { return std::tie(sheet, owner, kind, pin, unit, aNm, bNm); }

    auto operator<=>(const DrawnItem&) const = default;
};

struct SchematicLayout
{
    std::vector<PartPlacement> parts;   // canonical order: by refdes
    std::vector<SheetPlacement> sheets; // canonical order: by name
    std::vector<DrawnItem> items;       // canonical order: by Key()
    // The sheets on a page bigger than A3 (Q103 a), canonical order: by sheet. A sheet not here is on A3, so
    // a page record never names A3.
    std::vector<SheetPage> pages;
    // The numbers the next new power symbol (#PWRnn) and PWR_FLAG (#FLGnn) get. They only grow, so an
    // existing name never changes and a removed one is never given again.
    std::int32_t nextPowerNumber = 1;
    std::int32_t nextFlagNumber = 1;

    auto operator<=>(const SchematicLayout&) const = default;
};

// Puts every list in its canonical order (above).
void SortLayout(SchematicLayout& layout);

// The page `sheet` is drawn on: its page record's, else A3.
[[nodiscard]] PageSize PageOfSheet(const SchematicLayout& layout, std::string_view sheet);

// `sheet` put on `page`: its page record set, or taken away for A3 (the canonical order kept).
void SetPageOfSheet(SchematicLayout& layout, const std::string& sheet, PageSize page);

// The layout as text, one record a line, in the layout's own order (canonical after SortLayout):
//   perfboard-schematic-layout 2         (3 when there is a page record; 2 when every page is A3)
//   next_power <n>
//   next_flag <n>
//   page <sheet> <A2 or A1>              (version 3 only: a sheet on a page bigger than A3)
//   part <refdes> <sheet> <origin x> <origin y> <quarter turns> <mirrored>
//   sheet <name> <min x> <min y> <max x> <max y>
//   item <kind> <sheet> <owner> <pin> <unit> <text> <reference> <ax> <ay> <bx> <by> <direction> <quarter
//        turns> <mirrored>
// (an item is one line). Words are separated by one space; every name and text is in double quotes, with \"
// \\ and \xHH (two hex digits) for a quote, a backslash and any byte below 0x20 or 0x7f; numbers are plain
// integers (nm for positions; quarter turns 0 to 3; mirrored 0 or 1); kinds and directions are ToString's
// words. Ends with a newline.
[[nodiscard]] std::string ToLayoutText(const SchematicLayout& layout);

// Reads ToLayoutText's form back, or gives a plain-English reason naming the line ("line 4: ..."). It
// refuses what a canonical layout cannot hold: another version (a version 1 text, part 1's, is refused by its
// first line), the two counters missing, repeated or out of their place (lines 2 and 3), records out of the
// written order (pages, parts, sheets, items; each list in its canonical order, so a repeated page, part,
// sheet or item key is refused too), a page record in version 2, a version 3 text with none, a page that is
// A3 or not KiCad's A2 or A1, a turn outside 0 to 3, and a #PWRnn or #FLGnn at or above its counter or given
// twice. A version 2 text reads with every page on A3.
[[nodiscard]] std::variant<SchematicLayout, std::string> ReadLayoutText(std::string_view text);

} // namespace perfboard::schematic
