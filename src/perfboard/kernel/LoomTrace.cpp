// LoomTrace (M7b-T2): LoomTrace.hpp says what and why.

#include "perfboard/kernel/LoomTrace.hpp"

#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <ios>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace perfboard::kernel {

std::string JsonQuoted(const std::string_view text)
{
    std::string quoted = "\"";
    for (const char c : text) {
        switch (c) {
        case '"':
            quoted += "\\\"";
            break;
        case '\\':
            quoted += "\\\\";
            break;
        case '\n':
            quoted += "\\n";
            break;
        case '\r':
            quoted += "\\r";
            break;
        case '\t':
            quoted += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20U) {
                quoted += std::format("\\u{:04x}", static_cast<unsigned>(static_cast<unsigned char>(c)));
            } else {
                quoted += c; // UTF-8 bytes pass as they are
            }
        }
    }
    return quoted + "\"";
}

TraceLine::TraceLine() : m_text("{")
{
}

TraceLine::TraceLine(const std::string_view event) : m_text("{")
{
    AddText("ev", event);
}

void TraceLine::AddKey(const std::string_view key)
{
    if (m_text.size() > 1) {
        m_text += ',';
    }
    m_text += JsonQuoted(key);
    m_text += ':';
}

TraceLine& TraceLine::AddInt(const std::string_view key, const std::int64_t value)
{
    AddKey(key);
    m_text += std::to_string(value);
    return *this;
}

TraceLine& TraceLine::AddMs(const std::string_view key, const double ms)
{
    AddKey(key);
    m_text += std::format("{:.3f}", ms);
    return *this;
}

TraceLine& TraceLine::AddFlag(const std::string_view key, const bool value)
{
    AddKey(key);
    m_text += value ? "true" : "false";
    return *this;
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): a key, then its value, as JSON writes them
TraceLine& TraceLine::AddText(const std::string_view key, const std::string_view value)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    AddKey(key);
    m_text += JsonQuoted(value);
    return *this;
}

TraceLine& TraceLine::AddInts(const std::string_view key, const std::span<const std::uint32_t> values)
{
    AddKey(key);
    m_text += '[';
    for (std::size_t k = 0; k < values.size(); ++k) {
        m_text += (k == 0 ? "" : ",") + std::to_string(values[k]);
    }
    m_text += ']';
    return *this;
}

TraceLine& TraceLine::AddTexts(const std::string_view key, const std::span<const std::string> values)
{
    AddKey(key);
    m_text += '[';
    for (std::size_t k = 0; k < values.size(); ++k) {
        m_text += (k == 0 ? "" : ",") + JsonQuoted(values[k]);
    }
    m_text += ']';
    return *this;
}

TraceLine& TraceLine::AddObject(const std::string_view key, const TraceLine& value)
{
    AddKey(key);
    m_text += value.GetText();
    return *this;
}

TraceLine& TraceLine::AddObjects(const std::string_view key, const std::span<const TraceLine> values)
{
    AddKey(key);
    m_text += '[';
    for (std::size_t k = 0; k < values.size(); ++k) {
        m_text += (k == 0 ? "" : ",") + values[k].GetText();
    }
    m_text += ']';
    return *this;
}

std::string TraceLine::GetText() const
{
    return m_text + "}";
}

LoomTrace::LoomTrace(const std::filesystem::path& path) : m_path(path), m_out(path, std::ios::app)
{
    if (!m_out) {
        Fail("can't open " + path.string());
    }
}

void LoomTrace::Write(const TraceLine& line)
{
    if (m_hasFailed) {
        return;
    }
    m_out << line.GetText() << '\n';
    if (!m_out) {
        Fail("can't write " + m_path.string());
    }
}

void LoomTrace::Flush()
{
    if (m_hasFailed) {
        return;
    }
    m_out.flush();
    if (!m_out) {
        Fail("can't write " + m_path.string());
    }
}

void LoomTrace::Fail(const std::string_view why)
{
    if (m_hasFailed) {
        return;
    }
    m_hasFailed = true;
    if (m_out) {
        m_out << TraceLine("trace_failed").AddText("why", why).GetText() << '\n';
        m_out.flush();
    }
    // The trace never costs a route, so this can't be an error: it is said once, where the engine says
    // things (stderr).
    static_cast<void>(std::fputs(
        std::format("perfboard: Loom's trace stopped: {}; the route goes on without it\n", why).c_str(),
        stderr));
}

std::optional<std::string> TraceFileProblem(const std::filesystem::path& trace,
                                            const std::span<const std::filesystem::path> inputs)
{
    std::error_code error;
    for (const std::filesystem::path& input : inputs) {
        if (std::filesystem::equivalent(trace, input, error)) {
            return "--loom-trace names " + input.string() + ", which the run reads: it would be emptied";
        }
    }
    std::ifstream in(trace, std::ios::binary);
    if (!in) {
        return std::nullopt; // not there (or not readable: opening it to write says so)
    }
    std::string start(5, '\0');
    in.read(start.data(), static_cast<std::streamsize>(start.size()));
    start.resize(static_cast<std::size_t>(in.gcount()));
    if (start.empty() || start == R"({"ev")") {
        return std::nullopt;
    }
    return "--loom-trace names " + trace.string() +
           ", which has text that isn't a trace: it would be emptied";
}

std::string TracePadName(const model::Board& model, const model::PadIndex pad)
{
    const model::Design& design = model.GetDesignConst();
    return design.partNames[model.GetPart(pad).value] + "." + design.padNumbers[pad.value];
}

namespace {

model::Box PadBoxOf(const model::Board& model, const model::RoutingFacts& facts, const model::PadIndex pad)
{
    return model::BoxAt(facts.padLibCopper[pad.value], model.GetPose(model.GetPart(pad)));
}

// How far apart two boxes are along one axis (0 if they overlap there).
std::int64_t AxisGapNm(const core::Nm aMin, const core::Nm aMax, const core::Nm bMin, const core::Nm bMax)
{
    return std::max({(bMin - aMax).GetValue(), (aMin - bMax).GetValue(), std::int64_t{0}});
}

} // namespace

std::vector<NearPad> PadsNear(const model::Board& model, const model::RoutingFacts& facts,
                              const model::PadIndex pad, const std::int64_t reachNm)
{
    const model::Box box = PadBoxOf(model, facts, pad);
    const std::optional<model::NetIndex> net = model.GetNet(pad);
    std::vector<NearPad> near;
    for (std::uint32_t k = 0; k < model.PadCount(); ++k) {
        const model::PadIndex other{k};
        const std::optional<model::NetIndex> otherNet = model.GetNet(other);
        const bool isSameNet = net && otherNet && net->value == otherNet->value;
        if (k == pad.value || isSameNet ||
            (facts.padCopperLayers[k] & facts.padCopperLayers[pad.value]) == 0) {
            continue;
        }
        const model::Box at = PadBoxOf(model, facts, other);
        const auto dx = static_cast<double>(AxisGapNm(box.min.x, box.max.x, at.min.x, at.max.x));
        const auto dy = static_cast<double>(AxisGapNm(box.min.y, box.max.y, at.min.y, at.max.y));
        // Not hypot: libraries round it differently (PathSearch.hpp).
        const auto gapNm = static_cast<std::int64_t>(std::llround(std::sqrt((dx * dx) + (dy * dy))));
        if (gapNm <= reachNm) {
            near.push_back({other, gapNm});
        }
    }
    std::ranges::sort(near, [](const NearPad& a, const NearPad& b) {
        return a.gapNm != b.gapNm ? a.gapNm < b.gapNm : a.pad.value < b.pad.value;
    });
    return near;
}

std::vector<std::uint32_t> TraceViaIds(const solvers::RouteCopper& store,
                                       const std::span<const solvers::PieceId> pieces)
{
    std::vector<std::uint32_t> vias;
    for (const solvers::PieceId piece : pieces) {
        if (store.GetPiece(piece).kind == solvers::CopperKind::k_Via) {
            vias.push_back(piece.value);
        }
    }
    return vias;
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): the copper that went out, then what came in
SwappedVias TraceSwappedVias(const solvers::RouteCopper& store,
                             const std::span<const solvers::PieceId> wentOut,
                             const std::span<const solvers::PieceId> cameIn)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    std::vector<std::uint32_t> old = TraceViaIds(store, wentOut);
    SwappedVias swapped;
    for (const std::uint32_t now : TraceViaIds(store, cameIn)) {
        const solvers::SearchCopper& via = store.GetPiece(solvers::PieceId{now});
        const auto same = std::ranges::find_if(old, [&](const std::uint32_t was) {
            const solvers::SearchCopper& before = store.GetPiece(solvers::PieceId{was});
            return before.net == via.net && before.a == via.a;
        });
        if (same == old.end()) {
            swapped.fresh.push_back(now);
        } else {
            swapped.same.push_back(*same);
            swapped.same.push_back(now);
            old.erase(same); // each old via stands for one new one at most
        }
    }
    return swapped;
}

std::vector<TraceLine> TraceFinalVias(const solvers::RouteCopper& store,
                                      const std::span<const std::string> netNames)
{
    std::vector<TraceLine> lines;
    const std::span<const solvers::SearchCopper> live = store.GetLive();
    const std::span<const solvers::PieceId> ids = store.GetLiveIds();
    for (std::size_t i = 0; i < live.size(); ++i) {
        if (live[i].kind != solvers::CopperKind::k_Via || (live[i].isLocked && !live[i].isPourJoin)) {
            continue;
        }
        const std::uint32_t connection = store.GetConnection(ids[i]);
        TraceLine& line = lines.emplace_back("final_via");
        line.AddInt("id", ids[i].value)
            .AddText("net", netNames[live[i].net.value_or(model::NetIndex{}).value])
            .AddInt("x_nm", live[i].a.x.GetValue())
            .AddInt("y_nm", live[i].a.y.GetValue())
            .AddInt("made_for", connection == solvers::k_noConnection ? -1 : std::int64_t{connection});
        if (live[i].isPourJoin) {
            line.AddFlag("pour", true); // L1-V2: a power or ground join's via, laid before the first pass
        }
    }
    return lines;
}

TraceLine& AddFinal(TraceLine& line, const solvers::RouteCopper& store, const model::RoutingFacts& facts,
                    const solvers::Connection& pads, const bool isTried, const std::int64_t plannedVias)
{
    const std::optional<solvers::CopperChain> chain = store.FindChain(pads.from, pads.to);
    std::string_view state = "joined";
    if (!chain) {
        state = isTried ? "left" : "not_tried";
    }
    std::vector<std::uint32_t> vias;
    std::vector<std::string> cameOn;
    const solvers::SearchCopper* before = nullptr; // the chain's piece before this one
    for (const solvers::PieceId id : chain ? std::span(chain->pieces) : std::span<const solvers::PieceId>()) {
        const solvers::SearchCopper& piece = store.GetPiece(id);
        if (piece.kind == solvers::CopperKind::k_Via && (!piece.isLocked || piece.isPourJoin)) {
            vias.push_back(id.value);
            const bool isAfterTrack = before != nullptr && before->kind == solvers::CopperKind::k_Track;
            cameOn.push_back(isAfterTrack ? facts.copperLayers[before->layer].name : std::string());
        }
        before = &piece;
    }
    line.AddText("state", state)
        .AddInts("chain_vias", vias)
        .AddTexts("chain_came_on", cameOn)
        .AddInt("planned_vias", plannedVias);
    return line;
}

} // namespace perfboard::kernel
