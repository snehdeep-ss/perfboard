// TransactionReport: what happened to one schematic transaction, from the op planner (M8b-T5) through the
// drawing (M8b-T6) to the commit and the proof (kicad_sch's TransactionRunner): each op's result, whether the
// transaction stayed, and if not, why (with the proof's findings, naming the nets). Plain data; the worker
// prints it as one JSON line (TransactionJson.hpp), and M8b-T8 maps it to the proto.

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::schematic {

// Why a transaction was refused after it was planned and drawn: the drawing put into KiCad's schematic did
// not prove equal to the intended design (KiCad's netlist of it differs). The push was undone. A stable
// string, part of the API (never change it).
inline constexpr std::string_view k_proofFailedCode = "PROOF_FAILED";

// M8b2-T6b (T2.10 rule 2): after a push of the readable drawing, KiCad's own list of needed junctions on a
// changed page was not empty: nothing is joined yet in the worker, but KiCad's editor, or an older or newer
// KiCad, would join the nets there. The push was taken back. Our own bug, like PROOF_FAILED. Stable.
inline constexpr std::string_view k_drawingWouldJoinCode = "DRAWING_WOULD_JOIN";

// A PWR_FLAG the drawing added (the planner's rule: a power net fed only through a connector or a battery).
struct PwrFlagNote
{
    std::string net;
    PinRef pin;            // the feed pin it sits on
    std::string reference; // "#FLG01"
    std::string why;       // PowerNet::flagReason

    bool operator==(const PwrFlagNote&) const = default;
};

// What a page note says happened on a page (B904): the API takes a note's finding type from this, never from
// the sentence's words. Grown: the page is bigger than A3 or than it was; shrunk: the re-layout put it on a
// smaller paper (M8b2-T8, the one place a page shrinks); labels redrawn: the step drew a part's side's lone
// labels again to make room for a changed net's label (M8b2-T8c, T2.11 rule 5c; LabelsRedrawnNote), or drew a
// changed net's own label again on a stub teed off its lane or wire (M8b2-T8f, T2.11 rule 5e; LabelTeedNote).
enum class PageNoteKind : std::uint8_t {
    k_Grown,
    k_Shrunk,
    k_LabelsRedrawn,
};

// The kind as the worker's report writes it: "grown", "shrunk", "labels_redrawn" (stable, part of the pipe
// protocol).
[[nodiscard]] constexpr std::string_view ToString(const PageNoteKind kind) noexcept
{
    switch (kind) {
    case PageNoteKind::k_Grown:
        return "grown";
    case PageNoteKind::k_Shrunk:
        return "shrunk";
    case PageNoteKind::k_LabelsRedrawn:
        return "labels_redrawn";
    }
    return "grown";
}

// One page note: its kind and its plain sentence.
struct PageNote
{
    PageNoteKind kind = PageNoteKind::k_Grown;
    std::string text;

    bool operator==(const PageNote&) const = default;
};

// Each sentence as a note of kind k_Grown (SheetPageNotes' sentences, TidyLayout.hpp: each says a page is
// bigger than A3 or than it was).
[[nodiscard]] inline std::vector<PageNote> GrownPageNotes(std::vector<std::string> sentences)
{
    std::vector<PageNote> notes;
    notes.reserve(sentences.size());
    for (std::string& sentence : sentences) {
        notes.push_back(PageNote{PageNoteKind::k_Grown, std::move(sentence)});
    }
    return notes;
}

struct TransactionReport
{
    bool isAccepted = false;    // the transaction's changes are in the schematic (or it had none to make)
    std::uint64_t revision = 0; // the design's revision after it (unchanged when refused or nothing changed)
    std::vector<SchOpResult> results; // the planner's, one per op
    // Set when refused: the planner's transaction error, else the first refused op's error, else the
    // drawing's refusal (SchematicDrawing.hpp's codes), else k_drawingWouldJoinCode or k_proofFailedCode.
    std::optional<SchErrorInfo> refusal;
    std::vector<NetlistFinding> findings; // the proof's, when it refused
    std::vector<PwrFlagNote> pwrFlags;    // PWR_FLAGs this transaction added
    // Q103 a: one note for each sheet the drawing put on a bigger page ("sheet power grew from A3 to A2: the
    // new parts did not fit A3"; SheetPageNotes, TidyLayout.hpp), with its kind (B904). Since M8b2-T7 a
    // transaction's page grows only when its new parts do not fit (T2.11); a shrink is the tidy op's (T8).
    // M8b2-T8c: one note of kind k_LabelsRedrawn for each part side whose labels the step drew again (T2.11
    // rule 5c); M8b2-T8f: and one for each label it teed off its own wire (T2.11 rule 5e).
    std::vector<PageNote> pageNotes;
    // M8b2-T6b (T2.10 rule 4): with the worker's `run --check-overlaps`, H1's pairs by KiCad's own boxes
    // (FindBoxOverlaps on the pages the push changed) after an accepted push; none when the check is off.
    std::optional<std::int64_t> overlapPairs;
};

// What happened to one `undo_to` request (M8b-T7: undo is a replay of the journal, kicad_sch's
// SchematicSession).
struct UndoReport
{
    bool isDone = false;        // revision `undoTo`'s state is back, as a new revision
    std::uint64_t undoTo = 0;   // the revision asked for
    std::uint64_t revision = 0; // the head after it: the new undo_to entry's, or the head as it was
    // Set when not done: READ_ONLY_PROJECT, UNKNOWN_REVISION, NOTHING_TO_UNDO, or REPLAY_DIFFERS (the replay
    // did not give the journal's state again; the session is at the head it was).
    std::optional<SchErrorInfo> refusal;
};

} // namespace perfboard::schematic
