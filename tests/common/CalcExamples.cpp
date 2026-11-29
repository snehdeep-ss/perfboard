#include "CalcExamples.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <google/protobuf/util/json_util.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::test_support {

namespace {

std::string ReadFile(const std::filesystem::path& path)
{
    const std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("can't read " + path.string());
    }
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// A number at `at` in `reply`: a JSON number, or an int64 that protobuf's JSON writes as text.
std::optional<double> NumberAt(const nlohmann::json& reply, const std::string& at)
{
    const nlohmann::json::json_pointer pointer(at);
    if (!reply.contains(pointer)) {
        return std::nullopt;
    }
    const nlohmann::json& value = reply.at(pointer);
    if (value.is_number()) {
        return value.get<double>();
    }
    if (value.is_string()) {
        return std::stod(value.get<std::string>());
    }
    return std::nullopt;
}

} // namespace

std::vector<CalcExample> LoadCalcExamples()
{
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(PERFBOARD_CALC_EXAMPLES_DIR)) {
        if (entry.path().extension() == ".json") {
            files.push_back(entry.path());
        }
    }
    std::ranges::sort(files);
    std::vector<CalcExample> examples;
    for (const std::filesystem::path& file : files) {
        const nlohmann::json body = nlohmann::json::parse(ReadFile(file));
        for (const nlohmann::json& item : body.at("examples")) {
            CalcExample example;
            example.file = file.filename().string();
            example.example = item.at("example").get<std::string>();
            const std::string request = item.at("request").dump();
            if (!google::protobuf::util::JsonStringToMessage(request, &example.request).ok()) {
                throw std::runtime_error(
                    std::format("{}: not a CalculateRequest: {}", example.file, example.example));
            }
            for (const nlohmann::json& printed : item.at("printed")) {
                example.printed.push_back(CalcExample::Printed{printed.at("at").get<std::string>(),
                                                               printed.at("value").get<double>(),
                                                               printed.at("within").get<double>()});
            }
            examples.push_back(std::move(example));
        }
    }
    return examples;
}

CalcExample CalcExampleStarting(const std::string& start)
{
    for (CalcExample& example : LoadCalcExamples()) {
        if (example.example.starts_with(start)) {
            return std::move(example);
        }
    }
    throw std::runtime_error("no worked example starts with " + start);
}

std::vector<std::string> Mismatches(const CalcExample& example, const engine::v2::CalculateResponse& reply)
{
    google::protobuf::util::JsonPrintOptions options;
    options.preserve_proto_field_names = true;
    options.always_print_primitive_fields = true; // a printed 0 must be found too
    std::string text;
    std::vector<std::string> mismatches;
    if (!google::protobuf::util::MessageToJsonString(reply, &text, options).ok()) {
        return {"the reply can't be written as JSON"};
    }
    const nlohmann::json json = nlohmann::json::parse(text);
    for (const CalcExample::Printed& printed : example.printed) {
        const std::optional<double> got = NumberAt(json, printed.at);
        if (!got.has_value()) {
            mismatches.push_back(std::format("{}: no number in the reply", printed.at));
        } else if (!(std::abs(*got - printed.value) <= printed.within)) {
            mismatches.push_back(std::format("{}: {} where the source prints {} (within {})", printed.at,
                                             *got, printed.value, printed.within));
        }
    }
    return mismatches;
}

} // namespace perfboard::test_support
