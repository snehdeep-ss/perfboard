// PipeProtocol: the lines of `perfboard-schematic serve-pipe` (M8b-T8, ADR-0030 point 1; the rules: "M8b-T8:
// the API rules" in docs/plan/milestones/M8b-schematic-engine.md). The engine starts one worker per schematic
// session and talks to it in JSON lines on its standard input and output, one request line in, one answer
// line out; the engine's side is kernel/SchematicWorker.hpp. The whole protocol is in
// src/perfboard/kicad_sch/README.md, "The pipe protocol".
//
// A request: {"id": n, "method": "<method>", "params": {...}} (params may be left out: {}). The methods and
// their params, every other key refused:
//   open       {"new": true} | {"project": "<root .kicad_sch, .kicad_pro or project folder>"}
//   apply      {"transaction": <TransactionJson.hpp's transaction>}
//   undo_to    {"revision": N}
//   layout     {"sheets": ["/", "power"]}   (M8b2-T8: "/" the root page; [] or none: every page)
//   erc, save_copy, journal, quit   {}
//   sheet      {"sheet": "<name or path>", "max_items": N >= 1}   ("" or "/": the root)
//   render     {"sheet": "<name or path>", "format": "png" | "svg", "width_px": N}
// An answer: {"id": n, "method": "<method>", "ok": true, "result": {...}} or {"id": n, "method": "<method>",
// "ok": false, "error": {"code", "message", "hint"}}; a line that is no request is answered with "id": null.
//
// Plain data and JSON only (no KiCad, no files): kicad_sch's PipeServer reads the lines and runs them.

#pragma once

#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::schematic {

// The protocol's own refusals (the methods' own errors carry their codes: READ_ONLY_PROJECT, ...).
namespace pipe_error_code {
inline constexpr std::string_view k_badRequest = "BAD_REQUEST";       // not a request line of the protocol
inline constexpr std::string_view k_unknownMethod = "UNKNOWN_METHOD"; // a method the worker does not have
inline constexpr std::string_view k_requestTooBig = "REQUEST_TOO_BIG";
inline constexpr std::string_view k_noProject = "NO_PROJECT";     // a method before `open`
inline constexpr std::string_view k_projectOpen = "PROJECT_OPEN"; // a second `open`
inline constexpr std::string_view k_unknownSheet = "UNKNOWN_SHEET";
inline constexpr std::string_view k_badRender = "BAD_RENDER"; // a format or width the plotter can't make
inline constexpr std::string_view k_internal = "INTERNAL";    // a bug: the worker ends after this answer
} // namespace pipe_error_code

// The longest request line the worker reads (the M8b-T8 rule 5); a longer one is refused unread.
inline constexpr std::size_t k_maxPipeRequestBytes = std::size_t{8} << 20U;

struct OpenParams
{
    bool isNew = false;      // {"new": true}
    std::string projectPath; // {"project": ...}; read only
};

struct ApplyParams
{
    SchematicTransaction transaction;
};

struct UndoParams
{
    std::uint64_t revision = 0;
};

struct SheetParams
{
    std::string sheet; // a sheet's name ("power") or path ("/power/"); "" or "/": the root
    std::size_t maxItems = 0;
};

struct RenderParams
{
    std::string sheet;
    bool isSvg = false;       // "svg"; else "png"
    std::int32_t widthPx = 0; // PNG only; 0: the engine's default
};

// M8b2-T8: the sheets to lay out again (TransactionJson.hpp's LayoutRequest).
struct LayoutParams
{
    std::vector<std::string> sheets;
};

// erc, save_copy, journal, quit.
struct NoParams
{
};

using PipeParams =
    std::variant<OpenParams, ApplyParams, UndoParams, SheetParams, RenderParams, LayoutParams, NoParams>;

struct PipeRequest
{
    std::uint64_t id = 0;
    std::string method;
    PipeParams params;
};

// A line that is no request: why, with its id and method when the line had them.
struct PipeRefusal
{
    std::optional<std::uint64_t> id;
    std::string method;
    SchErrorInfo error;
};

// Reads one request line.
[[nodiscard]] std::variant<PipeRequest, PipeRefusal> ReadPipeRequest(std::string_view line);

// The answer line (no newline at its end) for a result: `resultJson` must be one JSON object on one line
// (the forms below, TransactionJson's ToJsonLine, ErcJson's ToErcJsonLine).
[[nodiscard]] std::string ToPipeResult(std::uint64_t id, std::string_view method,
                                       std::string_view resultJson);
// The answer line for a refusal; no id: "id": null.
[[nodiscard]] std::string ToPipeError(std::optional<std::uint64_t> id, std::string_view method,
                                      const SchErrorInfo& error);

// open's result: {"revision", "read_only", "root_sheet"}.
[[nodiscard]] std::string ToOpenResultJson(std::uint64_t revision, bool isReadOnly,
                                           std::string_view rootSheet);

// A picture of one sheet, by KiCad's plotter.
struct RenderedSheet
{
    std::string sheetPath; // "/", "/power/"
    bool isSvg = false;
    std::string bytes;
    std::int32_t widthPx = 0; // PNG; SVG: 0
    std::int32_t heightPx = 0;
    std::int32_t dpi = 0; // PNG only
    std::int64_t pageWidthNm = 0;
    std::int64_t pageHeightNm = 0;
};

// render's result: {"sheet", "format", "width_px", "height_px", "dpi", "page_width_nm", "page_height_nm",
// "bytes_base64"}.
[[nodiscard]] std::string ToRenderResultJson(const RenderedSheet& rendered);

// save_copy's result: {"files": {"<name>": "<Base64>"}, "notes": [...]}, files by their names in the copy
// ("perfboard.kicad_sch", "power.kicad_sch", ...).
[[nodiscard]] std::string ToSavedFilesJson(const std::map<std::string, std::string>& files,
                                           const std::vector<std::string>& notes);

// journal's result: {"text": <the journal's text, every line>, "entries": n}.
[[nodiscard]] std::string ToJournalResultJson(std::string_view text, std::size_t entries);

} // namespace perfboard::schematic
