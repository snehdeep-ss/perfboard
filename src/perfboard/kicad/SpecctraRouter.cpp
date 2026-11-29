// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/SpecctraRouter.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/ChildProcess.hpp"
#include "perfboard/kicad/DsnBoard.hpp"
#include "perfboard/kicad/DsnText.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/ScratchFolder.hpp"
#include "perfboard/kicad/TrackLocks.hpp"

#include <algorithm>
#include <board.h>
#include <board_design_settings.h>
#include <chrono>
#include <format>
#include <fstream>
#include <ki_exception.h>
#include <picosha2.h>
#include <reporter.h>
#include <specctra_import_export/specctra.h>
#include <sstream>
#include <system_error>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::string ReadFile(const std::filesystem::path& path)
{
    const std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The job folder's own folders for Freerouting and its Java runtime.
void MakeOwnFolders(const std::filesystem::path& job)
{
    std::error_code error;
    for (const char* own : {"fr", "tmp", "home", "prefs"}) {
        std::filesystem::create_directory(job / own, error);
        if (error) {
            throw core::EngineException(core::ErrorCode::k_IoError,
                                        "can't make " + (job / own).string() + ": " + error.message());
        }
    }
}

// KiCad's export into the job folder, then D1-T2's edits and the board's own tracks as `run.existing` says;
// returns the DSN as handed over.
std::string ExportDsn(BOARD& board, const ScratchFolder& job, RouterRun& run)
{
    WX_STRING_REPORTER warnings;
    std::size_t kept = 0;
    std::size_t keptOnNets = 0;
    {
        const TrackLocks locks(board, run.existing == ExistingTracks::k_Keep); // exported as fixed wiring
        DSN::ExportBoardToSpecctraFile(
            &board, wxString::FromUTF8((job.GetPathConst() / "board.dsn").string()), &warnings);
        kept = locks.GetCount();
        keptOnNets = locks.CountOnNets();
    }
    std::string text = ReadFile(job.GetPathConst() / "board.dsn");
    text = dsn::RaiseToMinimums(std::move(text), dsn::ReadMinimums(board), run.dsnEdits);
    text = dsn::DropZoneCopper(std::move(text), run.dsnEdits);
    text = dsn::WithEdgeClearance(std::move(text), board, run.dsnEdits);
    text = dsn::WithDrawnCopper(std::move(text), board, run.dsnEdits);
    text = dsn::WithPowerLayersClosed(std::move(text), board, run.dsnEdits);
    switch (run.existing) {
    case ExistingTracks::k_Keep:
        run.dsnEdits.push_back(std::format("{} tracks and vias kept as fixed wiring", keptOnNets));
        if (kept > keptOnNets) { // kept on the board, but Freerouting can't see them (BACKLOG B162)
            run.dsnEdits.push_back(
                std::format("{} netless tracks and vias kept, not in the DSN", kept - keptOnNets));
        }
        break;
    case ExistingTracks::k_RipUp:
        text = dsn::MakeWiringRoutable(std::move(text), run.dsnEdits);
        break;
    case ExistingTracks::k_Clear:
        text = dsn::DropWiring(std::move(text), run.dsnEdits);
        break;
    }
    if (!warnings.GetMessages().IsEmpty()) {
        run.dsnEdits.push_back("KiCad's export warned: " + ToText(warnings.GetMessages()));
    }
    static_cast<void>(job.WriteFile("board.dsn", text));
    return text;
}

// Freerouting's settings, written before it starts: it would otherwise write its defaults, telemetry on, even
// with -da (D1-T2). Its servers off, the GUI off, its log in the job folder. It needs a profile ID (a UUID;
// it stops without one): the nil UUID, the same in every run and naming no one.
std::string SettingsJson(const std::filesystem::path& frFolder)
{
    return std::format(R"({{
  "version": "{}",
  "profile": {{"id": "00000000-0000-0000-0000-000000000000", "email": "", "allow_telemetry": false,
               "allow_contact": false}},
  "usage_and_diagnostic_data": {{"disable_analytics": true}},
  "gui": {{"enabled": false}},
  "api_server": {{"enabled": false}},
  "mcp_server": {{"enabled": false}},
  "logging": {{"file": {{"enabled": true, "location": "{}"}}}}
}}
)",
                       k_routerVersion, (frFolder / "freerouting.log").string());
}

// Freerouting's own arguments, paths relative to the job folder (the child starts in it).
std::vector<std::string> Arguments(const RouterSettings& settings)
{
    std::vector<std::string> arguments = {"-de",
                                          "board.dsn",
                                          "-do",
                                          "board.ses",
                                          "-da",
                                          "--gui.enabled=false",
                                          "--router.optimizer.enabled=false",
                                          "--router.automatic_neckdown=false"};
    if (settings.maxPasses > 0) {
        arguments.insert(arguments.end(), {"-mp", std::to_string(settings.maxPasses)});
    }
    arguments.insert(arguments.end(), {"--user_data_path=fr", "--logging.file.location=fr"});
    return arguments;
}

// The box: an empty network namespace (`unshare -rn`: no network at all), and inside it `setpriv --pdeathsig
// KILL`, so Freerouting dies with the engine (set inside the namespace, where no credential change clears it
// again). Its whole environment is ours: Java's files in the job folder (BACKLOG B109: no perf data in /tmp;
// temp, home and preferences here), a fixed locale and time zone, and nothing from the engine's environment.
ChildSpec BoxedChild(const RouterSettings& settings, const RouterRun& run, const std::filesystem::path& job,
                     const std::atomic<bool>* cancel)
{
    ChildSpec spec;
    spec.argv = {"unshare", "-rn", "setpriv", "--pdeathsig", "KILL", settings.launcher.string()};
    spec.argv.insert(spec.argv.end(), run.arguments.begin(), run.arguments.end());
    spec.environment = {
        "PATH=/usr/bin:/bin",
        "LANG=C.UTF-8",
        "TZ=UTC",
        std::format("HOME={}/home", job.string()),
        std::format("TMPDIR={}/tmp", job.string()),
        std::format("JAVA_TOOL_OPTIONS=-XX:-UsePerfData -Djava.io.tmpdir={0}/tmp -Duser.home={0}/home "
                    "-Djava.util.prefs.userRoot={0}/prefs",
                    job.string())};
    spec.workDir = job;
    spec.logPath = job / "freerouting.out";
    spec.timeLimitMs = settings.timeLimitMs;
    spec.cancel = cancel;
    return spec;
}

// The last part of Freerouting's own output, for a failure message.
std::string Tail(const std::string& log)
{
    constexpr std::size_t k_tailBytes = 600;
    return log.substr(log.size() > k_tailBytes ? log.size() - k_tailBytes : 0);
}

// Java's options split on spaces and the settings file is JSON written as text, so the job folder's path may
// not hold whitespace, quotes, a backslash or control characters (a HOME with a space would quietly break the
// box). Other bytes, UTF-8 letters too, are fine.
bool IsPlainPath(const std::filesystem::path& path)
{
    return std::ranges::none_of(path.string(), [](const char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte <= ' ' || byte == 0x7F || c == '"' || c == '\'' || c == '\\';
    });
}

// What the run ended as, once it has ended.
void TakeOutcome(const ChildResult& child, const ScratchFolder& job, const RouterSettings& settings,
                 RouterResult& result)
{
    const std::filesystem::path session = job.GetPathConst() / "board.ses";
    const std::string log = ReadFile(job.GetPathConst() / "freerouting.out");
    if (!child.isStarted) {
        result.outcome = RouterOutcome::k_Unavailable;
        result.message = "can't start Freerouting's box (unshare, setpriv): " + child.error;
        result.hint = "install util-linux (it has unshare and setpriv)";
    } else if (child.isTimedOut) {
        result.outcome = RouterOutcome::k_TimedOut;
        result.message =
            std::format("Freerouting was stopped at its time limit ({} ms)", settings.timeLimitMs);
    } else if (child.isCancelled) {
        result.outcome = RouterOutcome::k_Cancelled;
        result.message = "the route was cancelled";
    } else if (log.starts_with("unshare:") || log.starts_with("setpriv:")) {
        result.outcome = RouterOutcome::k_Unavailable;
        result.message = "Freerouting's box can't start: " + Tail(log);
        result.hint =
            "this system may not allow user namespaces without root (unshare -rn), or setpriv is missing "
            "(util-linux); see ADR-0016 point 2";
    } else if (child.exitCode != 0 || !std::filesystem::exists(session)) {
        result.message =
            std::format("Freerouting ended (exit code {}{}) without a session file: {}", child.exitCode,
                        child.error.empty() ? "" : ", " + child.error, Tail(log));
    } else {
        result.sessionText = ReadFile(session);
        result.run.outputSha256 = Sha256Hex(result.sessionText);
        result.outcome = RouterOutcome::k_Routed;
    }
}

} // namespace

std::filesystem::path FreeroutingIn(const std::filesystem::path& toolsFolder)
{
    return toolsFolder / std::format("freerouting-{}-linux-x64", k_routerVersion) / "bin" / "freerouting";
}

std::string Sha256Hex(const std::string& bytes)
{
    return picosha2::hash256_hex_string(bytes.begin(), bytes.end());
}

RouterResult RunFreerouting(BOARD& board, const RouterSettings& settings, const std::atomic<bool>* cancel)
{
    RouterResult result;
    result.run.router = k_routerName;
    result.run.version = k_routerVersion;
    result.run.existing = settings.existing;
    const std::filesystem::path jar =
        settings.launcher.parent_path().parent_path() / "lib/app/freerouting-executable.jar";
    if (!std::filesystem::exists(settings.launcher) || !std::filesystem::exists(jar)) {
        result.outcome = RouterOutcome::k_Unavailable;
        result.message = "no Freerouting at " + settings.launcher.string();
        result.hint = "run scripts/get-freerouting.sh: it fetches the pinned Freerouting into build/tools/";
        return result;
    }
    result.run.binarySha256 = Sha256Hex(ReadFile(jar));

    const ScratchFolder job("route-jobs");
    if (!IsPlainPath(job.GetPathConst())) {
        result.message = "the engine's data folder " + job.GetPathConst().string() +
                         " holds characters Freerouting's box can't take (whitespace, quotes, a backslash)";
        return result;
    }
    MakeOwnFolders(job.GetPathConst());
    const Clock::time_point exportStart = Clock::now();
    try {
        result.run.dsnSha256 = dsn::HashWithoutFirstLine(ExportDsn(board, job, result.run));
    } catch (const IO_ERROR& error) {
        result.message = "KiCad's DSN export failed: " + KicadErrorText(error);
        return result;
    } catch (const core::EngineException& error) {
        result.message = std::string("the DSN could not be edited: ") + error.what();
        return result;
    }
    result.exportMs = MsSince(exportStart);
    static_cast<void>(job.WriteFile("fr/freerouting.json", SettingsJson(job.GetPathConst() / "fr")));

    result.run.arguments = Arguments(settings);
    const ChildResult child = RunChild(BoxedChild(settings, result.run, job.GetPathConst(), cancel));
    result.routerMs = child.durationMs;
    TakeOutcome(child, job, settings, result);
    return result;
}

} // namespace perfboard::kicad
