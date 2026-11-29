// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicEditor.hpp"

#include "perfboard/kicad_sch/SchematicItems.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicPush.hpp"
#include "perfboard/schematic/DrawnGeometry.hpp"
#include "perfboard/schematic/Netlist.hpp"

#include <algorithm>
#include <kiface_base.h>
#include <kiid.h>
#include <sch_commit.h>
#include <sch_screen.h>
#include <sch_sheet_path.h>
#include <schematic.h>
#include <tool/tool_manager.h>
#include <utility>

namespace perfboard::kicad_sch {

using push_detail::StagedPush;

SchematicEditor::SchematicEditor(SchematicLoader& loader)
    : m_loader(loader), m_toolManager(std::make_unique<TOOL_MANAGER>())
{
    SCHEMATIC& schematic = m_loader.GetSchematic();
    // A bare tool manager: no view, no view controls, no frame (S-14's second exception). KiCad's own
    // headless context sets it up the same way (eeschema/api/headless_sch_context.cpp:37-43).
    m_toolManager->SetEnvironment(&schematic, nullptr, nullptr, Kiface().KifaceSettings(), nullptr);
    const items::Pages pages(schematic);
    schematic.SetCurrentSheet(pages.GetRootPathConst());
}

bool SchematicEditor::HasAnyItem() const
{
    const SCH_SHEET_LIST pages = m_loader.GetSchematic().Hierarchy();
    return std::ranges::any_of(
        pages, [](const SCH_SHEET_PATH& path) { return !path.LastScreen()->Items().empty(); });
}

SchematicEditor::~SchematicEditor() = default;

schematic::NetlistDiff SchematicEditor::Prove(const schematic::Design& intended,
                                              const schematic::SchematicLayout& layout)
{
    if (m_proofHookForTest) {
        m_proofHookForTest();
    }
    const schematic::Design drawn = ReadDesign(m_loader.GetSchematic());
    return schematic::CompareNetlists(schematic::MakeIntendedNetlist(intended), schematic::MakeNetlist(drawn),
                                      schematic::LocalLabelNetNames(layout, intended));
}

void SchematicEditor::Undo(StagedPush& staged)
{
    SCH_COMMIT undo(m_toolManager.get());
    push_detail::StageUndo(undo, staged);
    undo.Push(wxS("perfboard: drawing undone, a guard or the proof refused it"),
              SKIP_UNDO | DELETE_REMOVED_ITEMS);
}

EditResult SchematicEditor::Apply(const std::vector<schematic::DrawEdit>& edits,
                                  const schematic::Design& intended,
                                  const schematic::SchematicLayout& layoutAfter, const PushChecks checks)
{
    // The IDs of this push's items: the same in every process that made the same pushes before it.
    KIID::SeedGenerator(k_editSeedBase + m_pushCount);
    SCHEMATIC& schematic = m_loader.GetSchematic();
    const push_detail::ItemCensus before = push_detail::TakeCensus(schematic);
    StagedPush staged;
    push_detail::ItemCensus expected;
    bool isPushed = false;
    // Builds everything first (a throw there changes nothing), then stages it; a throw while staging or
    // pushing puts the changed texts, fields and sheet places back.
    try {
        push_detail::StageEdits(schematic, *m_toolManager, edits, intended, layoutAfter, staged);
        expected = push_detail::ExpectedAfterPush(before, staged);
        isPushed = !staged.commit->Empty();
        if (isPushed) {
            // No DELETE_REMOVED_ITEMS: removed items stay alive and ours, so a refused push can put them
            // back.
            staged.commit->Push(wxS("perfboard: drawing"), SKIP_UNDO);
        }
    } catch (...) {
        push_detail::PutChangedBack(staged);
        throw;
    }
    staged.removed = std::move(staged.toRemove); // off their pages now: ours until kept or put back
    staged.toRemove.clear();
    // The order after a push (T2.10 rule 2): K8's guard, the needed-junction guard, then the proof.
    if (isPushed) {
        push_detail::CheckCleanUpChangedNothing(expected, push_detail::TakeCensus(schematic), layoutAfter,
                                                edits);
    }
    EditResult result;
    try {
        if (isPushed) { // B885: after every push
            result.wouldJoin =
                push_detail::FindNeededJunctions(schematic, staged, intended, layoutAfter, edits);
        }
        if (result.wouldJoin.empty() && checks.proof == ProofMode::k_Prove) {
            result.diff = Prove(intended, layoutAfter);
        }
    } catch (...) {
        if (isPushed) {
            Undo(staged); // a guard or the proof could not run: the push does not stay
        }
        throw;
    }
    result.isProven = result.wouldJoin.empty() && result.diff.IsEqual();
    if (!result.isProven && isPushed) {
        Undo(staged);
    } else if (result.isProven && isPushed) {
        ++m_pushCount;
    }
    return result;
}

} // namespace perfboard::kicad_sch
