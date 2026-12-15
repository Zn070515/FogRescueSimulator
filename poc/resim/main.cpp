// Deterministic offline re-simulation / algorithm branch tool.
// Reconstructs a saved experiment from its Manifest and recorded frame pixels,
// re-executes it with the demo algorithm, a C ABI plugin or a model backend,
// and reports normalized deterministic event comparison against the original.
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

#include "fogrescue/algorithms/demo_vision.hpp"
#include "fogrescue/algorithms/onnx_model_algorithm.hpp"
#include "fogrescue/algorithms/tflite_model_algorithm.hpp"
#include "fogrescue/core/dynamic_algorithm.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "fogrescue/core/resimulation.hpp"
#include "fogrescue/core/sha256.hpp"

namespace {

using Json = nlohmann::json;
using fogrescue::core::IAlgorithm;
using fogrescue::core::ResimulationAlgorithmIdentity;
using fogrescue::core::ResimulationError;
using fogrescue::core::ResimulationMode;
using fogrescue::core::ResimulationOptions;
using fogrescue::core::ResimulationPlan;
using fogrescue::core::ResimulationResult;

struct Args
{
    std::filesystem::path experiment_path;
    std::uint64_t generation = 0;
    ResimulationMode mode = ResimulationMode::kFixedInput;
    std::string algorithm = "demo";
    std::filesystem::path plugin_path;
    std::string model_backend;
    std::filesystem::path model_profile_path;
    std::filesystem::path model_path;
    std::filesystem::path runtime_library_path;
    std::filesystem::path out_path;
    std::filesystem::path report_path;
    bool require_match = false;
};

auto parse_u64(std::string const& text, char const* what) -> std::uint64_t
{
    std::size_t consumed = 0;
    unsigned long long value = 0;
    try {
        value = std::stoull(text, &consumed, 10);
    } catch (std::exception const&) {
        throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
    }
    if (consumed != text.size()) {
        throw std::invalid_argument(std::string("invalid ") + what + ": " + text);
    }
    return static_cast<std::uint64_t>(value);
}

auto parse_args(int argc, char** argv) -> Args
{
    Args args;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value_of = [&](char const* prefix) -> std::string {
            const std::size_t length = std::string(prefix).size();
            return arg.substr(length);
        };
        if (arg == "--require-match") {
            args.require_match = true;
        } else if (arg.rfind("--generation=", 0) == 0) {
            args.generation = parse_u64(value_of("--generation="), "generation");
        } else if (arg.rfind("--mode=", 0) == 0) {
            const std::string mode = value_of("--mode=");
            if (mode == "fixed") {
                args.mode = ResimulationMode::kFixedInput;
            } else if (mode == "closed-loop") {
                args.mode = ResimulationMode::kClosedLoop;
            } else {
                throw std::invalid_argument("--mode must be fixed or closed-loop");
            }
        } else if (arg.rfind("--algorithm=", 0) == 0) {
            args.algorithm = value_of("--algorithm=");
            if (args.algorithm != "demo" && args.algorithm != "plugin" &&
                args.algorithm != "model") {
                throw std::invalid_argument("--algorithm must be demo, plugin or model");
            }
        } else if (arg.rfind("--plugin=", 0) == 0) {
            args.plugin_path = value_of("--plugin=");
        } else if (arg.rfind("--model-backend=", 0) == 0) {
            args.model_backend = value_of("--model-backend=");
        } else if (arg.rfind("--model-profile=", 0) == 0) {
            args.model_profile_path = value_of("--model-profile=");
        } else if (arg.rfind("--model-path=", 0) == 0) {
            args.model_path = value_of("--model-path=");
        } else if (arg.rfind("--runtime-library=", 0) == 0) {
            args.runtime_library_path = value_of("--runtime-library=");
        } else if (arg.rfind("--out=", 0) == 0) {
            args.out_path = value_of("--out=");
        } else if (arg.rfind("--report=", 0) == 0) {
            args.report_path = value_of("--report=");
        } else if (!arg.empty() && arg[0] == '-') {
            throw std::invalid_argument("unknown option: " + arg);
        } else if (args.experiment_path.empty()) {
            args.experiment_path = arg;
        } else {
            throw std::invalid_argument("unexpected positional argument: " + arg);
        }
    }
    if (args.experiment_path.empty()) {
        throw std::invalid_argument(
            "usage: fogrescue_resim <experiment.json> [--generation=N] "
            "[--mode=fixed|closed-loop] "
            "[--algorithm=demo|plugin|model] [--plugin=<lib>] "
            "[--model-backend=onnx|tflite --model-profile=<json> --model-path=<model> "
            "--runtime-library=<lib>] [--out=<resim_experiment.json>] "
            "[--report=<comparison.json>] [--require-match]");
    }
    return args;
}

auto json_number_or(Json const& object, char const* key, double fallback) -> double
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) {
        return fallback;
    }
    const double value = it->get<double>();
    return std::isfinite(value) ? value : fallback;
}

auto json_bool_or(Json const& object, char const* key, bool fallback) -> bool
{
    if (!object.is_object()) {
        return fallback;
    }
    const auto it = object.find(key);
    if (it == object.end() || !it->is_boolean()) {
        return fallback;
    }
    return it->get<bool>();
}

auto build_demo_config(ResimulationPlan const& plan) -> fogrescue::algorithms::DemoVisionConfig
{
    fogrescue::algorithms::DemoVisionConfig config;
    Json metadata =
        Json::parse(plan.workbench_config.metadata.algorithm_config_json, nullptr, false);
    if (metadata.is_discarded() || !metadata.is_object() || !metadata.contains("demo_vision") ||
        !metadata.at("demo_vision").is_object()) {
        return config;
    }
    const Json& demo = metadata.at("demo_vision");
    config.cruise_speed_mps = json_number_or(demo, "cruise_speed_mps", config.cruise_speed_mps);
    config.slowed_speed_mps = json_number_or(demo, "slowed_speed_mps", config.slowed_speed_mps);
    config.steering_gain_rad = json_number_or(demo, "steering_gain_rad", config.steering_gain_rad);
    config.red_area_threshold =
        json_number_or(demo, "red_area_threshold", config.red_area_threshold);
    config.min_road_brightness =
        json_number_or(demo, "min_road_brightness", config.min_road_brightness);
    config.stop_when_road_lost =
        json_bool_or(demo, "stop_when_road_lost", config.stop_when_road_lost);
    return config;
}

auto append_asset(ResimulationAlgorithmIdentity& identity, std::string const& role,
                  std::filesystem::path const& path) -> void
{
    if (path.empty() || !std::filesystem::is_regular_file(path)) {
        return;
    }
    std::error_code size_error;
    const std::uint64_t size = std::filesystem::file_size(path, size_error);
    const auto sha = fogrescue::core::sha256_file_hex(path);
    if (size_error || !sha.has_value()) {
        throw std::runtime_error("failed to fingerprint resimulation asset: " + path.string());
    }
    fogrescue::core::WorkbenchAssetFingerprint asset;
    asset.role = role;
    asset.file = path.filename().string();
    asset.size_bytes = size;
    asset.sha256 = *sha;
    identity.assets.push_back(std::move(asset));
}

struct BuiltAlgorithm
{
    std::unique_ptr<IAlgorithm> algorithm;
    ResimulationAlgorithmIdentity identity;
};

auto build_algorithm(Args const& args, ResimulationPlan const& plan) -> BuiltAlgorithm
{
    BuiltAlgorithm built;
    built.identity.algorithm_version = "resim-cli";
    if (args.algorithm == "demo") {
        built.algorithm =
            std::make_unique<fogrescue::algorithms::DemoVisionAlgorithm>(build_demo_config(plan));
        built.identity.algorithm_id = "DemoVisionAlgorithm";
        built.identity.model_id = "none";
        built.identity.algorithm_config_json = plan.workbench_config.metadata.algorithm_config_json;
        return built;
    }
    if (args.algorithm == "plugin") {
        if (args.plugin_path.empty()) {
            throw std::invalid_argument("--algorithm=plugin requires --plugin=<shared-library>");
        }
        built.algorithm = std::make_unique<fogrescue::core::DynamicAlgorithm>(args.plugin_path);
        built.identity.algorithm_id = "plugin:" + args.plugin_path.filename().string();
        built.identity.model_id = "none";
        built.identity.algorithm_config_json = "{}";
        append_asset(built.identity, "algorithm_plugin", args.plugin_path);
        return built;
    }
    if (args.model_backend.empty() || args.model_profile_path.empty() || args.model_path.empty() ||
        args.runtime_library_path.empty()) {
        throw std::invalid_argument(
            "--algorithm=model requires --model-backend, --model-profile, --model-path and "
            "--runtime-library");
    }
    const fogrescue::core::ModelProfile profile =
        fogrescue::core::load_model_profile_from_file(args.model_profile_path.string());
    if (args.model_backend == "onnx") {
        if (profile.task != fogrescue::core::ModelTask::kClassification) {
            throw std::invalid_argument("ONNX model backend supports classification only");
        }
        built.algorithm = std::make_unique<fogrescue::algorithms::OnnxModelAlgorithm>(
            profile, args.runtime_library_path, args.model_path);
    } else if (args.model_backend == "tflite") {
        built.algorithm = std::make_unique<fogrescue::algorithms::TfliteModelAlgorithm>(
            profile, args.runtime_library_path, args.model_path);
    } else {
        throw std::invalid_argument("--model-backend must be onnx or tflite");
    }
    built.identity.algorithm_id = "model:" + profile.id;
    built.identity.model_id = profile.id;
    built.identity.algorithm_config_json = "{}";
    append_asset(built.identity, "model_profile", args.model_profile_path);
    append_asset(built.identity, "model", args.model_path);
    append_asset(built.identity, "model_runtime", args.runtime_library_path);
    return built;
}

void write_text_file(std::filesystem::path const& path, std::string const& text)
{
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("failed to open output file: " + path.string());
    }
    out << text;
    if (!out) {
        throw std::runtime_error("failed to write output file: " + path.string());
    }
}

}  // namespace

int main(int argc, char** argv)
{
    Args args;
    try {
        args = parse_args(argc, argv);
    } catch (std::exception const& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
    try {
        ResimulationOptions options;
        options.experiment_path = args.experiment_path;
        options.generation = args.generation;
        options.mode = args.mode;
        const ResimulationPlan plan = fogrescue::core::load_resimulation_plan(options);
        BuiltAlgorithm built = build_algorithm(args, plan);
        const std::string label = built.identity.algorithm_id;
        if (args.mode == ResimulationMode::kClosedLoop) {
            throw std::invalid_argument(
                "closed-loop mode requires a visual observation generator; core-only "
                "fogrescue_resim provides fixed-input replay only");
        }
        const ResimulationResult result =
            fogrescue::core::run_resimulation(plan, *built.algorithm, built.identity);
        if (!result.ok) {
            std::cerr << "resimulation failed: " << result.error << '\n';
            return 1;
        }
        if (!args.out_path.empty()) {
            write_text_file(args.out_path, result.generated_experiment_json);
        }
        if (!args.report_path.empty()) {
            write_text_file(args.report_path, result.comparison_json + "\n");
        }
        std::cout << "resim status=ok algorithm=" << label
                  << " generation=" << result.original_generation
                  << " frames_submitted=" << result.frames_submitted
                  << " frames_skipped_pending=" << result.frames_skipped_pending
                  << " matches_original=" << (result.matches_original ? "true" : "false")
                  << " matched_events=" << result.matched_events
                  << " mismatched_events=" << result.mismatched_events << '\n';
        for (auto const& warning : result.warnings) {
            std::cout << "warning: " << warning << '\n';
        }
        if (args.out_path.empty() && args.report_path.empty()) {
            std::cout << result.comparison_json << '\n';
        }
        if (args.require_match && !result.matches_original) {
            return 3;
        }
        return 0;
    } catch (ResimulationError const& error) {
        std::cerr << "resimulation error: " << error.what() << '\n';
        return 1;
    } catch (std::exception const& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
