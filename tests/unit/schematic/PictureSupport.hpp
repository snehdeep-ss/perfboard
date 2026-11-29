// The KiCad-free runner's pictures (M8b2-T6a-1, grown for M8b2-T6a-1b's step 0): a page as plain boxes, for
// a person to look at. Shown, never judged. One form for our page (from the layout) and for the engineer's
// (from the file scripts/sch-engineer-sheet.py writes), drawn by one function at one scale, so the two can be
// laid side by side (each block of both, its table and the files written: PictureBlockSupport.hpp).
// Used by DesignScoreTest.cpp only.
#pragma once

#include "DesignScoreSupport.hpp"
#include "ItemBoxSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/SchematicPage.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

// One box of a page: its kind ("body", "pins", "field", "label", "power", "title", "sheet", "noconnect"), the
// part it belongs to (our reference; empty for none), a name (a field's name, a unit), and its text.
struct PictureBox
{
    std::string kind;
    std::string owner;
    std::string name;
    std::string text;
    ScoredBoxNm box;
};

struct PictureSheet
{
    std::vector<PictureBox> boxes;
    std::vector<std::pair<PointNm, PointNm>> wires;
    std::vector<PointNm> junctions;
};

inline ScoredBoxNm JoinedBox(const std::optional<ScoredBoxNm>& a, const ScoredBoxNm& b)
{
    if (!a) {
        return b;
    }
    return ScoredBoxNm{{std::min(a->minNm.xNm, b.minNm.xNm), std::min(a->minNm.yNm, b.minNm.yNm)},
                       {std::max(a->maxNm.xNm, b.maxNm.xNm), std::max(a->maxNm.yNm, b.maxNm.yNm)}};
}

// The paper of `page` and its drawing area as two boxes ("paper", "area"), for a picture of the whole page.
inline void AddPageFrame(PictureSheet& picture, const PageSize page)
{
    const PageArea& area = AreaOf(page);
    picture.boxes.push_back({"paper", "", "", "", ScoredBoxNm{{0, 0}, {area.widthNm, area.heightNm}}});
    picture.boxes.push_back({"area", "", "", "", ScoredBoxNm{k_pageAreaMinNm, area.MaxNm()}});
}

// Our page as boxes: each item's box by the layout's own (ItemBoxNm), each part's pins' box (R4's, from the
// scored sheet), wires and junctions.
inline PictureSheet PictureOfLayout(const ScoredSheet& scored, const SchematicLayout& layout,
                                    const Design& design, const SymbolTexts& texts, const std::string& page)
{
    PictureSheet picture;
    for (const ScoredPart& part : scored.parts) {
        for (const ScoredBoxNm& box : part.boxesNm) {
            picture.boxes.push_back({"pins", part.refdes, "", part.refdes, box});
        }
    }
    for (const DrawnItem& item : layout.items) {
        if (item.sheet != page) {
            continue;
        }
        const ScoredBoxNm box = ItemBoxNm(design, texts, item);
        switch (item.kind) {
        case DrawnKind::k_Symbol:
            picture.boxes.push_back({"body", item.owner, std::to_string(item.unit), item.owner, box});
            break;
        case DrawnKind::k_Field:
            picture.boxes.push_back({"field", item.owner, item.pin, item.text, box});
            break;
        case DrawnKind::k_LocalLabel:
        case DrawnKind::k_GlobalLabel:
            picture.boxes.push_back({"label", "", "", item.text, box});
            break;
        case DrawnKind::k_PowerSymbol:
        case DrawnKind::k_PwrFlag:
            picture.boxes.push_back({"power", "", "", item.text, box});
            break;
        case DrawnKind::k_Title:
            picture.boxes.push_back({"title", item.owner, "", item.text, box});
            break;
        case DrawnKind::k_SheetSymbol:
            picture.boxes.push_back({"sheet", item.owner, "", item.owner, box});
            break;
        case DrawnKind::k_NoConnect:
            picture.boxes.push_back({"noconnect", item.owner, "", "", box});
            break;
        case DrawnKind::k_Wire:
            picture.wires.emplace_back(item.aNm, item.bNm);
            break;
        case DrawnKind::k_Junction:
            picture.junctions.push_back(item.aNm);
            break;
        }
    }
    return picture;
}

// A text as SVG's text: &, < and > escaped.
inline std::string XmlText(const std::string& text)
{
    std::string escaped;
    for (const char c : text) {
        switch (c) {
        case '&':
            escaped += "&amp;";
            break;
        case '<':
            escaped += "&lt;";
            break;
        case '>':
            escaped += "&gt;";
            break;
        default:
            escaped += c;
        }
    }
    return escaped;
}

inline Direction DirectionNamed(const std::string& name)
{
    if (name == "up") {
        return Direction::k_Up;
    }
    if (name == "left") {
        return Direction::k_Left;
    }
    if (name == "down") {
        return Direction::k_Down;
    }
    return Direction::k_Right;
}

// The engineer's page from scripts/sch-engineer-sheet.py's file; nullopt when there is none. Labels get the
// layout's own label boxes, no-connect flags KiCad's.
inline std::optional<PictureSheet> ReadEngineerPicture(const std::filesystem::path& file)
{
    std::ifstream in(file);
    if (!in) {
        return std::nullopt;
    }
    PictureSheet picture;
    for (std::string line; std::getline(in, line);) {
        std::vector<std::string> columns;
        std::istringstream row(line);
        for (std::string column; std::getline(row, column, '\t');) {
            columns.push_back(column);
        }
        if (columns.size() != 8) {
            continue;
        }
        const PointNm a{std::stoll(columns[4]), std::stoll(columns[5])};
        const PointNm b{std::stoll(columns[6]), std::stoll(columns[7])};
        const std::string& kind = columns[0];
        if (kind == "wire") {
            picture.wires.emplace_back(a, b);
        } else if (kind == "junction") {
            picture.junctions.push_back(a);
        } else if (kind == "label" || kind == "global_label") {
            picture.boxes.push_back(
                {"label", "", "", columns[3],
                 tidy_detail::LabelBoxNm(kind == "global_label", columns[3], a, DirectionNamed(columns[2]))});
        } else if (kind == "noconnect") {
            picture.boxes.push_back({"noconnect", "", "", "", tidy_detail::NoConnectBoxNm(a)});
        } else {
            picture.boxes.push_back({kind, columns[1], columns[2], columns[3], ScoredBoxNm{a, b}});
        }
    }
    return picture;
}

// Everything drawn on the page, or the boxes of `owners` only (with their fields and pins), grown by
// `marginNm`.
inline ScoredBoxNm BoundsOf(const PictureSheet& picture, const std::vector<std::string>& owners,
                            const std::int64_t marginNm)
{
    std::optional<ScoredBoxNm> bounds;
    for (const PictureBox& box : picture.boxes) {
        if (owners.empty() || std::ranges::find(owners, box.owner) != owners.end()) {
            bounds = JoinedBox(bounds, box.box);
        }
    }
    if (owners.empty()) {
        for (const auto& [a, b] : picture.wires) {
            bounds = JoinedBox(bounds, ScoredBoxNm{a, a});
            bounds = JoinedBox(bounds, ScoredBoxNm{b, b});
        }
    }
    const ScoredBoxNm box = bounds.value_or(ScoredBoxNm{});
    return ScoredBoxNm{{box.minNm.xNm - marginNm, box.minNm.yNm - marginNm},
                       {box.maxNm.xNm + marginNm, box.maxNm.yNm + marginNm}};
}

// The picture as SVG in millimetres, cut to `cut`, `mmPerPixel` wide a pixel, a note in a band over its top.
// Colours: bodies black, R4's pins' boxes light blue, fields grey, labels red, power symbols orange, titles
// purple, wires green; a whole page's paper dark grey and its drawing area light grey.
inline void WriteSvg(const std::filesystem::path& file, const PictureSheet& picture, const ScoredBoxNm& cut,
                     const double mmPerPixel, const std::string& note)
{
    // A band above the cut, 40 pixels high, holds the note, so it never lies over the drawing.
    const auto bandNm = static_cast<std::int64_t>(40 * mmPerPixel * 1e6);
    const ScoredBoxNm view{{cut.minNm.xNm, cut.minNm.yNm - bandNm}, cut.maxNm};
    const auto mm = [](const std::int64_t nm) { return static_cast<double>(nm) / 1e6; };
    const double width = mm(view.maxNm.xNm - view.minNm.xNm);
    const double height = mm(view.maxNm.yNm - view.minNm.yNm);
    std::string svg = std::format(
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="{:.3f} {:.3f} {:.3f} {:.3f}" width="{}" height="{}">)"
        "\n"
        R"(<rect width="{:.3f}" height="{:.3f}" fill="white"/>)"
        "\n",
        mm(view.minNm.xNm), mm(view.minNm.yNm), width, height, std::lround(width / mmPerPixel),
        std::lround(height / mmPerPixel), width, height);
    const std::map<std::string, std::string> colour{
        {"body", "#000000"},  {"pins", "#99bbdd"},  {"field", "#888888"}, {"label", "#dd0000"},
        {"power", "#ee8800"}, {"title", "#8833aa"}, {"sheet", "#885522"}, {"noconnect", "#0000cc"},
        {"paper", "#444444"}, {"area", "#bbbbbb"}};
    for (const PictureBox& box : picture.boxes) {
        const auto found = colour.find(box.kind);
        const std::string stroke = found == colour.end() ? "#000000" : found->second;
        svg += std::format(
            R"(<rect x="{:.3f}" y="{:.3f}" width="{:.3f}" height="{:.3f}" fill="none" stroke="{}" stroke-width="0.15"/>)"
            "\n",
            mm(box.box.minNm.xNm), mm(box.box.minNm.yNm), mm(box.box.maxNm.xNm - box.box.minNm.xNm),
            mm(box.box.maxNm.yNm - box.box.minNm.yNm), stroke);
        const bool isNamed = box.kind == "field" || box.kind == "label" || box.kind == "power" ||
                             box.kind == "title" || box.kind == "body";
        // A body shows our reference, and the engineer's after it where the two differ.
        const bool isRenamed = box.kind == "body" && !box.owner.empty() && box.text != box.owner;
        const std::string shown = isRenamed ? std::format("{} ({})", box.owner, box.text) : box.text;
        if (isNamed && !shown.empty()) {
            const double size = box.kind == "body" ? 1.8 : 1.27;
            const double x = mm(box.box.minNm.xNm) + 0.2;
            const double y =
                box.kind == "body" ? mm(box.box.minNm.yNm) + size + 0.2 : mm(box.box.maxNm.yNm) - 0.3;
            svg += std::format(R"(<text x="{:.3f}" y="{:.3f}" font-size="{:.2f}" fill="{}">{}</text>)"
                               "\n",
                               x, y, size, box.kind == "body" ? "#0000aa" : stroke, XmlText(shown));
        }
    }
    for (const auto& [a, b] : picture.wires) {
        svg += std::format(
            R"(<line x1="{:.3f}" y1="{:.3f}" x2="{:.3f}" y2="{:.3f}" stroke="#00aa00" stroke-width="0.2"/>)"
            "\n",
            mm(a.xNm), mm(a.yNm), mm(b.xNm), mm(b.yNm));
    }
    for (const PointNm& at : picture.junctions) {
        svg += std::format(R"(<circle cx="{:.3f}" cy="{:.3f}" r="0.4" fill="#006600"/>)"
                           "\n",
                           mm(at.xNm), mm(at.yNm));
    }
    const double noteSize = 16 * mmPerPixel;
    svg += std::format(R"(<text x="{:.3f}" y="{:.3f}" font-size="{:.3f}" fill="#000000">{}</text>)"
                       "\n",
                       mm(view.minNm.xNm) + noteSize, mm(view.minNm.yNm) + (1.5 * noteSize), noteSize,
                       XmlText(note));
    std::ofstream(file) << svg << "</svg>\n";
}

} // namespace perfboard::schematic::test_support
