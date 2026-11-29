// BenchReports: perfboard-bench's JSON for the modes that run alone (--render, --model, --search, --soak);
// the timing runs' report is BenchMain.cpp's.
//
// Program code of perfboard-bench.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "BenchOptions.hpp"
#include "EditBench.hpp"
#include "GlobalRouteBench.hpp"
#include "ModelBench.hpp"
#include "RenderBench.hpp"
#include "SearchBench.hpp"

#include <nlohmann/json.hpp>

namespace perfboard::bench {

[[nodiscard]] nlohmann::json ToRenderReport(const BenchOptions& options, const RenderBenchResult& render);
[[nodiscard]] nlohmann::json ToModelReport(const BenchOptions& options, const ModelBenchResult& model);
[[nodiscard]] nlohmann::json ToGlobalRouteReport(const BenchOptions& options,
                                                 const GlobalRouteBenchResult& route);
[[nodiscard]] nlohmann::json ToSearchReport(const BenchOptions& options, const SearchBenchResult& search);
[[nodiscard]] nlohmann::json ToSoakReport(const BenchOptions& options, const SoakResult& soak);

} // namespace perfboard::bench
