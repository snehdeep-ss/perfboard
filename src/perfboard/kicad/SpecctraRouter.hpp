// SpecctraRouter (D1-T13, ADR-0016): routes a board through Freerouting, the pinned external autorouter,
// without changing the board. KiCad's own Specctra export writes the board as a design file (DSN) into a
// fresh job folder under the engine's data folder; the DSN gets D1-T2's edits (DsnText.hpp: track widths,
// clearances and vias raised to the board's own minimums, zone copper left out); then Freerouting runs on it
// as a child process, boxed in: in an empty network namespace (`unshare -rn`, no network reachable),
// killed if the engine dies (`setpriv --pdeathsig KILL`), with an environment of its own (nothing of the
// engine's passed on), analytics and telemetry off (its settings file written by us first), its settings,
// logs, Java temp folder, preferences and home inside the job folder, its optimizer and neckdown off, a pass
// budget (so the same board gives the same session) and a time limit (only a safety stop). It returns the
// session file (SES) Freerouting wrote; BoardEditor::ImportRouting takes it into the board. The job folder is
// deleted at the end, whatever happened.
//
// No KiCad types in this header. Use it on the thread that loaded the board, never while DRC runs: the export
// flips bottom parts and back outside any commit (KiCad's own way; the board is unchanged after, ADR-0016
// point 6).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/ExistingTracks.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

class BOARD; // KiCad's class, under KiCad's name

namespace perfboard::kicad {

inline constexpr const char* k_routerName = "freerouting";
inline constexpr const char* k_routerVersion = "2.5.0"; // the version scripts/get-freerouting.sh pins

// Where scripts/get-freerouting.sh puts the launcher:
// <tools>/freerouting-<version>-linux-x64/bin/freerouting, with <tools> = build/tools (the engine's own
// programs are in build/<type>/bin, so ../../tools from there).
[[nodiscard]] std::filesystem::path FreeroutingIn(const std::filesystem::path& toolsFolder);

// The SHA-256 of `bytes` as 64 hex digits (the hashes in RouterRun).
[[nodiscard]] std::string Sha256Hex(const std::string& bytes);

struct RouterSettings
{
    std::filesystem::path launcher; // Freerouting's launcher (scripts/get-freerouting.sh prints it)
    std::int32_t maxPasses = 0;     // Freerouting's pass budget (-mp); 0: its own default (100)
    std::int32_t timeLimitMs = 0;   // a safety stop: past it the run is killed (k_TimedOut); 0: none
    ExistingTracks existing = ExistingTracks::k_Keep;
};

// What a run was and gave, as the journal keeps it (plain data, no times: the same run gives the same
// record).
struct RouterRun
{
    std::string router;                 // k_routerName
    std::string version;                // k_routerVersion
    std::string binarySha256;           // of the jar Freerouting runs from
    std::vector<std::string> arguments; // Freerouting's own, paths relative to the job folder
    std::vector<std::string> dsnEdits;  // what DsnText changed
    std::string dsnSha256;              // of the DSN as handed over, without its first line
    std::string outputSha256;           // of the session file it wrote (B317: was sessionSha256)
    // What the run did with the board's own tracks: the import must do the same (BoardEditor::ImportRouting).
    ExistingTracks existing = ExistingTracks::k_Keep;
    // Loom only (M7-T5): the copper layers the job allowed, as it asked for them (empty: every layer the
    // board allows each net, M7-T11). For Loom, `outputSha256` is the sha256 of the track list the journal
    // keeps, and the Freerouting fields are empty.
    std::vector<std::int32_t> allowedLayers;
    // Loom only (M7-T11): the board's rules Loom can't read, left to the full DRC (their names in its rules
    // file: a condition that names a place), and the nets the board's layer rules or the job's allowed
    // layers leave no way, so not tried (sorted).
    std::vector<std::string> rulesLeftToDrc;
    std::vector<std::string> netsNotTried;
    // Loom only (M7-T12b): a call into KiCad's router ran as long as one of its clock limits, so a limit may
    // have fired and changed the route (DetailRouter::MayHaveHitTimeLimit). False is certain: no limit
    // changed the route. Journal entries from before Loom 0.4 lack it and read back false: never checked.
    bool mayHaveHitTimeLimit = false;
    // Loom only (M7b-T8): whether its fallback was on for this route (the job's choice, or the default then),
    // so a journal says how its route was made. None for Freerouting and for Loom entries from before.
    std::optional<bool> loomFallback;

    bool operator==(const RouterRun&) const = default;
};

enum class RouterOutcome : std::uint8_t {
    k_Routed,      // a session file came back (Freerouting may still have left connections unrouted)
    k_Unavailable, // no Freerouting at the launcher's path, or its box (unshare, setpriv) can't start
    k_TimedOut,    // stopped at the time limit
    k_Cancelled,
    // the export or the DSN edits failed, the job folder's path can't go in the box, or Freerouting ended
    // without a session file (`message` says why)
    k_Failed,
};

struct RouterResult
{
    RouterOutcome outcome = RouterOutcome::k_Failed;
    std::string message; // empty when routed
    std::string hint;    // what to do about it, when there is something (k_Unavailable)
    RouterRun run;
    std::string sessionText; // the session file as Freerouting wrote it (k_Routed only)
    double exportMs = 0.0;   // KiCad's export and the DSN edits; never in a journal
    double routerMs = 0.0;   // Freerouting, from start to end or stop; never in a journal
};

// Routes `board` as it is now; its own tracks go into the DSN as `settings.existing` says. Never changes the
// board. Throws core::EngineException k_IoError if the job folder can't be made, or Freerouting's
// settings file can't be written (a DSN that can't be written is k_Failed).
[[nodiscard]] RouterResult RunFreerouting(BOARD& board, const RouterSettings& settings,
                                          const std::atomic<bool>* cancel = nullptr);

} // namespace perfboard::kicad
