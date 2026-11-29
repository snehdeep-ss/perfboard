// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicProgram.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/kicad_sch/SchematicPgm.hpp"

#include <clocale>
#include <cstdlib>
#include <font/font.h>
#include <ki_exception.h>
#include <kiface_base.h>
#include <kiway.h>
#include <libraries/library_manager.h>
#include <pgm_base.h>
#include <properties/property_mgr.h>
#include <settings/kicad_settings.h>
#include <settings/settings_manager.h>
#include <string>
#include <wx/init.h>
#include <wx/window.h>

namespace perfboard::kicad_sch {

namespace {

// True while a SchematicProgram exists. KiCad has process-wide singletons, so only one may.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): process-wide by nature.
bool s_isRunning = false;

// setenv, getenv and setlocale are not thread-safe. These helpers run once, at start-up, before KiCad starts
// any threads, and they must: KiCad reads these settings when it starts.
// NOLINTBEGIN(concurrency-mt-unsafe): single-threaded start-up, see above.

void ForceEnv(const char* name, const std::string& value)
{
    if (setenv(name, value.c_str(), /* overwrite */ 1) != 0) {
        throw core::EngineException(core::ErrorCode::k_Internal, std::string("can't set ") + name);
    }
}

// Keeps the worker away from the user's desktop KiCad settings (KiCad writes settings files into its config
// folder), and lets it find KiCad's data files in the build tree.
void SetWorkerEnvironment()
{
    const std::string base = WorkerDataFolder().string();
    ForceEnv("KICAD_CONFIG_HOME", base + "/kicad-config");
    ForceEnv("KICAD_CACHE_HOME", base + "/kicad-cache");
    ForceEnv("KICAD_RUN_FROM_BUILD_DIR", "1");
}

// UTF-8 so part values like "100µF" convert cleanly; still a dot as decimal point.
void SetUtf8Locale()
{
    if (std::setlocale(LC_ALL, "C.UTF-8") == nullptr) {
        static_cast<void>(std::setlocale(LC_ALL, "C"));
    }
}

std::filesystem::path EngineFolderFromEnvironment()
{
    const char* named = std::getenv("PERFBOARD_ENGINE_DATA");
    if (named != nullptr && *named != '\0') {
        return std::filesystem::absolute(named);
    }
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "/tmp") / ".local/share/perfboard/engine";
}

// NOLINTEND(concurrency-mt-unsafe)

} // namespace

std::filesystem::path WorkerDataFolder()
{
    static const std::filesystem::path folder = EngineFolderFromEnvironment() / "schematic";
    return folder;
}

std::size_t CountTopLevelWindows()
{
    return wxTopLevelWindows.GetCount();
}

SchematicProgram::SchematicProgram(int argc, char** argv)
{
    PB_ASSERT_ALWAYS(!s_isRunning, "only one SchematicProgram may exist per process");
    s_isRunning = true;

    // From here on, any failure must undo what was done so far: the destructor won't run for a half-built
    // object.
    try {
        SetWorkerEnvironment();

        if (!wxInitialize(argc, argv)) {
            throw core::EngineException(core::ErrorCode::k_Internal, "wxWidgets failed to start");
        }
        m_isWxStarted = true;

        SetUtf8Locale();

        m_program = std::make_unique<SchematicPgm>();
        SetPgm(m_program.get());

        if (!Pgm().InitPgm(/* aHeadless */ true)) {
            throw core::EngineException(core::ErrorCode::k_Internal, "KiCad program failed to start");
        }

        // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): the settings manager takes ownership.
        Pgm().GetSettingsManager().RegisterSettings(new KICAD_SETTINGS);
        if (!Kiface().OnKifaceStart(&Pgm(), KFCTL_CLI, /* aKiway */ nullptr)) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "KiCad's schematic settings failed to start");
        }
        m_isKifaceStarted = true;
        Pgm().GetLibraryManager().LoadGlobalTables();

        PROPERTY_MANAGER::Instance().Rebuild();
        // KiCad loads its default (stroke) font the first time it measures a text. Load it now, so the first
        // load's time doesn't depend on it (as the board half does).
        static_cast<void>(KIFONT::FONT::GetFont());
    } catch (const IO_ERROR& error) {
        Shutdown();
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad failed to start: " + ErrorText(error));
    } catch (...) {
        Shutdown();
        throw;
    }
}

SchematicProgram::~SchematicProgram()
{
    Shutdown();
}

// noexcept on purpose: if KiCad throws while shutting down, the process stops (std::terminate). Don't "fix"
// that with an empty catch: KiCad would be left half shut down.
void SchematicProgram::Shutdown() noexcept
{
    if (m_program) {
        if (m_isKifaceStarted) {
            Kiface().OnKifaceEnd(); // Kiface() lives for the whole process: it must not keep freed settings
            m_isKifaceStarted = false;
        }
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

} // namespace perfboard::kicad_sch
