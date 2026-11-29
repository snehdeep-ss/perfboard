// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/RoutingText.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"

#include <board.h>
#include <ki_exception.h>
#include <pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.h>
#include <pcb_track.h>
#include <picosha2.h>
#include <richio.h>
#include <set>
#include <string_view>

namespace perfboard::kicad {

RoutingSummary Summarize(const RoutingRecord& record)
{
    RoutingSummary summary;
    picosha2::hash256_one_by_one hasher;
    const auto add = [&hasher](const std::vector<RoutingItem>& items, std::vector<std::string>& ids) {
        constexpr std::string_view k_end("\0", 1); // in no ID or KiCad text, so two parts can't run together
        for (const RoutingItem& item : items) {
            ids.push_back(item.id);
            for (const std::string* part : {&item.id, &item.text}) {
                hasher.process(part->begin(), part->end());
                hasher.process(k_end.begin(), k_end.end());
            }
        }
    };
    add(record.created, summary.createdIds);
    add(record.removed, summary.removedIds);
    hasher.finish();
    summary.textsSha256 = picosha2::get_hash_hex_string(hasher);
    summary.fillDigestsAfter = record.fillDigestsAfter;
    return summary;
}

} // namespace perfboard::kicad

namespace perfboard::kicad::routing {

std::vector<std::string> TrackOrderIds(BOARD& board)
{
    std::vector<std::string> ids;
    ids.reserve(board.Tracks().size());
    for (const PCB_TRACK* track : board.Tracks()) {
        ids.push_back(IdText(track->m_Uuid));
    }
    return ids;
}

std::size_t SexprEnd(const std::string& text, std::size_t open)
{
    int depth = 0;
    bool isQuoted = false;
    for (std::size_t i = open; i < text.size(); ++i) {
        if (isQuoted) {
            if (text[i] == '\\') {
                ++i; // the next letter is escaped: take both
                continue;
            }
            if (text[i] == '"') {
                isQuoted = false;
            }
            continue;
        }
        if (text[i] == '"') {
            isQuoted = true;
        } else if (text[i] == '(') {
            ++depth;
        } else if (text[i] == ')') {
            --depth;
            if (depth == 0) {
                return i + 1;
            }
        }
    }
    return std::string::npos;
}

std::int64_t StripPlacement(std::string& session)
{
    if (session.find("(session") == std::string::npos) {
        return 0; // not a session file at all; KiCad's parse refuses it
    }
    std::size_t at = session.find('(', session.find("(session") + 1);
    while (at != std::string::npos) {
        const std::size_t end = SexprEnd(session, at);
        if (end == std::string::npos) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument, "unbalanced session file");
        }
        if (session.compare(at, 11, "(placement ") == 0 || session.compare(at, 11, "(placement\n") == 0) {
            session.erase(at, end - at);
            return static_cast<std::int64_t>(end - at);
        }
        at = session.find('(', end);
    }
    return 0;
}

namespace {

// The opening index of the direct child of the S-expression at `open` whose name is `name`; npos if none.
std::size_t FindChild(const std::string& text, const std::size_t open, const std::string_view name)
{
    const std::size_t end = SexprEnd(text, open);
    if (end == std::string::npos) {
        return std::string::npos;
    }
    for (std::size_t at = text.find('(', open + 1); at != std::string::npos && at < end;
         at = text.find('(', SexprEnd(text, at))) {
        const std::size_t nameEnd = text.find_first_of(" ()\n\t\r", at + 1);
        if (std::string_view(text).substr(at + 1, nameEnd - at - 1) == name) {
            return at;
        }
        if (SexprEnd(text, at) == std::string::npos) {
            return std::string::npos;
        }
    }
    return std::string::npos;
}

} // namespace

bool HasRoutesPart(const std::string& session)
{
    const std::size_t top = session.find("(session");
    if (top == std::string::npos) {
        return false;
    }
    const std::size_t routes = FindChild(session, top, "routes");
    return routes != std::string::npos && FindChild(session, routes, "library_out") != std::string::npos;
}

std::string FormatItem(const BOARD_ITEM& item)
{
    PCB_IO_KICAD_SEXPR writer;
    try {
        writer.Format(&item);
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "can't write an item: " + KicadErrorText(error));
    }
    return writer.GetStringOutput(true);
}

std::vector<RoutingItem> CaptureItems(const std::vector<BOARD_ITEM*>& items)
{
    std::vector<RoutingItem> captured;
    captured.reserve(items.size());
    for (BOARD_ITEM* item : items) {
        captured.push_back({IdText(item->m_Uuid), FormatItem(*item)});
    }
    return captured;
}

std::string BoardHeaderText(BOARD& board)
{
    STRING_FORMATTER formatter;
    PCB_IO_KICAD_SEXPR writer;
    try {
        writer.FormatBoardToFormatter(&formatter, &board);
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "can't write the board: " + KicadErrorText(error));
    }
    const std::string& text = formatter.GetString();
    const std::set<std::string> headerParts{
        "version", "generator", "generator_version", "general", "paper", "title_block",
        "layers",  "setup",     "property",          "net"};
    std::size_t at = text.find('(', text.find("(kicad_pcb") + 1);
    while (at != std::string::npos) {
        const std::size_t nameEnd = text.find_first_of(" ()\n\t", at + 1);
        if (!headerParts.contains(text.substr(at + 1, nameEnd - at - 1))) {
            return text.substr(0, at) + "\n";
        }
        at = text.find('(', SexprEnd(text, at));
    }
    throw core::EngineException(core::ErrorCode::k_Internal, "the board text has no items");
}

std::vector<std::unique_ptr<PCB_TRACK>> RemakeItems(BOARD& board, const std::vector<RoutingItem>& removed)
{
    const std::string header = BoardHeaderText(board);
    std::vector<std::unique_ptr<PCB_TRACK>> made;
    made.reserve(removed.size());
    for (const RoutingItem& item : removed) {
        PCB_IO_KICAD_SEXPR parser;
        std::unique_ptr<BOARD_ITEM> parsed;
        try {
            parsed.reset(parser.Parse(wxString::FromUTF8(header + item.text + ")\n")));
        } catch (const IO_ERROR& error) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "item text for " + item.id +
                                            " doesn't parse: " + KicadErrorText(error));
        }
        PB_ASSERT_ALWAYS(parsed != nullptr && parsed->Type() == PCB_T, "an item text parses as a board");
        // Checked above, as KiCad does (§9.1).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
        std::unique_ptr<BOARD> miniBoard(static_cast<BOARD*>(parsed.release()));
        if (miniBoard->Tracks().size() != 1) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "item text for " + item.id + " is no single track");
        }
        PCB_TRACK* track = miniBoard->Tracks().front();
        if (IdText(track->m_Uuid) != item.id) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument, "item text for " + item.id +
                                                                                " reads back as " +
                                                                                IdText(track->m_Uuid));
        }
        const wxString netName = track->GetNetname();
        miniBoard->Remove(track);
        track->SetParent(&board);
        if (netName.IsEmpty()) {
            track->SetNet(nullptr);
        } else {
            NETINFO_ITEM* net = board.FindNet(netName);
            if (net == nullptr) {
                throw core::EngineException(core::ErrorCode::k_NotFound, "item " + item.id + ": net " +
                                                                             ToText(netName) +
                                                                             " is gone from the board");
            }
            track->SetNet(net);
        }
        made.emplace_back(track);
    }
    return made;
}

} // namespace perfboard::kicad::routing
