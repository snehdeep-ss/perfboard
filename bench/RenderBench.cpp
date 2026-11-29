// License: GPL-3.0-or-later (links KiCad).

#include "RenderBench.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/Hash.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardRenderer.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::bench {

namespace {

using kicad::ImageFormat;
using kicad::RenderBox;
using kicad::RenderSpec;

constexpr int k_fCu = 0; // KiCad's layer number of F.Cu

struct Picture
{
    std::string name;
    RenderSpec spec;
    kernel::PictureMarks marks;
};

// A spec with the fields given and the others at their defaults.
RenderSpec Spec(const ImageFormat format, std::vector<int> layers = {},
                std::optional<RenderBox> region = std::nullopt, const bool isKicadPage = false)
{
    RenderSpec spec;
    spec.format = format;
    spec.layers = std::move(layers);
    spec.region = region;
    spec.isKicadPage = isKicadPage;
    return spec;
}

// A 10 mm square around the middle of the board's own default picture.
RenderBox CentreSquare(const RenderBox& board)
{
    constexpr std::int64_t k_half = 5'000'000;
    const std::int64_t x = (board.minXNm + board.maxXNm) / 2;
    const std::int64_t y = (board.minYNm + board.maxYNm) / 2;
    return {x - k_half, y - k_half, x + k_half, y + k_half};
}

// The two nets without a zone with the most pads (ties by name): what the marked pictures highlight (a
// plane's pour would cover the board).
std::vector<std::string> BiggestNets(const model::Board& board)
{
    const model::Design& design = board.GetDesignConst();
    const std::vector<std::string>& names = design.netNames;
    std::vector<std::uint32_t> nets;
    for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
        if (!names[net].empty() && design.netHasZone[net] == 0) {
            nets.push_back(net);
        }
    }
    const auto pads = [&board](const std::uint32_t net) { return board.GetNetPads({net}).size(); };
    std::ranges::sort(nets, [&](const std::uint32_t a, const std::uint32_t b) {
        return pads(a) != pads(b) ? pads(a) > pads(b) : names[a] < names[b];
    });
    std::vector<std::string> biggest;
    for (std::size_t i = 0; i < std::min<std::size_t>(2, nets.size()); ++i) {
        biggest.push_back(names[nets[i]]);
    }
    return biggest;
}

// Every mark (D1-T15): the two biggest nets highlighted, DRC errors, decoupling pairs and fixed parts.
kernel::PictureMarks EveryMark(const model::Board& board)
{
    return {BiggestNets(board), /* annotateFindings */ true, /* markDecoupling */ true,
            /* markFixedParts */ true};
}

std::vector<Picture> Pictures(const RenderBox& board, const model::Board& model)
{
    const RenderBox square = CentreSquare(board);
    return {
        {"board.png", Spec(ImageFormat::k_Png), {}},
        {"board.svg", Spec(ImageFormat::k_Svg), {}},
        {"layer-fcu.png", Spec(ImageFormat::k_Png, {k_fCu}), {}},
        {"layer-fcu.svg", Spec(ImageFormat::k_Svg, {k_fCu}), {}},
        {"region.png", Spec(ImageFormat::k_Png, {}, square), {}},
        {"region.svg", Spec(ImageFormat::k_Svg, {}, square), {}},
        {"kicad-page.png", Spec(ImageFormat::k_Png, {}, std::nullopt, /* isKicadPage */ true), {}},
        {"marked.png", Spec(ImageFormat::k_Png), EveryMark(model)},
        {"marked.svg", Spec(ImageFormat::k_Svg), EveryMark(model)},
    };
}

kernel::SessionOptions RenderSessionOptions()
{
    return {.engineCommit = "bench", .kicadCommit = "bench", .shouldFingerprintEntries = false};
}

// Every file in the board's folder with its size and time: a render must change none of them.
std::map<std::string, std::string> ListFolder(const std::filesystem::path& folder)
{
    std::map<std::string, std::string> files;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::recursive_directory_iterator(folder)) {
        const std::string size = entry.is_regular_file() ? std::to_string(entry.file_size()) : "dir";
        files[entry.path().string()] =
            size + " " + std::to_string(entry.last_write_time().time_since_epoch().count());
    }
    return files;
}

bool IsEmptyOrMissing(const std::filesystem::path& folder)
{
    return !std::filesystem::exists(folder) || std::filesystem::is_empty(folder);
}

void WriteFile(const std::filesystem::path& path, const std::string& bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << bytes;
    if (!out) {
        throw core::EngineException(core::ErrorCode::k_IoError, "can't write " + path.string());
    }
}

} // namespace

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the board, then the folder, as on the command line
RenderBenchResult RunRenderBench(const std::filesystem::path& boardPath,
                                 const std::filesystem::path& outFolder)
{
    std::filesystem::create_directories(outFolder);
    const std::map<std::string, std::string> folderBefore = ListFolder(boardPath.parent_path());
    kernel::Session session(boardPath, RenderSessionOptions());
    const kicad::BoardFingerprint before = session.ComputeFingerprint();
    const RenderBox board = session.Render(Spec(ImageFormat::k_Svg)).image.region;

    RenderBenchResult result;
    for (const Picture& picture : Pictures(board, session.GetModelConst())) {
        RenderBenchImage image{picture.name};
        std::vector<double> times;
        std::string first;
        image.isRepeatable = true;
        for (int repeat = 0; repeat < k_renderRepeats; ++repeat) {
            const kernel::Picture rendered = session.Render(picture.spec, picture.marks);
            times.push_back(rendered.image.durationMs);
            if (repeat == 0) {
                first = rendered.image.bytes;
                image.widthPx = rendered.image.widthPx;
                image.heightPx = rendered.image.heightPx;
                image.dpi = rendered.image.dpi;
                image.findingsMarked = rendered.counts.findingsMarked;
                image.decouplingPairs =
                    rendered.counts.pairsGreen + rendered.counts.pairsAmber + rendered.counts.pairsRed;
                image.fixedParts = rendered.counts.fixedParts;
            } else if (rendered.image.bytes != first) {
                image.isRepeatable = false;
            }
        }
        std::sort(times.begin(), times.end());
        image.medianMs = times[times.size() / 2];
        image.bytes = static_cast<std::int64_t>(first.size());
        image.bytesDigest = core::Fnv1a64(first);
        WriteFile(outFolder / picture.name, first);
        result.images.push_back(image);
    }
    result.isFingerprintUnchanged = session.ComputeFingerprint() == before;
    result.isScratchEmpty = IsEmptyOrMissing(kicad::BoardRenderer::ScratchRoot());
    result.isBoardFolderUnchanged = ListFolder(boardPath.parent_path()) == folderBefore;
    return result;
}

} // namespace perfboard::bench
