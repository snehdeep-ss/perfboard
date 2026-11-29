// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/DrcRulesFile.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"

#include <common.h>
#include <drc/drc_rule_parser.h>
#include <functional>
#include <ki_exception.h>
#include <richio.h>
#include <wildcards_and_files_ext.h>
#include <wx/filename.h>

namespace perfboard::kicad {

namespace {

wxFileName RulesPath(const BOARD& board)
{
    wxFileName path(board.GetFileName());
    path.SetExt(FILEEXT::DesignRulesFileExtension);
    return path;
}

} // namespace

bool HasRulesFile(const BOARD& board)
{
    return RulesPath(board).FileExists();
}

std::vector<std::shared_ptr<DRC_RULE>> ParseRulesFile(BOARD& board)
{
    const wxFileName path = RulesPath(board);
    const std::function<bool(wxString*)> resolver = [&board](wxString* token) {
        return !IsComponentClassSelector(*token) && board.ResolveTextVar(token, 0);
    };
    std::vector<std::shared_ptr<DRC_RULE>> rules;
    try {
        FILE_LINE_READER lines(path.GetFullPath());
        wxString text;
        while (char* line = lines.ReadLine()) {
            const wxString kiids = board.ConvertCrossReferencesToKIIDs(wxString(line));
            text << ExpandTextVars(kiids, &resolver, INTERNAL) << '\n';
        }
        DRC_RULES_PARSER parser(text, path.GetFullPath());
        parser.Parse(rules, nullptr); // no reporter: an error throws
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "the rules file KiCad's DRC read doesn't parse here: " +
                                        KicadErrorText(error));
    }
    return rules;
}

} // namespace perfboard::kicad
