// HeadlessProgram: starts KiCad's core without any windows, and shuts it down again.
//
// Creating one starts wxWidgets with no display, installs the engine's program object
// (EnginePgm), starts KiCad's settings manager and registers the board editor's settings (KiCad's
// board-editing code asks for them; ADR-0011), and loads KiCad's default font (else the first edit
// pays for it). Destroying it shuts all of that down in
// reverse order. Create it first in main(), and let everything that uses KiCad end before it.
//
// KiCad keeps process-wide singletons, so only one HeadlessProgram may exist per process.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>

namespace perfboard::kicad {

class EnginePgm;

// The engine's own data folder, ~/.local/share/perfboard/engine (/tmp/... if HOME is unset): KiCad's config
// and cache folders live in it, and so does any scratch file the engine writes (pictures, D1-T3), and
// `serve`'s default socket. Never the user's board folders. M5-T13 (B450): the environment variable
// PERFBOARD_ENGINE_DATA, when set and not empty, names another folder (a relative one is taken from the
// current folder), so a check run (scripts/smoke.sh) can keep its engines apart from every other engine of
// the same user. Worked out once, at the first call (the engine's start); doesn't create the folder.
[[nodiscard]] std::filesystem::path EngineDataFolder();

class HeadlessProgram
{
public:
    // Throws core::EngineException (k_Internal) if KiCad can't start.
    // argc/argv are passed on to wxWidgets, which may read its own options from them.
    HeadlessProgram(int argc, char** argv);
    ~HeadlessProgram();

    HeadlessProgram(const HeadlessProgram&) = delete;
    HeadlessProgram& operator=(const HeadlessProgram&) = delete;
    HeadlessProgram(HeadlessProgram&&) = delete;
    HeadlessProgram& operator=(HeadlessProgram&&) = delete;

    // How many worker threads KiCad's thread pool has for full work (a full DRC, a refill, a route: DRC and
    // other jobs run on it). By default one per hardware thread; KiCad's advanced config can change that. Not
    // the pool's size at this moment: a scoped DRC runs it smaller for a while (M5-T7a, KicadThreads.hpp).
    [[nodiscard]] std::int64_t GetWorkerThreadCount() const;

private:
    // Undoes whatever the constructor got done, in reverse order. Used by the destructor and when
    // the constructor fails part-way (returned error or thrown exception).
    void Shutdown() noexcept;

    std::unique_ptr<EnginePgm> m_program;
    bool m_isWxStarted = false;
};

} // namespace perfboard::kicad
