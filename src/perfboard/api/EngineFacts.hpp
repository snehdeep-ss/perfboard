// EngineFacts (L1-T10, B667): what this engine is, in one place: perfboard's version label, the commits it
// was built from, where its source is published, and its KiCad's facts (kicad::KicadFacts: the version by
// name, the board file versions it reads and writes). The engine program gathers them once at start; every
// SessionInfo carries them (ToProto), and `perfboard-engine --version` prints them (VersionLines), so both
// say the same.
//
// Deterministic: built from compiled-in constants only (no clock, no host name, no build path: BACKLOG B495).
//
// No KiCad, no gRPC beyond the generated message.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kicad/KicadFacts.hpp"

#include <string>
#include <vector>

namespace perfboard::api {

struct EngineFacts
{
    std::string version;       // perfboard's version label: "0.1.0" (CMake's PERFBOARD_VERSION)
    std::string engineCommit;  // short; empty if the build had no git
    std::string kicadCommit;   // short; empty if the build had no git
    std::string sourceAddress; // CMake's PERFBOARD_SOURCE_ADDRESS: "not published yet" until it is decided
    kicad::KicadFacts kicad;
};

[[nodiscard]] engine::v2::EngineFacts ToProto(const EngineFacts& facts);

// The plain lines `perfboard-engine --version` prints, in this order: the program and its version, the
// engine's commit, the KiCad it is built on (by name and commit), the newest board file version it reads, the
// board file versions it writes (the newest, then one for each older release), and the source address. An
// empty commit reads "unknown".
[[nodiscard]] std::vector<std::string> VersionLines(const EngineFacts& facts);

} // namespace perfboard::api
