#include "perfboard/kernel/RequestRunner.hpp"

#include <type_traits>
#include <variant>

namespace perfboard::kernel {

std::string AnswerRequest(Session& session, const Request& request)
{
    return std::visit(
        [&session]<typename TRequest>(const TRequest& body) -> std::string {
            if constexpr (std::is_same_v<TRequest, Transaction>) {
                return ApplyResultLine("apply", session.Apply(body));
            } else if constexpr (std::is_same_v<TRequest, UndoRequest>) {
                return ApplyResultLine("undo", session.Undo(body.toRevision, body.intent, body.checks));
            } else if constexpr (std::is_same_v<TRequest, DrcRequest>) {
                return DrcLine(session.RunDrc());
            } else if constexpr (std::is_same_v<TRequest, FingerprintRequest>) {
                return FingerprintLine(session.ComputeFingerprint());
            } else if constexpr (std::is_same_v<TRequest, PlacementRequest>) {
                return OptimizeResultLine(session.OptimizePlacement(body));
            } else if constexpr (std::is_same_v<TRequest, RouteRequest>) {
                return RouteResultLine(session.Route(body));
            } else if constexpr (std::is_same_v<TRequest, JournalRequest>) {
                return JournalLine(session.GetHeaderConst(), session.GetJournalConst(),
                                   session.ComputeFingerprint());
            } else {
                static_assert(std::is_same_v<TRequest, FootprintsRequest>, "every request must be answered");
                return FootprintsLine(session.ListFootprints());
            }
        },
        request);
}

} // namespace perfboard::kernel
