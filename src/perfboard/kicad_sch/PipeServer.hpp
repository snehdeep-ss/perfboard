// PipeServer: `perfboard-schematic serve-pipe`, the worker the engine starts for one schematic session
// (M8b-T8, ADR-0030 points 1 and 2; the rules: "M8b-T8: the API rules" in
// docs/plan/milestones/M8b-schematic-engine.md). It reads request lines on its standard input and writes one
// answer line per request (the protocol: schematic/PipeProtocol.hpp, and this folder's README, "The pipe
// protocol"). It holds at most one SchematicSession, made by `open`.
//
// - A request's own error is its answer (ok false, with a code and a hint), and the next request runs: a
//   line that is no request (BAD_REQUEST, UNKNOWN_METHOD, REQUEST_TOO_BIG: a line over 8 MB is skipped
//   unread), a method before `open` (NO_PROJECT), a second `open` (PROJECT_OPEN), an unknown sheet
//   (UNKNOWN_SHEET), a width the plotter can't make (BAD_RENDER), and any core::EngineException of the
//   session that is not k_Internal (its code in capitals: NOT_FOUND, IO_ERROR, ...). A refused transaction or
//   undo is no error: `apply`, `undo_to` and `layout` (M8b2-T8) answer the report (AnswerRequest), accepted
//   or not.
// - A bug (k_Internal, an exception that is not ours, a session that could not rebuild its head) is answered
//   with code INTERNAL as the last line, and the server ends (exit code 1).
// - `quit`, or the end of its input (the engine is gone), ends it (exit code 0).
//
// Its answers go to a copy of the standard output taken before KiCad starts (TakeStdoutForAnswers): the
// standard output itself then points at the standard error, so nothing KiCad prints can break a line.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad_sch/SchematicSession.hpp"

namespace perfboard::kicad_sch {

// Takes the standard output for the answers: returns a copy of it, and points the standard output at the
// standard error. Call it before anything else writes. Throws core::EngineException (k_IoError) if it can't.
[[nodiscard]] int TakeStdoutForAnswers();

// Serves requests from `inputFd` with answers on `answerFd` until `quit`, the end of the input or a bug (see
// the top). Returns the exit code: 0, or 1 after a bug. Never throws. Needs a running SchematicProgram.
[[nodiscard]] int ServePipe(int inputFd, int answerFd, const SessionStamp& stamp) noexcept;

} // namespace perfboard::kicad_sch
