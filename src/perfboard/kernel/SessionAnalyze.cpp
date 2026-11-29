// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).
//
// Session::Analyze (M5-T18): the physics estimates on the board at the head (kernel::RunAnalyses), with the
// model the session keeps, the copper it reads on ask (GetCopperConst) and, for the too-thin check with
// currents, the pads' copper (kicad::ReadRoutingApart, on a thread of its own, kept for the revision it was
// read at, as the copper).

#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/RoutingReader.hpp"

#include <utility>
#include <variant>

namespace perfboard::kernel {

AnalysisAnswer Session::Analyze(const AnalysisAsk& ask)
{
    CheckUsable();
    std::variant<analysis::AnalysisScope, ErrorInfo> scope = ResolveAnalysisScope(m_model, ask);
    if (auto* error = std::get_if<ErrorInfo>(&scope)) {
        AnalysisAnswer refused;
        refused.error = std::move(*error);
        refused.revision = GetHeadRevision();
        refused.pours = GetPourAgeConst();
        return refused;
    }
    const model::Copper& copper = GetCopperConst();
    const model::RoutingFacts* pads = nullptr;
    if (NeedsPadCopper(ask)) {
        // A revision number is never given twice, so it names the pads' places and layers (a flip moves a
        // pad to the other side).
        if (!m_padCopper || m_padCopperRevision != GetHeadRevision()) {
            m_padCopper = kicad::ReadRoutingApart(m_loader->GetBoard(), m_model); // no ID drawn here (B447)
            m_padCopperRevision = GetHeadRevision();
        }
        pads = &m_padCopper.value();
    }
    return RunAnalyses(m_model, m_modelAsOpened, copper, pads,
                       {.revision = GetHeadRevision(), .pours = GetPourAgeConst()}, ask,
                       std::get<analysis::AnalysisScope>(scope));
}

} // namespace perfboard::kernel
