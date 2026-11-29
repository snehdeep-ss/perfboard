// CalcExamples (SK-T7): the calculators' worked examples as Calculate requests, each with the numbers its
// source prints (tests/integration/requests/calc/*.json), for the mapping's unit test and the end-to-end
// test. No KiCad.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"

#include <string>
#include <vector>

namespace perfboard::test_support {

struct CalcExample
{
    // A number the source prints: where it is in the reply (a JSON pointer into the reply as protobuf's JSON
    // with the proto's field names, e.g. "/crystal_load/each_capacitor_pf"), its value, and how far off the
    // reply may be (half its last printed digit).
    struct Printed
    {
        std::string at;
        double value = 0.0;
        double within = 0.0;
    };

    std::string file;    // "crystal_load.json"
    std::string example; // the source and what it prints
    engine::v2::CalculateRequest request;
    std::vector<Printed> printed;
};

// Every example, file by file in name order. Throws std::runtime_error for a file it can't read.
[[nodiscard]] std::vector<CalcExample> LoadCalcExamples();

// The example whose description starts with `start`. Throws std::runtime_error if there is none.
[[nodiscard]] CalcExample CalcExampleStarting(const std::string& start);

// Where `reply` differs from the example's printed numbers, one line each (empty: none).
[[nodiscard]] std::vector<std::string> Mismatches(const CalcExample& example,
                                                  const engine::v2::CalculateResponse& reply);

} // namespace perfboard::test_support
