// RenderMapping (D1-T3, D1-T15): a Render request's protobuf messages ↔ the renderer's and the Session's
// plain types. Pure functions: no KiCad, no gRPC (as ProtoMapping.hpp, whose rules it follows).
//
// The service checks a request first (view, format, the number of highlighted nets, region, width) and the
// net names on the board (UNKNOWN_NET); these only convert.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kernel/PictureMarks.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kicad/BoardRenderer.hpp"

namespace perfboard::api {

// Format unset means PNG; an unset region means the default view. No marks: those are ToPictureMarks'.
[[nodiscard]] kicad::RenderSpec ToRenderSpec(const engine::v2::RenderRequest& in);

// What the request asks to mark (D1-T15): highlighted nets, DRC errors, decoupling pairs, fixed parts.
[[nodiscard]] kernel::PictureMarks ToPictureMarks(const engine::v2::RenderRequest& in);

// The picture and what it shows, with a one-line summary for the AI: sizes in mm, layers by name, and what
// was marked, for each mark `asked` for (counts by colour and by reason; the DRC types not marked).
[[nodiscard]] engine::v2::RenderResponse ToProto(kernel::Picture in, kicad::ImageFormat format,
                                                 const kernel::PictureMarks& asked);

// M5-T9 (B117): how old the pours a picture shows are, as a "; ..." part of its summary: "; copper pours as
// filled at revision 0 (fresh)", or "; copper pours STALE since revision 3 (filled at revision 0; parts moved
// since, a route refills them)"; empty on a board with no pour.
[[nodiscard]] std::string PoursSummary(const kernel::PourAge& pours);

} // namespace perfboard::api
