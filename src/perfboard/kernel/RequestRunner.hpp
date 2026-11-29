// RequestRunner: answers one command-line request (JsonCodec.hpp) with a Session; the result line.
// Part of perfboard_kernel_session (it calls Session), so programs only read lines and print answers.

#pragma once

#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Session.hpp"

#include <string>

namespace perfboard::kernel {

// apply → "apply" result line, undo → "undo" result line, optimize_placement → its result line,
// fingerprint, journal (with the fingerprint at the head), footprints. Throws only what Session throws (bugs,
// KiCad failures).
[[nodiscard]] std::string AnswerRequest(Session& session, const Request& request);

} // namespace perfboard::kernel
