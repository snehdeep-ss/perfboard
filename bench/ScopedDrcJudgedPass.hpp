// ScopedDrcJudgedPass: perfboard-scoped-drc-check's part 1, one edit at a time (M5-T7b; moved out of
// ScopedDrcCheck.cpp in M5-T11 when the recorded AI edits came, ScopedDrcRecorded.hpp). Each edit is made,
// then (unless the pass is unchecked) checked and judged against the full DRC before and after it, and the
// answer's own claims checked. Since M5-T9 the edit is made through Apply or Undo with scoped_drc, so its
// check is the one an AI gets; its new, changed and resolved findings and the kept findings after it are
// judged too (KeptTally); and after the board as loaded and each hostile or planted edit, the check of parts
// named (PartsPass, B499). Since M5-T10 the refills between the edits are judged too (RefillTally).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "ScopedDrcCheckOptions.hpp"
#include "ScopedDrcExtraPasses.hpp"
#include "ScopedDrcJudge.hpp"
#include "ScopedDrcOracle.hpp"
#include "ScopedDrcTally.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace perfboard::bench {

// A full DRC of the session's board. `base`: whether it renews the findings an edit's check compares with
// (only the first of a pass). A KiCad failure stops the run.
[[nodiscard]] oracle::DrcResult
FullDrc(kernel::Session& session, kernel::Session::FindingBase base = kernel::Session::FindingBase::k_Renew);

// M5-T11 (exit check 9): the board as it is now saved where --save-copy says (nothing if it says nothing),
// for kicad-cli's second look; the report names the file.
void SaveCopyIfAsked(kernel::Session& session, const ScopedDrcCheckOptions& options, nlohmann::json& report);

class JudgedPass
{
public:
    // `isChecked` false: the edits are only made (the speed pass's set-up). Checked, it starts with a full
    // DRC (the base) and the parts pass on the board as loaded.
    JudgedPass(kernel::Session& session, bool isChecked, std::uint64_t seed);

    // `isPlanted`: a planted, hostile or recorded edit. After it, a jump or a flip, the parts pass runs.
    void Run(const oracle::Edit& edit, bool isPlanted = false);

    // M5-T10: a refill of every pour between the edits, judged by the full DRCs around it (RefillTally);
    // every second one is undone and redone too. It resets the kept findings (B614), so the full DRC after it
    // starts them again for the edits that follow.
    void Refill(oracle::EditMaker& maker);

    [[nodiscard]] std::int64_t Problems() const noexcept;

    // `problems` adds an empty pass: an edit not judged, or nothing compared.
    [[nodiscard]] nlohmann::json Report() const;

private:
    // The refill just made (revision `filled`) undone back to `before` and redone, both asked to check: the
    // board before it and after it exactly, neither checked (a scoped DRC never looks at pours), and why
    // said.
    std::vector<std::string> UndoAndRedo(std::uint64_t before, const kicad::BoardFingerprint& atBefore,
                                         std::uint64_t filled);

    kernel::Session* m_session;
    bool m_isChecked;
    oracle::DrcResult m_last;
    double m_firstFullDrcMs = 0.0; // B609: the full DRC right after the board opened
    ScopedDrcTally m_tally;
    KeptTally m_kept;
    PartsPass m_parts;
    RefillTally m_refillTally;
    oracle::AnswerClaims m_claims;
    oracle::CountByName m_kinds;
    std::int64_t m_edits = 0;
    std::int64_t m_refills = 0;
};

} // namespace perfboard::bench
