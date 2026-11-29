// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcRecorded.hpp"

#include "ScopedDrcJudgedPass.hpp"
#include "ScopedDrcOracle.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::bench {

namespace {

using nlohmann::json;
using oracle::Edit;
using oracle::EditedPart;
using Session = kernel::Session;

// M5-T11: a file's request lines, parsed; comment lines (#) and blank lines left out. Throws on a line that
// doesn't parse.
std::vector<kernel::Request> ReadRequests(const std::filesystem::path& file)
{
    std::ifstream in(file);
    if (!in) {
        throw core::EngineException(core::ErrorCode::k_IoError, "can't read " + file.string());
    }
    std::vector<kernel::Request> requests;
    std::string line;
    std::int64_t number = 0;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty() || line.front() == '#') {
            continue;
        }
        kernel::ParsedRequest parsed = kernel::ParseRequestLine(line);
        if (!parsed.request) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        file.string() + ":" + std::to_string(number) + ": " + parsed.error);
        }
        requests.push_back(std::move(*parsed.request));
    }
    return requests;
}

// The parts a transaction's ops name (by refdes or ID), each once, as the board has them now.
std::vector<EditedPart> PartsNamed(const Session& session, const kernel::Transaction& transaction)
{
    using kernel::ItemRef;
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    std::vector<EditedPart> named;
    for (const kernel::Op& op : transaction.ops) {
        const ItemRef* item = std::visit(
            [](const auto& kind) -> const ItemRef* {
                if constexpr (requires { kind.item; }) {
                    return &kind.item;
                } else {
                    return nullptr;
                }
            },
            op.kind);
        if (item == nullptr) {
            continue;
        }
        const auto found = std::ranges::find_if(parts, [item](const kicad::FootprintInfo& part) {
            return item->kind == ItemRef::Kind::k_Refdes ? part.refdes == item->value
                                                         : part.id == item->value;
        });
        if (found != parts.end() &&
            std::ranges::find(named, found->id, &EditedPart::footprintId) == named.end()) {
            named.push_back({.footprintId = found->id, .refdes = found->refdes});
        }
    }
    return named;
}

// The start's requests (the board an AI was given), applied unchecked. Throws unless each is an apply that
// commits.
void ApplyStart(Session& session, const std::filesystem::path& start)
{
    for (const kernel::Request& request : ReadRequests(start)) {
        const auto* transaction = std::get_if<kernel::Transaction>(&request);
        if (transaction == nullptr || !session.Apply(*transaction).isCommitted) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "every line of " + start.string() + " must be an apply that commits");
        }
    }
}

// How an AI's recorded edits map onto this session: its revisions (0: the board it was given) as ours, and
// the parts each of our entries moved (an undo's: those of the entries it took back).
class RecordedRevisions
{
public:
    explicit RecordedRevisions(const std::uint64_t start) : m_ours{{0, start}} {}

    // The undo of `request` as an Edit of this session, or nothing if it would undo nothing here (the edits
    // it takes back were refused). Throws if it names a revision the AI's session never had.
    [[nodiscard]] std::optional<Edit> UndoOf(const kernel::UndoRequest& request,
                                             const std::uint64_t head) const
    {
        const auto target = m_ours.find(request.toRevision);
        if (target == m_ours.end()) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "an undo to revision " + std::to_string(request.toRevision) +
                                            ", which the recorded session never had");
        }
        if (target->second == head) {
            return std::nullopt;
        }
        Edit undo;
        undo.kind = oracle::EditKind::k_Undo;
        undo.undoTo = target->second;
        for (auto entry = m_moved.upper_bound(target->second); entry != m_moved.end(); ++entry) {
            for (const EditedPart& part : entry->second) {
                if (std::ranges::find(undo.parts, part.footprintId, &EditedPart::footprintId) ==
                    undo.parts.end()) {
                    undo.parts.push_back(part);
                }
            }
        }
        return undo;
    }

    // The AI's next revision is our `head`; `moved`: what our entry there moved (none if nothing was made).
    void Next(const std::uint64_t head, const std::vector<EditedPart>* moved)
    {
        m_ours[++m_theirs] = head;
        if (moved != nullptr) {
            m_moved[head] = *moved;
        }
    }

private:
    std::map<std::uint64_t, std::uint64_t> m_ours;            // the AI's revision -> ours
    std::map<std::uint64_t, std::vector<EditedPart>> m_moved; // our revision -> the parts its entry moved
    std::uint64_t m_theirs = 0;
};

} // namespace

json RunRecorded(Session& session, const ScopedDrcCheckOptions& options)
{
    if (!options.start.empty()) {
        ApplyStart(session, options.start);
    }
    const std::vector<kernel::Request> recorded = ReadRequests(options.recorded);
    JudgedPass pass(session, true, options.seed + 3);
    RecordedRevisions revisions(session.GetHeadRevision());
    const std::string stem = options.recorded.stem().string();
    std::int64_t applies = 0;
    std::int64_t undos = 0;
    std::int64_t refused = 0;
    std::int64_t number = 0;
    for (const kernel::Request& request : recorded) {
        std::optional<Edit> edit;
        if (const auto* transaction = std::get_if<kernel::Transaction>(&request)) {
            Edit made;
            made.kind = oracle::EditKind::k_Recorded;
            made.transaction = *transaction;
            made.transaction.checks = {}; // ApplyEdit asks for the scoped check
            made.parts = PartsNamed(session, *transaction);
            if (oracle::IsAccepted(session, made.transaction)) {
                edit = std::move(made);
                ++applies;
            }
        } else if (const auto* undo = std::get_if<kernel::UndoRequest>(&request)) {
            edit = revisions.UndoOf(*undo, session.GetHeadRevision());
            undos += edit ? 1 : 0;
        } else {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        options.recorded.string() +
                                            ": only apply and undo lines are recorded edits");
        }
        ++number;
        if (!edit) {
            ++refused;
            revisions.Next(session.GetHeadRevision(), nullptr);
            continue;
        }
        edit->label = stem + ":" + std::to_string(number);
        pass.Run(*edit, true);
        revisions.Next(session.GetHeadRevision(), &edit->parts);
    }
    json report = pass.Report();
    const bool isEmpty = applies == 0;
    report["recorded"] = {
        {"file", options.recorded.string()}, {"lines", number},     {"applies", applies}, {"undos", undos},
        {"refused_or_empty", refused},       {"none_made", isEmpty}};
    report["problems"] = report["problems"].get<std::int64_t>() + (isEmpty ? 1 : 0);
    SaveCopyIfAsked(session, options, report);
    return report;
}

} // namespace perfboard::bench
