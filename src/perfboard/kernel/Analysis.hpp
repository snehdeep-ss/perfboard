// Analysis (M5-T18): the physics estimates an Analyze call asks for (power loops, return paths, tracks too
// thin), run on the board at the head and kept to the call's scope. KiCad-free: the Session gives it the
// model and the copper it holds (Session::Analyze, SessionAnalyze.cpp), so it is unit-tested without KiCad.
//
// Each analysis is the library's own (analysis::MeasurePowerLoops, FindReturnPathProblems,
// FindTooThinTracks), on the same inputs `perfboard-engine hello` gives it, so a full scope at revision 0
// answers what `hello` prints: the decoupling pairs come from the board as opened (analysis::FindDecoupling
// with it, fixed for the session, as a placement job's), the copper is the head's (fills as they are, stale
// after a placement edit), and the pads' copper for the too-thin check's own-copper test only when currents
// are given (as `hello`). The scope rules are analysis::AnalysisScope's. Reads only.

#pragma once

#include "perfboard/analysis/AnalysisScope.hpp"
#include "perfboard/analysis/PowerLoops.hpp"
#include "perfboard/analysis/ReturnPath.hpp"
#include "perfboard/analysis/TooThin.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"
#include "perfboard/model/Geometry.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::kernel {

// The analyses built (the proto's AnalysisKind RETURN_PATH, LOOP_AREA and TOO_THIN).
enum class AnalysisKind : std::uint8_t { k_ReturnPath, k_PowerLoops, k_TooThin };

struct AnalysisAsk
{
    std::vector<AnalysisKind> kinds; // each once
    enum class Scope : std::uint8_t { k_Full, k_Region, k_Items };
    Scope scope = Scope::k_Full;
    model::Box region;          // k_Region: board axes, nm, min at most max
    std::vector<ItemRef> items; // k_Items: parts by refdes (or unique name) or uuid, nets by name
    std::vector<analysis::NetCurrent> currents;
    bool shouldListSlow = false; // the return path's findings on nets no name calls fast, listed too
};

struct AnalysisAnswer
{
    // REF_KIND_NOT_ALLOWED (a group or a region name), UNKNOWN_REF (a part or net the board hasn't), with
    // nothing analysed.
    std::optional<ErrorInfo> error;
    std::uint64_t revision = 0;
    PourAge pours;
    analysis::AnalysisScope scope;
    // Each set when asked for.
    std::optional<analysis::ScopedPowerLoops> powerLoops;
    std::optional<analysis::ScopedReturnPath> returnPath;
    std::optional<analysis::ScopedTooThin> tooThin;
    bool areFillsStale = false;    // the copper's (Copper::AreFillsStale)
    bool isStackupAssumed = false; // the copper's stackup is KiCad's default
    std::string whyStackupAssumed;
};

// The ask's scope on `board`, or why not (REF_KIND_NOT_ALLOWED, UNKNOWN_REF naming every unknown name).
[[nodiscard]] std::variant<analysis::AnalysisScope, ErrorInfo> ResolveAnalysisScope(const model::Board& board,
                                                                                    const AnalysisAsk& ask);

// Whether the too-thin check will want the pads' copper: it is asked for, with currents.
[[nodiscard]] bool NeedsPadCopper(const AnalysisAsk& ask) noexcept;

// The head the analyses are run at: its revision and its pours' age, carried into the answer.
struct AnalysisHead
{
    std::uint64_t revision = 0;
    PourAge pours;
};

// Runs every analysis `ask` names, kept to `scope` (ResolveAnalysisScope's), on `head` (the model at the
// head), `asOpened` (the model as opened: the decoupling pairs), `copper` (the head's) and `pads` (the pads'
// copper, or nullptr: not read, and the own-copper test then reads fills only, and says so). Deterministic:
// the same inputs give the same answer.
[[nodiscard]] AnalysisAnswer RunAnalyses(const model::Board& head, const model::Board& asOpened,
                                         const model::Copper& copper, const model::RoutingFacts* pads,
                                         const AnalysisHead& at, const AnalysisAsk& ask,
                                         const analysis::AnalysisScope& scope);

} // namespace perfboard::kernel
