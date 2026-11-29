// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/HeadlessProgram.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/EnginePgm.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadThreads.hpp"

#include <clocale>
#include <cstdlib>
#include <font/font.h>
#include <ki_exception.h>
#include <kiface_base.h>
#include <pcbnew_settings.h>
#include <pgm_base.h>
#include <properties/property_mgr.h>
#include <settings/settings_manager.h>
#include <string>
#include <wx/init.h>

namespace perfboard::kicad {

namespace {

// True while a HeadlessProgram exists. KiCad has process-wide singletons, so only one may.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): process-wide by nature.
bool s_isRunning = false;

// setenv, getenv and setlocale are not thread-safe. These helpers run once, at start-up, before
// KiCad starts any threads, and they must: KiCad reads these settings when it starts.
// NOLINTBEGIN(concurrency-mt-unsafe): single-threaded start-up, see above.

// Sets an environment variable, replacing any value it had.
void ForceEnv(const char* name, const std::string& value)
{
    if (setenv(name, value.c_str(), /* overwrite */ 1) != 0) {
        throw core::EngineException(core::ErrorCode::k_Internal, std::string("can't set ") + name);
    }
}

// Keeps the engine away from the user's desktop KiCad settings, and lets it find KiCad's
// data files in the build tree. The config and cache folders are always the engine's own, even
// if the user set KICAD_CONFIG_HOME for desktop KiCad: KiCad writes settings files there.
void SetEngineEnvironment()
{
    const std::string base = EngineDataFolder().string();

    ForceEnv("KICAD_CONFIG_HOME", base + "/kicad-config");
    ForceEnv("KICAD_CACHE_HOME", base + "/kicad-cache");
    ForceEnv("KICAD_RUN_FROM_BUILD_DIR", "1");
    // Lift the limit on findings per type (patch 0008): past KiCad's limits its answers are wrong, not just
    // short.
    ForceEnv("KICAD_DRC_VIOLATION_LIMIT", "100000");
}

// UTF-8 so part values like "100µF" or "4.7kΩ" convert cleanly; still a dot as decimal point.
void SetUtf8Locale()
{
    if (std::setlocale(LC_ALL, "C.UTF-8") == nullptr) {
        static_cast<void>(std::setlocale(LC_ALL, "C"));
    }
}

// NOLINTEND(concurrency-mt-unsafe)

// KiCad's board-editing code asks for the board editor's settings, e.g. BOARD_COMMIT::Push
// (board_commit.cpp:702), and asserts (printing a call stack) on EVERY call if they were never
// registered. Register them the way the board editor does (pcbnew/pcbnew.cpp:759-770). They live in
// the engine's own config folder (SetEngineEnvironment), never in the user's.
void RegisterBoardEditorSettings()
{
    // The settings manager owns the object; Kiface() only keeps a pointer to it (Shutdown clears it).
    // pcbnew registers its footprint-editor and 3D-viewer settings first because migrating OLD
    // config files reads into them; the engine's own config folder never has old files, so we don't.
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): KiCad's API takes ownership of a raw pointer.
    auto* settings = Pgm().GetSettingsManager().RegisterSettings(new PCBNEW_SETTINGS);
    Kiface().InitSettings(settings);
}

// PERFBOARD_ENGINE_DATA if set and not empty (a relative name against the current folder), else HOME's
// folder.
std::filesystem::path FolderFromEnvironment()
{
    // NOLINTBEGIN(concurrency-mt-unsafe): read once, before any thread of ours
    const char* named = std::getenv("PERFBOARD_ENGINE_DATA");
    if (named != nullptr && *named != '\0') {
        return std::filesystem::absolute(named);
    }
    const char* home = std::getenv("HOME");
    // NOLINTEND(concurrency-mt-unsafe)
    return std::filesystem::path(home != nullptr ? home : "/tmp") / ".local/share/perfboard/engine";
}

} // namespace

std::filesystem::path EngineDataFolder()
{
    // Worked out once, at the first call (the engine's start): a later change of the environment or of the
    // current folder can't move it.
    static const std::filesystem::path folder = FolderFromEnvironment();
    return folder;
}

HeadlessProgram::HeadlessProgram(int argc, char** argv)
{
    PB_ASSERT_ALWAYS(!s_isRunning, "only one HeadlessProgram may exist per process");
    s_isRunning = true;

    // From here on, any failure (a `false` from KiCad or a thrown exception) must undo what
    // was done so far, because the destructor won't run for a half-built object.
    try {
        SetEngineEnvironment();

        if (!wxInitialize(argc, argv)) {
            throw core::EngineException(core::ErrorCode::k_Internal, "wxWidgets failed to start");
        }
        m_isWxStarted = true;

        SetUtf8Locale();

        m_program = std::make_unique<EnginePgm>();
        SetPgm(m_program.get());

        if (!Pgm().InitPgm(/* aHeadless */ true)) {
            throw core::EngineException(core::ErrorCode::k_Internal, "KiCad program failed to start");
        }

        RegisterBoardEditorSettings();
        PROPERTY_MANAGER::Instance().Rebuild();
        // KiCad loads its default (stroke) font the first time it measures a text, e.g. in the first
        // commit: about 55 ms and 110 MB once (ADR-0011). Load it now, so edit timings don't depend on
        // whether it was already loaded.
        static_cast<void>(KIFONT::FONT::GetFont());
    } catch (const IO_ERROR& error) {
        Shutdown();
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad failed to start: " + KicadErrorText(error));
    } catch (...) {
        Shutdown();
        throw;
    }
}

// NOLINTNEXTLINE(readability-convert-member-functions-to-static): only valid while KiCad runs.
std::int64_t HeadlessProgram::GetWorkerThreadCount() const
{
    return static_cast<std::int64_t>(CountAllKicadThreads()); // not the pool now: a scoped DRC shrinks it
}

HeadlessProgram::~HeadlessProgram()
{
    Shutdown();
}

// noexcept on purpose: if KiCad throws while shutting down, the process stops (std::terminate).
// Don't "fix" that with an empty catch: KiCad would be left half shut down.
void HeadlessProgram::Shutdown() noexcept
{
    if (m_program) {
        // Kiface() lives for the whole process; don't leave it pointing at settings that the settings
        // manager is about to free.
        Kiface().InitSettings(nullptr);
        m_program->Destroy();
        m_program.reset(); // the settings manager ends here, while wxWidgets is still running
        SetPgm(nullptr);
    }
    if (m_isWxStarted) {
        wxUninitialize();
        m_isWxStarted = false;
    }
    s_isRunning = false;
}

} // namespace perfboard::kicad
