// License: GPL-3.0-or-later (links KiCad).
//
// The session's checks, copies, views and request answers (split from SchematicSession.cpp by meaning,
// BACKLOG B884, M8b2-T7): what a caller reads of the session, apart from its journal and its replays.

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/SchematicDowngrade.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/SchematicSession.hpp"
#include "perfboard/kicad_sch/SchematicSheets.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kicad_sch {

using schematic::SchErrorInfo;

schematic::ErcReport SchematicSession::RunErc()
{
    CheckUsable();
    schematic::ErcReport report = kicad_sch::RunErc(*m_loader);
    RemoveErcMarkers(*m_loader);
    return report;
}

SavedCopy SchematicSession::SaveCopy(const std::filesystem::path& newFolder)
{
    CheckUsable();
    return SaveSchematicCopy(*m_loader, newFolder);
}

schematic::SheetView SchematicSession::ViewSheet(const std::string& sheet)
{
    CheckUsable();
    return kicad_sch::ViewSheet(m_loader->GetSchematic(), sheet);
}

schematic::RenderedSheet SchematicSession::PlotSheet(const std::string& sheet, const bool isSvg,
                                                     const std::int32_t widthPx)
{
    CheckUsable();
    return kicad_sch::PlotSheet(m_loader->GetSchematic(), sheet, isSvg, widthPx, NextScratchPath("plot"));
}

std::map<std::string, std::string> SchematicSession::SaveCopyFiles(std::vector<std::string>& notes)
{
    std::optional<schematic::SchDowngrade> none;
    return SaveCopyFilesFor({}, notes, none);
}

std::map<std::string, std::string>
SchematicSession::SaveCopyFilesFor(const schematic::SaveCopyParams& ask, std::vector<std::string>& notes,
                                   std::optional<schematic::SchDowngrade>& downgrade)
{
    CheckUsable();
    const std::filesystem::path folder = NextScratchPath("copy");
    const std::filesystem::path older = NextScratchPath("older");
    std::map<std::string, std::string> files;
    const auto removeBoth = [&] {
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
        std::filesystem::remove_all(older, ignored);
    };
    try {
        const SavedCopy saved = SaveSchematicCopy(*m_loader, folder);
        for (const std::string& file : saved.files) {
            const std::ifstream in(folder / file, std::ios::binary);
            std::ostringstream bytes;
            bytes << in.rdbuf();
            if (!in || !bytes) {
                throw core::EngineException(core::ErrorCode::k_IoError,
                                            "can't read the saved copy's " + file);
            }
            files.emplace(file, bytes.str());
        }
        notes.emplace_back(
            "the project's local settings (.kicad_prl: the editors' view state) are not copied");
        for (const OlderSheet& sheet : saved.olderSheets) {
            notes.push_back(
                std::format("{} was written by KiCad file version {} (ours: {}); KiCad's load can "
                            "change an older file, so this first copy may differ from it in more "
                            "than its version (B516)",
                            sheet.file, sheet.fileVersion, saved.ourFileVersion));
        }
        if (!ask.kicadTarget.empty()) {
            downgrade = DowngradeSchematicCopy(folder, saved.rootSheet.filename().string(), older, ask);
        }
    } catch (...) {
        removeBoth();
        throw; // the caller answers it
    }
    removeBoth();
    return files;
}

std::filesystem::path SchematicSession::GetRootSheet() const
{
    return m_loader->GetRootSheetConst();
}

std::string AnswerRequest(SchematicSession& session, const std::size_t number,
                          const schematic::SchematicRequest& request)
{
    const auto* undo = std::get_if<schematic::UndoToRequest>(&request);
    const auto* layout = std::get_if<schematic::LayoutRequest>(&request);
    try {
        if (undo != nullptr) {
            return schematic::ToJsonLine(number, session.UndoTo(undo->revision));
        }
        if (layout != nullptr) {
            return schematic::ToJsonLine(number, session.Layout(layout->sheets));
        }
        return schematic::ToJsonLine(number,
                                     session.Apply(std::get<schematic::SchematicTransaction>(request)));
    } catch (const core::EngineException& error) {
        // A request's own error is its answer, and the next request runs; a bug (k_Internal, or a session
        // that could not rebuild its head) ends the run.
        if (error.GetCode() == core::ErrorCode::k_Internal || session.IsBroken()) {
            throw;
        }
        const SchErrorInfo refusal{std::string(core::ToString(error.GetCode())), error.what(),
                                   "nothing was changed: correct the request and send it again"};
        if (undo != nullptr) {
            return schematic::ToJsonLine(
                number, schematic::UndoReport{false, undo->revision, session.GetHeadRevision(), refusal});
        }
        schematic::TransactionReport report;
        report.revision = session.GetHeadRevision();
        std::vector<std::string> opIds{std::string(schematic::k_layoutOpId)}; // a re-layout's one result
        if (layout == nullptr) {
            opIds.clear();
            for (const schematic::SchOp& op : std::get<schematic::SchematicTransaction>(request).ops) {
                opIds.push_back(op.opId);
            }
        }
        for (std::string& opId : opIds) {
            schematic::SchOpResult result;
            result.opId = std::move(opId);
            result.status = schematic::SchOpResult::Status::k_Skipped;
            report.results.push_back(std::move(result));
        }
        report.refusal = refusal;
        return schematic::ToJsonLine(number, report);
    }
}

} // namespace perfboard::kicad_sch
