// SchematicItems: KiCad's schematic items made from the drawing's own items (schematic::DrawnItem), and the
// drawn items found again in a loaded schematic, for SchematicEditor (M8b-T6).
//
// Facts of KiCad this rests on (KiCad 137344c0):
// - A schematic's unit is 100 nm (schIUScale); every position is checked to be a whole number of it
//   (ADR-0030 point 10).
// - A symbol is made from a LIB_SYMBOL as KiCad's own placement makes it: SCH_SYMBOL( libSymbol, libId,
//   sheetPath, unit, bodyStyle, position, parent ) (eeschema/sch_symbol.cpp:595-631, it flattens the library
//   symbol and copies its fields), then SetRef( sheetPath, reference ) for the sheet's instance
//   (sch_symbol.cpp:1783-1823). When the screen appends it, the screen keeps a copy of the library symbol in
//   its lib_symbols (sch_screen.cpp:171-282) and drops it again when the last symbol of that name goes
//   (sch_screen.cpp:364-404).
// - A symbol's text is read by KiCad's own parser (SCH_IO_KICAD_SEXPR::ParseLibSymbols,
//   sch_io/kicad_sexpr/sch_io_kicad_sexpr.cpp:2185-2209), as a lib_symbols entry of our file version.
// - A placed symbol's angle is the parser's transform (sch_io_kicad_sexpr_parser.cpp:3661-3667); a global
//   label's angle its spin style (parser.cpp:5530-5536); schematic::KicadAngleDdeg gives both.
// - A new sheet is made as KiCad's drawing tool makes one (tools/sch_drawing_tools.cpp:2953-3000): a
//   SCH_SHEET with its name and file name fields, a new SCH_SCREEN with the file's full path, and the page
//   number of its instance (SCH_SHEET_PATH::SetPageNumber, the first number not in use, as
//   SCH_SHEET_LIST::GetNextPageNumber, sch_sheet_path.cpp:1333-1357).
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <math/vector2d.h>
#include <memory>
#include <sch_sheet_path.h>
#include <set>
#include <string>
#include <vector>

class LIB_SYMBOL; // NOLINT(readability-identifier-naming): KiCad's class name
class SCHEMATIC;
class SCH_FIELD;  // NOLINT(readability-identifier-naming): KiCad's class name
class SCH_ITEM;   // NOLINT(readability-identifier-naming): KiCad's class name
class SCH_SCREEN; // NOLINT(readability-identifier-naming): KiCad's class name
class SCH_SHEET;  // NOLINT(readability-identifier-naming): KiCad's class name
class SCH_SYMBOL; // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad_sch::items {

// Our nm as KiCad's schematic unit (100 nm). Throws core::EngineException (k_InvalidArgument) for a value
// that is not a whole number of KiCad's units or does not fit KiCad's int.
[[nodiscard]] int ToKicadUnits(std::int64_t nm);
[[nodiscard]] VECTOR2I ToKicadPoint(const schematic::PointNm& point);
// "symbol R1 at (x, y) nm on page \"radio\"": a drawn item, for messages.
[[nodiscard]] std::string Describe(const schematic::DrawnItem& item);
// The multiple of KiCad's unit (100 nm) nearest to `nm` (a half goes up).
[[nodiscard]] std::int64_t RoundToKicadUnit(std::int64_t nm) noexcept;
// M8b2-T6b: where a k_Field's or k_Title's text sits: the middle of its box, to KiCad's unit.
[[nodiscard]] VECTOR2I TextCentre(const schematic::DrawnItem& item);
// B869 (M8b2-T6b): every page the worker makes is A3, landscape (a new SCH_SCREEN is A4,
// eeschema/sch_screen.cpp:92), as the drawing's area is A3's; a bigger page is SetSheetPages'.
void SetNewPagePaper(SCH_SCREEN& screen);

// The pages of a schematic by the drawing's sheet name (empty: the root page), with the sheet path each
// one's symbols need for their references. New sheets made in a commit are added as they are made.
class Pages
{
public:
    // Reads the root page and every sheet symbol on it (part 1 has one level of sheets). Throws
    // core::EngineException (k_Internal) if the schematic has no root page.
    explicit Pages(SCHEMATIC& schematic);

    [[nodiscard]] SCHEMATIC& GetSchematic() const noexcept { return *m_schematic; }
    [[nodiscard]] const SCH_SHEET_PATH& GetRootPathConst() const noexcept { return m_rootPath; }
    // The page of a sheet; throws core::EngineException (k_Internal) for a sheet that is not there.
    [[nodiscard]] const SCH_SHEET_PATH& GetPathConst(const std::string& sheet) const;
    [[nodiscard]] SCH_SCREEN* GetScreen(const std::string& sheet) const;
    [[nodiscard]] bool Has(const std::string& sheet) const { return m_paths.contains(sheet); }
    // The drawing's sheet name of a page's screen (empty: the root). Throws core::EngineException
    // (k_Internal) for a screen of no page here.
    [[nodiscard]] std::string SheetOf(const SCH_SCREEN* screen) const;

    // A new sheet symbol for the drawing's sheet `item` (k_SheetSymbol) on the root page, with its own new,
    // empty page; registered here. The caller adds it to a commit (it owns it until then).
    [[nodiscard]] std::unique_ptr<SCH_SHEET> MakeSheet(const schematic::DrawnItem& item);

private:
    [[nodiscard]] std::string NewSheetFileName(const std::string& name) const;
    [[nodiscard]] wxString NextPageNumber() const;

    SCHEMATIC* m_schematic;
    SCH_SHEET_PATH m_rootPath;
    std::map<std::string, SCH_SHEET_PATH> m_paths;
    std::vector<std::string> m_newFileNames; // file names given in this commit, not yet in the hierarchy
    std::vector<wxString> m_newPageNumbers;  // page numbers given in this commit
};

// KiCad's library symbols made from symbol texts, each text read once.
class LibrarySymbols
{
public:
    LibrarySymbols();
    ~LibrarySymbols();
    LibrarySymbols(const LibrarySymbols&) = delete;
    LibrarySymbols& operator=(const LibrarySymbols&) = delete;
    LibrarySymbols(LibrarySymbols&&) = delete;
    LibrarySymbols& operator=(LibrarySymbols&&) = delete;

    // The text read by KiCad's own parser. Throws core::EngineException (k_InvalidArgument) if KiCad can't
    // read it, or it is not exactly one symbol.
    [[nodiscard]] const LIB_SYMBOL& Get(const std::string& text);

private:
    std::map<std::string, std::unique_ptr<LIB_SYMBOL>> m_symbols;
};

// A new KiCad item for an added drawn item that is not a sheet symbol or a field, parented to its page's
// screen (the caller adds it to a commit). A symbol, power symbol or PWR_FLAG is made from `library` (null
// for other kinds); a part's symbol gets the part's fields from `part` and its turn (M8b2-T6b: KiCad's
// transform from the layout's own pin math, K9); a power symbol or PWR_FLAG has its own fields (its reference
// is the item's). Where fields go is the caller's: PlacePartFields, or KiCad's field placement for part 1's
// plain drawing. Local labels, junctions and titles (plain text centred in its box) since M8b2-T6b. Throws
// core::EngineException (k_Internal) if what the kind needs is missing.
[[nodiscard]] std::unique_ptr<SCH_ITEM> MakeItem(const schematic::DrawnItem& item, const LIB_SYMBOL* library,
                                                 const schematic::Part* part, const Pages& pages);

// Sets the part's fields on a placed symbol (Value, Footprint, Datasheet, Description, the user's own
// fields; user fields the part does not have are removed). M8b2-T6a-1b D3: once the part has a shown mark
// (`hasShownMarks`), KiCad's visible flags follow the marks (the Reference always shown, the Value by
// `isValueShown`, each user field by its own); with none the symbol keeps its flags (its library's) and a new
// user field is hidden, as before D3. Footprint, Datasheet and Description keep theirs. Returns false when
// nothing differs.
bool SetPartFields(SCH_SYMBOL& symbol, const schematic::Part& part);

// M8b2-T6b (T2.10 rule 1, T2.12 point 1): the fields of a part's unit put where the layout's field items
// say, with no call to KiCad's field placement: each named field (Reference, Value or a user field by its
// name) shown, its text centred in the item's box and running along x or y as the box says
// (schematic::TextRunsAlongX); every other field of the symbol hidden, so KiCad shows what the layout drew
// and nothing else; the symbol marked as placed by hand (AUTOPLACE_NONE). Throws core::EngineException
// (k_Internal) for a field the symbol does not have.
void PlacePartFields(SCH_SYMBOL& symbol, const std::vector<const schematic::DrawnItem*>& fields);

// The symbol's field a field item names: "Reference", "Value", or a user field by its name; null when the
// symbol has none.
[[nodiscard]] SCH_FIELD* FindFieldNamed(SCH_SYMBOL& symbol, const std::string& name);

// M8b2-T6b: a power symbol's or PWR_FLAG's Value put where its field item says (T6a-1's reading 2), as
// PlacePartFields puts a part's.
void PlaceValueField(SCH_SYMBOL& symbol, const schematic::DrawnItem& field);

// Whether the symbol's fields differ from the part's (what SetPartFields would change), flags included.
[[nodiscard]] bool FieldsDiffer(const SCH_SYMBOL& symbol, const schematic::Part& part);

// D3: the names of the symbol's visible fields. A push re-places a symbol's fields only when this set
// changes.
[[nodiscard]] std::set<std::string> VisibleFieldNames(const SCH_SYMBOL& symbol);

// The KiCad item that is the drawn item on its page (not a field: a field is its symbol's). Throws
// core::EngineException (k_Internal) unless exactly one item matches: the drawing and KiCad's schematic would
// no longer agree.
[[nodiscard]] SCH_ITEM* FindItem(const schematic::DrawnItem& item, const Pages& pages);

// Every symbol of a part on its page (one per drawn unit), with the page's screen.
struct PlacedSymbol
{
    SCH_SYMBOL* symbol = nullptr;
    SCH_SCREEN* screen = nullptr;
};
[[nodiscard]] std::vector<PlacedSymbol> FindPartSymbols(const schematic::Part& part, const Pages& pages);

} // namespace perfboard::kicad_sch::items
