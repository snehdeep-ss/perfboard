// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicItems.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/schematic/DrawnGeometry.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <ki_exception.h>
#include <layer_ids.h>
#include <lib_symbol.h>
#include <limits>
#include <page_info.h>
#include <sch_field.h>
#include <sch_io/kicad_sexpr/sch_io_kicad_sexpr.h>
#include <sch_junction.h>
#include <sch_label.h>
#include <sch_line.h>
#include <sch_no_connect.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <sch_symbol.h>
#include <sch_text.h>
#include <schematic.h>
#include <set>
#include <transform.h>
#include <wx/filename.h>

namespace perfboard::kicad_sch::items {

namespace {

using schematic::DrawnItem;
using schematic::DrawnKind;

constexpr std::int64_t k_nmPerKicadUnit = 100; // schIUScale: the schematic's unit is 100 nm
constexpr std::int32_t k_quarterTurnDdeg = 900;

[[noreturn]] void ThrowInternal(const std::string& message)
{
    throw core::EngineException(core::ErrorCode::k_Internal, message);
}

wxString Wx(const std::string& text)
{
    return wxString::FromUTF8(text);
}

// The parser's transform for a placed symbol's angle (sch_io_kicad_sexpr_parser.cpp:3661-3667).
TRANSFORM TransformOf(const std::int32_t angleDdeg)
{
    switch (angleDdeg) {
    case 0:
        return {};
    case k_quarterTurnDdeg:
        return {0, 1, -1, 0};
    case 2 * k_quarterTurnDdeg:
        return {-1, 0, 0, -1};
    case 3 * k_quarterTurnDdeg:
        return {0, -1, 1, 0};
    default:
        ThrowInternal(std::format("a symbol angle of {} tenths of a degree", angleDdeg));
    }
}

// M8b2-T6b: KiCad's transform of a turned or mirrored part (K9). TRANSFORM takes a point (x, y) of the
// symbol to (x1·x + y1·y, x2·x + y2·y) (libs/kimath/src/transform.cpp:40-43), so its four numbers are where
// the layout's own pin math (schematic::TurnPoint) puts (1, 0) and (0, 1): the two can't differ.
TRANSFORM TransformOf(const schematic::SymbolTurn turn)
{
    const schematic::PointNm alongX = schematic::TurnPoint({1, 0}, turn);
    const schematic::PointNm alongY = schematic::TurnPoint({0, 1}, turn);
    return {static_cast<int>(alongX.xNm), static_cast<int>(alongY.xNm), static_cast<int>(alongX.yNm),
            static_cast<int>(alongY.yNm)};
}

// The parser's spin style for a label's angle (sch_io_kicad_sexpr_parser.cpp:5530-5536).
SPIN_STYLE SpinOf(const std::int32_t angleDdeg)
{
    switch (angleDdeg) {
    case 0:
        return SPIN_STYLE::RIGHT;
    case k_quarterTurnDdeg:
        return SPIN_STYLE::UP;
    case 2 * k_quarterTurnDdeg:
        return SPIN_STYLE::LEFT;
    case 3 * k_quarterTurnDdeg:
        return SPIN_STYLE::BOTTOM;
    default:
        ThrowInternal(std::format("a label angle of {} tenths of a degree", angleDdeg));
    }
}

// The file name part 1 gives a sheet: its name with every byte that is not a letter, digit, '-' or '_' as
// '_' (B527).
std::string SafeFileStem(const std::string& name)
{
    std::string stem;
    for (const char c : name) {
        const auto byte = static_cast<unsigned char>(c);
        stem += (std::isalnum(byte) != 0 && byte < 0x80) || c == '-' || c == '_' ? c : '_';
    }
    return stem.empty() ? std::string("sheet") : stem;
}

std::string Lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](const char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return text;
}

} // namespace

int ToKicadUnits(const std::int64_t nm)
{
    const std::int64_t units = nm / k_nmPerKicadUnit;
    if (nm % k_nmPerKicadUnit != 0 || units > std::numeric_limits<int>::max() ||
        units < std::numeric_limits<int>::min()) {
        throw core::EngineException(
            core::ErrorCode::k_InvalidArgument,
            std::format("{} nm is not a whole number of KiCad's schematic unit (100 nm) "
                        "within its range",
                        nm));
    }
    return static_cast<int>(units);
}

VECTOR2I ToKicadPoint(const schematic::PointNm& point)
{
    return {ToKicadUnits(point.xNm), ToKicadUnits(point.yNm)};
}

std::string Describe(const DrawnItem& item)
{
    return std::format("{} {}{}{} at ({}, {}) nm on page \"{}\"", schematic::ToString(item.kind), item.owner,
                       item.pin.empty() ? "" : "." + item.pin,
                       item.reference.empty() ? "" : " (" + item.reference + ")", item.aNm.xNm, item.aNm.yNm,
                       item.sheet);
}

std::int64_t RoundToKicadUnit(const std::int64_t nm) noexcept
{
    const std::int64_t rest = ((nm % k_nmPerKicadUnit) + k_nmPerKicadUnit) % k_nmPerKicadUnit;
    return nm - rest + (2 * rest >= k_nmPerKicadUnit ? k_nmPerKicadUnit : 0);
}

VECTOR2I TextCentre(const DrawnItem& item)
{
    return ToKicadPoint({RoundToKicadUnit((item.aNm.xNm + item.bNm.xNm) / 2),
                         RoundToKicadUnit((item.aNm.yNm + item.bNm.yNm) / 2)});
}

void SetNewPagePaper(SCH_SCREEN& screen)
{
    PAGE_INFO paper;
    static_cast<void>(paper.SetType(PAGE_SIZE_TYPE::A3));
    screen.SetPageSettings(paper);
}

Pages::Pages(SCHEMATIC& schematic) : m_schematic(&schematic)
{
    const SCH_SHEET_LIST hierarchy = schematic.Hierarchy();
    const auto root = std::ranges::find_if(hierarchy, [&schematic](const SCH_SHEET_PATH& path) {
        return path.LastScreen() == schematic.RootScreen();
    });
    if (root == hierarchy.end()) {
        ThrowInternal("the schematic has no root page");
    }
    m_rootPath = *root;
    m_paths.emplace(std::string(), m_rootPath);
    for (SCH_ITEM* item : m_rootPath.LastScreen()->Items().OfType(SCH_SHEET_T)) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
        auto* sheet = static_cast<SCH_SHEET*>(item);
        SCH_SHEET_PATH path = m_rootPath;
        path.push_back(sheet);
        m_paths.emplace(ToText(sheet->GetName()), path);
    }
}

const SCH_SHEET_PATH& Pages::GetPathConst(const std::string& sheet) const
{
    const auto found = m_paths.find(sheet);
    if (found == m_paths.end()) {
        ThrowInternal("the drawing names a sheet KiCad's schematic does not have: \"" + sheet + "\"");
    }
    return found->second;
}

SCH_SCREEN* Pages::GetScreen(const std::string& sheet) const
{
    return GetPathConst(sheet).LastScreen();
}

std::string Pages::SheetOf(const SCH_SCREEN* screen) const
{
    for (const auto& [sheet, path] : m_paths) {
        if (path.LastScreen() == screen) {
            return sheet;
        }
    }
    ThrowInternal("a page of the push is no page of the drawing's");
}

std::string Pages::NewSheetFileName(const std::string& name) const
{
    std::set<std::string> taken; // lower case: a file system may not tell cases apart
    for (const SCH_SHEET_PATH& path : m_schematic->Hierarchy()) {
        taken.insert(Lower(ToText(wxFileName(path.LastScreen()->GetFileName()).GetFullName())));
    }
    for (const std::string& file : m_newFileNames) {
        taken.insert(Lower(file));
    }
    const std::string stem = SafeFileStem(name);
    std::string file = stem + ".kicad_sch";
    for (int number = 2; taken.contains(Lower(file)); ++number) {
        file = std::format("{}_{}.kicad_sch", stem, number);
    }
    return file;
}

wxString Pages::NextPageNumber() const
{
    std::set<long> used;
    for (const SCH_SHEET_PATH& path : m_schematic->Hierarchy()) {
        long number = 0;
        if (path.GetPageNumber().ToLong(&number) && number > 0) {
            used.insert(number);
        }
    }
    for (const wxString& page : m_newPageNumbers) {
        long number = 0;
        if (page.ToLong(&number)) {
            used.insert(number);
        }
    }
    long next = 1;
    while (used.contains(next)) {
        ++next;
    }
    return wxString::Format(wxT("%ld"), next);
}

std::unique_ptr<SCH_SHEET> Pages::MakeSheet(const DrawnItem& item)
{
    if (m_paths.contains(item.owner)) {
        ThrowInternal("a sheet named \"" + item.owner + "\" is on the page already");
    }
    SCH_SCREEN* rootScreen = m_rootPath.LastScreen();
    const VECTOR2I topLeft = ToKicadPoint(item.aNm);
    auto sheet = std::make_unique<SCH_SHEET>(rootScreen, topLeft, ToKicadPoint(item.bNm) - topLeft);
    const std::string fileName = NewSheetFileName(item.owner);
    sheet->SetName(Wx(item.owner));
    sheet->SetFileName(Wx(fileName));
    // The new page's file lies beside the root sheet's, in the project's folder.
    wxFileName fullPath(rootScreen->GetFileName());
    fullPath.SetFullName(Wx(fileName));
    auto* screen = new SCH_SCREEN(m_schematic); // NOLINT(cppcoreguidelines-owning-memory): the sheet owns it
    screen->SetFileName(fullPath.GetFullPath());
    SetNewPagePaper(*screen);
    sheet->SetScreen(screen);
    sheet->AutoplaceFields(nullptr, AUTOPLACE_AUTO);

    SCH_SHEET_PATH path = m_rootPath;
    path.push_back(sheet.get());
    const wxString page = NextPageNumber();
    path.SetPageNumber(page);
    m_newPageNumbers.push_back(page);
    m_newFileNames.push_back(fileName);
    m_paths.emplace(item.owner, path);
    return sheet;
}

LibrarySymbols::LibrarySymbols() = default;
LibrarySymbols::~LibrarySymbols() = default;

const LIB_SYMBOL& LibrarySymbols::Get(const std::string& text)
{
    auto found = m_symbols.find(text);
    if (found != m_symbols.end()) {
        return *found->second;
    }
    std::vector<LIB_SYMBOL*> parsed;
    std::string reason;
    try {
        std::string copy = text; // KiCad's reader takes a non-const string
        parsed = SCH_IO_KICAD_SEXPR::ParseLibSymbols(copy, "perfboard drawing", SEXPR_SCHEMATIC_FILE_VERSION);
    } catch (const IO_ERROR& error) {
        reason = ErrorText(error);
    }
    std::vector<std::unique_ptr<LIB_SYMBOL>> owned;
    owned.reserve(parsed.size());
    for (LIB_SYMBOL* symbol : parsed) {
        owned.emplace_back(symbol); // NOLINT(cppcoreguidelines-owning-memory): KiCad hands them over
    }
    if (owned.size() != 1) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    reason.empty()
                                        ? std::format("a symbol text holds {} symbols, not 1", owned.size())
                                        : "KiCad can't read a symbol text: " + reason);
    }
    return *m_symbols.emplace(text, std::move(owned.front())).first->second;
}

namespace {

// A part's symbol, a power symbol or a PWR_FLAG.
std::unique_ptr<SCH_ITEM> MakeSymbol(const DrawnItem& item, const LIB_SYMBOL* library,
                                     const schematic::Part* part, const SCH_SHEET_PATH& path)
{
    const bool isPart = item.kind == DrawnKind::k_Symbol;
    if ((isPart && part == nullptr) || library == nullptr) {
        ThrowInternal("no part or no symbol text for " + Describe(item));
    }
    const int unit = isPart ? item.unit : 1;
    auto symbol = std::make_unique<SCH_SYMBOL>(*library, library->GetLibId(), &path, unit, /* bodyStyle */ 1,
                                               ToKicadPoint(item.aNm), path.LastScreen());
    const std::string& reference = isPart ? item.owner : item.reference;
    symbol->SetRef(&path, Wx(reference));
    symbol->GetField(FIELD_T::REFERENCE)->SetText(Wx(reference));
    // A part's turn is the readable drawing's (M8b2-T6b, B583); a power symbol's its body's way.
    symbol->SetTransform(isPart ? TransformOf(item.turn) : TransformOf(schematic::KicadAngleDdeg(item)));
    if (isPart) {
        static_cast<void>(SetPartFields(*symbol, *part));
    }
    return symbol;
}

// A global or local label, its text running the item's way.
std::unique_ptr<SCH_ITEM> MakeLabel(const DrawnItem& item)
{
    const VECTOR2I at = ToKicadPoint(item.aNm);
    const SPIN_STYLE spin = SpinOf(schematic::KicadAngleDdeg(item));
    if (item.kind == DrawnKind::k_GlobalLabel) {
        auto label = std::make_unique<SCH_GLOBALLABEL>(at, Wx(item.text));
        label->SetSpinStyle(spin);
        label->AutoplaceFields(nullptr, AUTOPLACE_AUTO);
        return label;
    }
    auto label = std::make_unique<SCH_LABEL>(at, Wx(item.text));
    label->SetSpinStyle(spin);
    return label;
}

} // namespace

std::unique_ptr<SCH_ITEM> MakeItem(const DrawnItem& item, const LIB_SYMBOL* library,
                                   const schematic::Part* part, const Pages& pages)
{
    const SCH_SHEET_PATH& path = pages.GetPathConst(item.sheet);
    // A title's place is its box's middle (TextCentre): its box's corners need not be whole KiCad units.
    const VECTOR2I at = item.kind == DrawnKind::k_Title ? TextCentre(item) : ToKicadPoint(item.aNm);
    std::unique_ptr<SCH_ITEM> made;
    switch (item.kind) {
    case DrawnKind::k_Symbol:
    case DrawnKind::k_PowerSymbol:
    case DrawnKind::k_PwrFlag:
        return MakeSymbol(item, library, part, path);
    case DrawnKind::k_Wire: {
        auto wire = std::make_unique<SCH_LINE>(at, LAYER_WIRE);
        wire->SetEndPoint(ToKicadPoint(item.bNm));
        made = std::move(wire);
        break;
    }
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel:
        made = MakeLabel(item);
        break;
    case DrawnKind::k_Junction:
        made = std::make_unique<SCH_JUNCTION>(at);
        break;
    case DrawnKind::k_Title: {
        // A16: plain text centred in its box, along x (KiCad's default text size, 1.27 mm, as T3 measured).
        auto title = std::make_unique<SCH_TEXT>(at, Wx(item.text));
        title->SetHorizJustify(GR_TEXT_H_ALIGN_CENTER);
        title->SetVertJustify(GR_TEXT_V_ALIGN_CENTER);
        made = std::move(title);
        break;
    }
    case DrawnKind::k_NoConnect:
        made = std::make_unique<SCH_NO_CONNECT>(at);
        break;
    case DrawnKind::k_SheetSymbol: // Pages::MakeSheet
    case DrawnKind::k_Field:       // a symbol's own field: PlacePartFields, PlaceValueField
        ThrowInternal("MakeItem can't make " + Describe(item));
    }
    made->SetParent(path.LastScreen());
    return made;
}

} // namespace perfboard::kicad_sch::items
