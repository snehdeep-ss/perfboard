// The Session's pictures (D1-T3, D1-T15): kicad::BoardRenderer on the board at the head, with the marks the
// caller asked for worked out first (PictureMarks.hpp).

#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/KicadThreads.hpp"

namespace perfboard::kernel {

Picture Session::Render(kicad::RenderSpec spec, const PictureMarks& marks)
{
    CheckUsable();
    kicad::SizeKicadThreadPool(kicad::ThreadUse::k_All); // M5-T7a: a scoped DRC may have left the pool small
    Picture out;
    spec.marks = kicad::RenderMarks{};
    spec.marks.highlightNets = marks.highlightNets;
    if (marks.annotateFindings) {
        AddFindingMarks(RunDrc(), spec.marks, out.counts);
    }
    if (marks.markDecoupling) {
        AddDecouplingMarks(m_model, m_modelAsOpened, spec.marks, out.counts);
    }
    if (marks.markFixedParts) {
        AddFixedPartMarks(m_model, spec.marks, out.counts);
    }
    out.image = kicad::BoardRenderer(m_loader->GetBoard()).Render(spec);
    out.counts.findingsMarked = out.image.findingsMarked;
    return out;
}

} // namespace perfboard::kernel
