// EngineServer: runs the engine's gRPC server (ADR-0013). Serve() starts gRPC (its own threads), then runs
// the BoardThread on the calling thread, which must be the thread that started KiCad (HeadlessProgram),
// until `stopRequested` becomes true (SIGTERM / SIGINT in the engine program). Then it stops taking calls,
// finishes the jobs already taken (a running placement job sees the flag and is cancelled: it commits
// nothing), closes the session (unload, no save), shuts gRPC down and removes its Unix socket file.
// If that hasn't ended within ServerOptions::stopGrace of the stop request (a job stuck in a call that never
// returns, B601), the process ends at once with k_exitJobStuckAtStop, its socket file removed
// (LastResortStop.hpp).
//
// Addresses (M3-Q8, local only): "unix:<absolute path>" or "127.0.0.1:<port>". A stale socket file at the
// path (left by a crash) is removed first; any other file there is refused, and so is a socket another live
// engine listens on or holds (B450: two engines of one user, from two checkouts, share the default path; the
// server holds a lock on the path for its whole life: SocketClaim.hpp).

#pragma once

#include "perfboard/api/BoardThread.hpp"
#include "perfboard/api/EngineService.hpp"

#include <atomic>
#include <chrono>
#include <string>

namespace perfboard::api {

struct ServerOptions
{
    std::string address;
    int maxMessageMb = 64; // send and receive limit per message (gRPC's default receive limit is 4 MB)
    // B601: how long after a stop request the engine may take to end on its own. A stop means stop: place and
    // route jobs are cancelled at the stop and end at once, but any other call still running then (a full
    // DRC, an export, a picture) or waiting behind it is not, and if it hasn't ended by the grace it loses
    // its answer (the engine ends with k_exitJobStuckAtStop). No user file is half-written by that: the
    // engine returns bytes, and the adapter writes the files.
    std::chrono::milliseconds stopGrace{30'000};
};

// The process's exit code when a job did not end within ServerOptions::stopGrace of a stop request.
inline constexpr int k_exitJobStuckAtStop = 4;

// True if `address` is one Serve() accepts.
[[nodiscard]] bool IsLocalAddress(const std::string& address);

// Blocks until stopped. Throws core::EngineException (k_InvalidArgument for a refused address, k_Conflict for
// a socket another engine listens on, k_IoError if gRPC can't listen). `service` must have been made with
// `board`.
void Serve(EngineService& service, BoardThread& board, const ServerOptions& options,
           const std::atomic<bool>& stopRequested);

} // namespace perfboard::api
