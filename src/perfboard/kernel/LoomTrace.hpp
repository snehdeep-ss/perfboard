// LoomTrace (M7b-T2, the M7b plan's "T2 The early look"): a trace of one Loom route, for looking into why a
// route came out as it did. One line of JSON per event (a stage, a search try, a refusal by our exact check,
// a drawing try of the fallback, what was left) into a file the caller names (`perfboard-engine run
// --loom-trace <file>`). It is the base of BACKLOG B167 ("why a connection stayed unrouted").
//
// - Off by default. Loom's code holds a LoomTrace pointer that is null when the trace is off; every place
//   that writes to it checks the pointer first, and nothing else: no clock is read, no text is made.
// - It never changes a route: it only reads what Loom did. One limit: a route cut short by its time budget
//   stops where the clock says, and the trace's own work takes time, so such a route can stop at another
//   place with the trace on (as on a slower machine). A route that ends within its budget is the same.
// - It never costs a route: a file that can't be opened or written is said once on stderr, and the trace
//   stops there (HasFailed); the route goes on. The caller catches what its own looks throw (Fail).
// - The trace's times (a stage's wall time, a drawing try's) come from the steady clock and are never part of
//   a result.
// - The lines are appended in the order things happen; each has "ev" first, then its keys in the order the
//   code adds them. The kernel's README lists the events.
//
// No KiCad here (perfboard_kernel), so the unit tests need none.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Pours.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/NetTrees.hpp"
#include "perfboard/solvers/PourJoins.hpp"
#include "perfboard/solvers/RouteCopper.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::kernel {

// One trace line: a JSON object, its keys in the order they were added. Texts are escaped as JSON asks.
class TraceLine
{
public:
    // An object with no "ev" key (to nest in another line).
    TraceLine();
    // A line for event `event`: {"ev":"<event>", ...}.
    explicit TraceLine(std::string_view event);

    TraceLine& AddInt(std::string_view key, std::int64_t value);
    // A time in ms, with 3 decimals.
    TraceLine& AddMs(std::string_view key, double ms);
    TraceLine& AddFlag(std::string_view key, bool value);
    TraceLine& AddText(std::string_view key, std::string_view value);
    TraceLine& AddInts(std::string_view key, std::span<const std::uint32_t> values);
    TraceLine& AddTexts(std::string_view key, std::span<const std::string> values);
    TraceLine& AddObject(std::string_view key, const TraceLine& value);
    TraceLine& AddObjects(std::string_view key, std::span<const TraceLine> values);

    // The object as JSON text, on one line.
    [[nodiscard]] std::string GetText() const;

private:
    void AddKey(std::string_view key);

    std::string m_text; // "{" and the pairs so far, with no closing brace
};

// `text` as a JSON string, quotes included.
[[nodiscard]] std::string JsonQuoted(std::string_view text);

class LoomTrace
{
public:
    // Opens `path` to add lines at its end (the caller empties it first if it wants). If it can't, the trace
    // has failed (Fail): nothing is thrown.
    explicit LoomTrace(const std::filesystem::path& path);

    // Writes `line` as one line (nothing once the trace has failed). If the file can't be written, the trace
    // fails (Fail).
    void Write(const TraceLine& line);

    // Writes out what is held so far (the stage and pass lines do, so a killed run keeps the trace up to
    // its last stage or pass).
    void Flush();

    // The trace stops: a last line {"ev":"trace_failed","why":...} if the file can still take it, and
    // "perfboard: Loom's trace stopped: <why> ..." once on stderr. Later writes do nothing.
    void Fail(std::string_view why);

    [[nodiscard]] bool HasFailed() const noexcept { return m_hasFailed; }

private:
    std::filesystem::path m_path;
    std::ofstream m_out;
    bool m_hasFailed = false;
};

// Why `trace` can't be Loom's trace file, or nothing if it can (`perfboard-engine run --loom-trace`, which
// empties it first): it is one of `inputs` (the board, the request file: a swapped argument would empty it),
// or it is a file that has text and doesn't start as a trace does ({"ev"). A file that isn't there, or is
// empty, is fine.
[[nodiscard]] std::optional<std::string> TraceFileProblem(const std::filesystem::path& trace,
                                                          std::span<const std::filesystem::path> inputs);

// A pad as the trace names it: its part's unique name and its number, "U5.17" (a pad with no number: "U5.").
[[nodiscard]] std::string TracePadName(const model::Board& model, model::PadIndex pad);

// A pad near another, and the gap between their copper boxes (0 if they touch or overlap).
struct NearPad
{
    model::PadIndex pad;
    std::int64_t gapNm = 0;

    bool operator==(const NearPad&) const = default;
};

// What stands round `pad` (for the trace's look at a connection left, BACKLOG B362): the pads of another net
// (or of none) that share a copper layer with it and whose copper box comes within `reachNm` of its own,
// nearest first, then by pad index. Boxes as our search sees pads: the facts' copper box at the part's pose.
[[nodiscard]] std::vector<NearPad> PadsNear(const model::Board& model, const model::RoutingFacts& facts,
                                            model::PadIndex pad, std::int64_t reachNm);

// M7c (BACKLOG B438): the lines that let a reader name the stage that drew each via of the final copper.
// Every piece in the store has a number (solvers::PieceId), and a number is given again only after a put
// back took its piece away. So a via of the final copper was made by the last line that names its number
// among the vias it wrote: a `try` line's `new_vias` (TraceViaIds), a fallback `draw` line's `new_vias` or
// `same_vias` (TraceSwappedVias), and nothing else makes a via. The `final_via` lines (TraceFinalVias) name
// the vias that stand at the end, and the `final` lines (AddFinal) each connection's chain of copper then.

// The numbers of the vias among `pieces` (which must be in `store`, or have been), in the order given.
[[nodiscard]] std::vector<std::uint32_t> TraceViaIds(const solvers::RouteCopper& store,
                                                     std::span<const solvers::PieceId> pieces);

// What a kept fallback try did to the vias: it takes a touched net's copper out of the store and puts KiCad's
// router's copy of it in under new numbers, mostly the same copper. A via that came in on the very spot of a
// via of its net that went out is the old one again (`same`: pairs, the old number first); the rest are new.
struct SwappedVias
{
    std::vector<std::uint32_t> fresh;
    std::vector<std::uint32_t> same; // old, new, old, new, ...
};
[[nodiscard]] SwappedVias TraceSwappedVias(const solvers::RouteCopper& store,
                                           std::span<const solvers::PieceId> wentOut,
                                           std::span<const solvers::PieceId> cameIn);

// One `final_via` line for each via of Loom's own in the store (the board's fixed copper is left out, as from
// the tracks), in the store's order: its number, net, place and `made_for`, the connection it was made for.
// -1 means the piece now in the store was put in by the fallback (which ties no piece to a connection); its
// maker can still be an earlier try, through the fallback line's `same_vias`. `netNames` by net index. L1-V2:
// a power or ground join's via is Loom's (made for no connection, -1) and its line ends with `"pour": true`.
[[nodiscard]] std::vector<TraceLine> TraceFinalVias(const solvers::RouteCopper& store,
                                                    std::span<const std::string> netNames);

// Adds to `line` (a connection's line, event `final`) how the connection stands at the end: `state`
// ("joined": copper joins its pads, whoever drew it; else "left", or "not_tried": the layers leave it no
// way); `chain_vias`, the numbers of Loom's own vias on the store's chain between its pads, from its first
// pad (RouteCopper::FindChain, the engine's own walk; the board's fixed vias are left out, as from the
// `final_via` lines and the tracks; empty when nothing joins them); `chain_came_on`, for each of those vias
// the name of the copper layer (`facts`) of the track the chain came along to it ("": it came straight from
// the first pad or from another via; FindChain names no pad, so a pad of the net passed on the way is not
// seen: the piece before it counts); and `planned_vias` (the global plan's layer changes for it).
TraceLine& AddFinal(TraceLine& line, const solvers::RouteCopper& store, const model::RoutingFacts& facts,
                    const solvers::Connection& pads, bool isTried, std::int64_t plannedVias);

// L1-V2 (the M7c plan's "T6a's rule and design", points 2, 3 and 10; LoomTracePours.cpp): the plan of the
// power and ground joins, written before the first pass. One `pour_join` line per walled-in pad of a net
// with a pour, in the plan's order: `pad`, `net`, `walled_on` (the layers asked, each walled), `why`
// (`no_access`: the exact check refuses a track's end at its centre; `closed`: every start cell is closed;
// `copper`: another net's copper there for good is in the way), `wall_kind` and `wall_pad` (the wall named on
// the lowest of them; "copper" and "" for copper), `end` (`via`, `no_site`), `no_site_why` ("",
// `no_pour_on_another_layer`, `walled_at_minimum`, `nothing_in_reach`), `layer` (the stub's; "" with no
// site), `neck_nm`, `stub_nm`, `via_x_nm`, `via_y_nm` and `pour_layer` (-1, -1 and "" with no via), the
// stub's shape (`dir`: 0 east, then each 45 degrees clockwise, -1 with no site; `first_steps`; `turn`:
// "left", "right" or ""; `second_steps`; `toward_centre`: the first leg points toward the part's centre),
// `placed` (whether its copper went into the store) and `new_vias` (the store's numbers of its via once
// placed). Then one `stage` line `pour_joins`: its time `ms`, `left` (empty), `walled_in` (those lines),
// `via`, `no_site`, `signal_walled_in` with `signal_pads` (walled-in pads of nets with no pour, by name:
// BACKLOG B646), `placed`, and `failed` (why the plan could not be made: then no join is placed, and the
// route goes on as without them).
struct PourJoinsTrace
{
    std::span<const solvers::WalledInPad> walled;
    std::span<const solvers::PourJoin> joins; // PlanPourJoins's answer for `walled`
    // By join: the store's numbers of its via once placed (empty with no site); an empty
    // span: nothing was placed (the switch is off, or the plan failed).
    std::span<const std::vector<std::uint32_t>> laidVias;
    std::string_view failure;
    double ms = 0.0;
};
[[nodiscard]] std::vector<TraceLine>
TracePourJoins(const model::Board& model, const model::RoutingFacts& facts, const model::RoutingWalls& walls,
               const model::PourFacts& pours, const PourJoinsTrace& plan);

} // namespace perfboard::kernel
