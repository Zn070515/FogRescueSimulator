#include "model_workspace.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/core/image_preprocess.hpp"
#include "fogrescue/core/model_profile.hpp"
#include "latest_wins_task_runner.hpp"

namespace fogrescue::workbench_ui {
namespace {

using Json = nlohmann::json;

auto shape_to_string(std::vector<std::int64_t> const& shape) -> std::string
{
    std::string text = "[";
    for (std::size_t i = 0; i < shape.size(); ++i) {
        if (i != 0U) {
            text += ", ";
        }
        text += std::to_string(shape[i]);
    }
    text += "]";
    return text;
}

auto dtype_name(fogrescue::core::TensorDataType dtype) -> char const*
{
    switch (dtype) {
        case fogrescue::core::TensorDataType::kFloat32:
            return "float32";
        case fogrescue::core::TensorDataType::kInt32:
            return "int32";
        case fogrescue::core::TensorDataType::kUInt8:
            return "uint8";
        case fogrescue::core::TensorDataType::kInt64:
            return "int64";
        case fogrescue::core::TensorDataType::kInt8:
            return "int8";
        case fogrescue::core::TensorDataType::kFloat16:
            return "float16";
        case fogrescue::core::TensorDataType::kBool:
            return "bool";
        case fogrescue::core::TensorDataType::kString:
            return "string";
        case fogrescue::core::TensorDataType::kInt16:
            return "int16";
        default:
            return "other";
    }
}

auto quantization_name(fogrescue::core::TensorQuantizationKind kind) -> char const*
{
    switch (kind) {
        case fogrescue::core::TensorQuantizationKind::kNone:
            return "none";
        case fogrescue::core::TensorQuantizationKind::kPerTensor:
            return "per_tensor";
        case fogrescue::core::TensorQuantizationKind::kPerChannel:
            return "per_channel";
        case fogrescue::core::TensorQuantizationKind::kBlockWise:
            return "block_wise";
        case fogrescue::core::TensorQuantizationKind::kUnsupported:
            return "unsupported";
    }
    return "unknown";
}

auto layout_name(fogrescue::core::TensorLayout layout) -> char const*
{
    return layout == fogrescue::core::TensorLayout::kNchw ? "nchw" : "nhwc";
}

auto color_order_name(fogrescue::core::ColorOrder order) -> char const*
{
    return order == fogrescue::core::ColorOrder::kRgb ? "rgb" : "bgr";
}

auto resize_name(fogrescue::core::ResizeMode mode) -> char const*
{
    return mode == fogrescue::core::ResizeMode::kNearest ? "nearest" : "bilinear";
}

auto task_name(fogrescue::core::ModelTask task) -> char const*
{
    return task == fogrescue::core::ModelTask::kClassification ? "classification" : "detection";
}

auto clamp_channel(double value) noexcept -> std::uint8_t
{
    if (!std::isfinite(value) || value <= 0.0) {
        return 0U;
    }
    if (value >= 255.0) {
        return 255U;
    }
    return static_cast<std::uint8_t>(std::lround(value));
}

auto elapsed_ms(std::chrono::steady_clock::time_point start,
                std::chrono::steady_clock::time_point end) noexcept -> double
{
    return std::chrono::duration<double, std::milli>(end - start).count();
}

}  // namespace

struct ModelWorkspace::RunResult
{
    bool ok = false;
    std::string error;
    double wall_ms = 0.0;
    std::uint64_t frame_id = 0;
    std::uint64_t generation = 0;
    std::vector<std::string> texts;
    std::vector<fogrescue::core::DebugDetection> detections;
    bool has_probabilities = false;
    std::vector<std::pair<std::string, double>> probabilities;
    ModelPreviewImage preview;
    std::string preview_note;
};

struct ModelWorkspace::AsyncState
{
    explicit AsyncState(ModelWorkspace* owner)
        : runner([owner](fogrescue::core::Frame const& frame) { return owner->compute_run(frame); })
    {
    }

    LatestWinsTaskRunner<ModelWorkspace::RunResult> runner;
};

auto model_backend_name(ModelBackend backend) noexcept -> char const*
{
    switch (backend) {
        case ModelBackend::kNone:
            return "none";
        case ModelBackend::kOnnx:
            return "onnx";
        case ModelBackend::kTflite:
            return "tflite";
    }
    return "unknown";
}

ModelWorkspace::ModelWorkspace(ModelWorkspaceConfig config) : config_(std::move(config))
{
    async_ = std::make_unique<AsyncState>(this);
    if (config_.supplied_any_option) {
        reload();
    }
}

ModelWorkspace::~ModelWorkspace()
{
    async_.reset();
    clear_backend();
}

auto ModelWorkspace::config() const noexcept -> ModelWorkspaceConfig const&
{
    return config_;
}

auto ModelWorkspace::state() const noexcept -> ModelWorkspaceState const&
{
    return state_;
}

void ModelWorkspace::clear_backend()
{
    if (onnx_) {
        onnx_->on_shutdown();
        onnx_.reset();
    }
    if (tflite_) {
        tflite_->on_shutdown();
        tflite_.reset();
    }
}

void ModelWorkspace::clear_results()
{
    state_.has_result = false;
    state_.result_frame_id = 0;
    state_.result_generation = 0;
    state_.wall_ms = 0.0;
    state_.texts.clear();
    state_.detections.clear();
    state_.has_probabilities = false;
    state_.probabilities.clear();
    state_.preview = ModelPreviewImage{};
    state_.preview_note.clear();
    state_.run_error.clear();
}

void ModelWorkspace::sync_async_busy()
{
    if (!async_) {
        state_.async_busy = false;
        return;
    }
    const auto status = async_->runner.status();
    state_.async_busy = status.pending || status.in_flight;
}

void ModelWorkspace::reload()
{
    if (async_) {
        async_->runner.cancel_and_wait();
        async_->runner.discard_completed();
    }
    state_.async_busy = false;
    state_.replaced_count = 0;
    clear_backend();
    clear_results();
    ++state_.reload_count;
    state_.error_message.clear();
    state_.has_profile = false;
    state_.profile = fogrescue::core::ModelProfile{};
    state_.tensor_info_lines.clear();
    state_.runtime_version.clear();
    state_.profile_file = config_.profile_path.filename().string();
    state_.model_file = config_.model_path.filename().string();
    state_.runtime_file = config_.runtime_library_path.filename().string();
    state_.backend_name = config_.backend == ModelBackend::kNone && !config_.backend_text.empty()
                              ? config_.backend_text
                              : model_backend_name(config_.backend);
    // Attempt/success stats describe the currently loaded model backend;
    // reload_count remains a lifetime counter.
    state_.attempt_count = 0;
    state_.success_count = 0;
    state_.configured = config_.supplied_any_option;

    if (!config_.supplied_any_option) {
        state_.status = "not_configured";
        return;
    }

    auto fail = [&](std::string message) {
        state_.status = "error";
        state_.error_message = std::move(message);
        clear_backend();
    };

    if (config_.backend == ModelBackend::kNone) {
        if (!config_.backend_text.empty()) {
            fail("unsupported model backend '" + config_.backend_text +
                 "' (expected onnx or tflite)");
        } else {
            fail("model backend not specified (use --model-backend=onnx|tflite)");
        }
        return;
    }
    if (config_.profile_path.empty()) {
        fail("missing --model-profile=<json>");
        return;
    }
    if (config_.model_path.empty()) {
        fail("missing --model-path=<model>");
        return;
    }
    if (config_.runtime_library_path.empty()) {
        fail(std::string("missing runtime library for ") + model_backend_name(config_.backend) +
             " (use --ort-library/--litert-library or FOGRE_ORT_LIBRARY/FOGRE_LITERT_LIBRARY)");
        return;
    }

    try {
        state_.profile =
            fogrescue::core::load_model_profile_from_file(config_.profile_path.string());
        state_.has_profile = true;
    } catch (std::exception const& error) {
        fail(std::string("profile load error: ") + error.what());
        return;
    }

    try {
        if (config_.backend == ModelBackend::kOnnx) {
            if (state_.profile.task != fogrescue::core::ModelTask::kClassification) {
                fail("ONNX backend supports classification only; profile task '" +
                     std::string(task_name(state_.profile.task)) + "' is unsupported");
                return;
            }
            auto algorithm = std::make_unique<fogrescue::algorithms::OnnxModelAlgorithm>(
                state_.profile, config_.runtime_library_path, config_.model_path);
            if (algorithm->on_init() != fogrescue::core::AlgorithmStatus::kOk) {
                algorithm->on_shutdown();
                fail("ONNX algorithm initialization failed");
                return;
            }
            state_.runtime_version = algorithm->runtime_version();
            state_.tensor_info_lines.push_back("input: " + state_.profile.input_name + " " +
                                               shape_to_string(state_.profile.input_shape) +
                                               " float32");
            state_.tensor_info_lines.push_back("output: " + state_.profile.output_name + " [1, " +
                                               std::to_string(state_.profile.labels.size()) +
                                               "] float32");
            onnx_ = std::move(algorithm);
        } else {
            auto algorithm = std::make_unique<fogrescue::algorithms::TfliteModelAlgorithm>(
                state_.profile, config_.runtime_library_path, config_.model_path);
            if (algorithm->on_init() != fogrescue::core::AlgorithmStatus::kOk) {
                algorithm->on_shutdown();
                fail("TFLite algorithm initialization failed");
                return;
            }
            state_.runtime_version = "LiteRT (dynamic)";
            auto const& model = algorithm->model();
            for (std::size_t i = 0; i < model.input_count(); ++i) {
                auto const& info = model.input_info(i);
                state_.tensor_info_lines.push_back(
                    "in[" + std::to_string(i) + "]: " + info.name + " " +
                    shape_to_string(info.shape) + " " + dtype_name(info.dtype) +
                    " quant=" + quantization_name(info.quantization.kind));
            }
            for (std::size_t i = 0; i < model.output_count(); ++i) {
                auto const& info = model.output_info(i);
                state_.tensor_info_lines.push_back(
                    "out[" + std::to_string(i) + "]: " + info.name + " " +
                    shape_to_string(info.shape) + " " + dtype_name(info.dtype) +
                    " quant=" + quantization_name(info.quantization.kind));
            }
            tflite_ = std::move(algorithm);
        }
    } catch (std::exception const& error) {
        fail(std::string("model load error: ") + error.what());
        return;
    }
    state_.status = "ready";
}

auto ModelWorkspace::build_preview(fogrescue::core::Frame const& frame,
                                   fogrescue::core::ModelProfile const& profile,
                                   ModelPreviewImage& out) const -> std::string
{
    std::vector<float> tensor;
    try {
        tensor = fogrescue::core::preprocess_frame(frame, profile);
    } catch (std::exception const& error) {
        return std::string("preview unavailable: ") + error.what();
    }
    const int width = profile.input_width();
    const int height = profile.input_height();
    if (width <= 0 || height <= 0 || profile.input_channels() != 3) {
        return "preview unavailable: unsupported input shape";
    }
    const std::size_t plane = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (tensor.size() != plane * 3U) {
        return "preview unavailable: tensor size mismatch";
    }
    if (!(profile.normalize.scale > 0.0)) {
        return "preview unavailable: non-invertible normalization";
    }
    ModelPreviewImage preview;
    preview.width = width;
    preview.height = height;
    preview.rgb.assign(plane * 3U, 0U);
    const bool bgr = profile.color_order == fogrescue::core::ColorOrder::kBgr;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t pixel =
                static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                static_cast<std::size_t>(x);
            double model_channels[3] = {0.0, 0.0, 0.0};
            for (int channel = 0; channel < 3; ++channel) {
                const std::size_t index = profile.layout == fogrescue::core::TensorLayout::kNchw
                                              ? static_cast<std::size_t>(channel) * plane + pixel
                                              : pixel * 3U + static_cast<std::size_t>(channel);
                const double value = static_cast<double>(tensor[index]);
                const auto c = static_cast<std::size_t>(channel);
                model_channels[c] =
                    (value * profile.normalize.stddev[c] + profile.normalize.mean[c]) /
                    profile.normalize.scale;
            }
            const double r = bgr ? model_channels[2] : model_channels[0];
            const double g = model_channels[1];
            const double b = bgr ? model_channels[0] : model_channels[2];
            preview.rgb[pixel * 3U] = clamp_channel(r);
            preview.rgb[pixel * 3U + 1U] = clamp_channel(g);
            preview.rgb[pixel * 3U + 2U] = clamp_channel(b);
        }
    }
    out = std::move(preview);
    return {};
}

auto ModelWorkspace::compute_run(fogrescue::core::Frame const& frame) const -> RunResult
{
    RunResult out;
    out.frame_id = frame.frame_id();
    out.generation = frame.session_generation();
    fogrescue::core::IAlgorithm* algorithm =
        onnx_ ? static_cast<fogrescue::core::IAlgorithm*>(onnx_.get())
              : static_cast<fogrescue::core::IAlgorithm*>(tflite_.get());
    if (algorithm == nullptr) {
        out.error = "no model backend loaded";
        return out;
    }

    fogrescue::core::ObservationBundle bundle;
    bundle.session_generation = frame.session_generation();
    bundle.frame = frame;
    fogrescue::core::AlgorithmResult result;
    const auto started = std::chrono::steady_clock::now();
    try {
        result = algorithm->on_step(bundle, frame.capture_time_ns());
    } catch (std::exception const& error) {
        out.error = std::string("inference exception: ") + error.what();
        return out;
    } catch (...) {
        out.error = "inference exception: unknown";
        return out;
    }
    const auto finished = std::chrono::steady_clock::now();
    out.wall_ms = elapsed_ms(started, finished);
    if (result.status != fogrescue::core::AlgorithmStatus::kOk) {
        std::string message = "inference failed";
        if (!result.debug.texts.empty()) {
            message = result.debug.texts.back();
        }
        out.error = std::move(message);
        return out;
    }

    out.ok = true;
    out.texts = result.debug.texts;
    out.detections = result.debug.detections;

    if (onnx_) {
        const auto& details = onnx_->last_classification();
        if (details.has_value() && details->probabilities.size() == state_.profile.labels.size()) {
            out.has_probabilities = true;
            out.probabilities.reserve(state_.profile.labels.size());
            for (std::size_t i = 0; i < state_.profile.labels.size(); ++i) {
                out.probabilities.emplace_back(state_.profile.labels[i], details->probabilities[i]);
            }
            std::stable_sort(
                out.probabilities.begin(), out.probabilities.end(),
                [](auto const& left, auto const& right) { return left.second > right.second; });
        }
    }

    if (state_.has_profile) {
        try {
            out.preview_note = build_preview(frame, state_.profile, out.preview);
        } catch (std::exception const& error) {
            out.error = std::string("preview error: ") + error.what();
        } catch (...) {
            out.error = "preview error: unknown";
        }
    }
    return out;
}

void ModelWorkspace::apply_run_result(RunResult&& result)
{
    clear_results();
    state_.wall_ms = result.wall_ms;
    if (!result.ok) {
        state_.run_error = std::move(result.error);
        return;
    }
    state_.has_result = true;
    ++state_.success_count;
    state_.result_frame_id = result.frame_id;
    state_.result_generation = result.generation;
    state_.texts = std::move(result.texts);
    state_.detections = std::move(result.detections);
    state_.has_probabilities = result.has_probabilities;
    state_.probabilities = std::move(result.probabilities);
    state_.preview = std::move(result.preview);
    state_.preview_note = std::move(result.preview_note);
}

auto ModelWorkspace::run_on_frame(fogrescue::core::Frame const& frame) -> bool
{
    if (async_) {
        async_->runner.cancel_and_wait();
        async_->runner.discard_completed();
    }
    state_.async_busy = false;
    clear_results();
    if (state_.status != "ready" || (!onnx_ && !tflite_)) {
        state_.run_error = "model is not ready (status=" + state_.status + ")";
        return false;
    }
    ++state_.attempt_count;
    RunResult result = compute_run(frame);
    const bool ok = result.ok;
    apply_run_result(std::move(result));
    return ok;
}

auto ModelWorkspace::submit_frame(fogrescue::core::Frame const& frame) -> bool
{
    clear_results();
    if (state_.status != "ready" || (!onnx_ && !tflite_) || !async_) {
        state_.run_error = "model is not ready (status=" + state_.status + ")";
        return false;
    }
    async_->runner.discard_completed();
    const auto outcome = async_->runner.submit(frame);
    if (!outcome.accepted) {
        state_.run_error = "model async worker is stopped";
        return false;
    }
    ++state_.attempt_count;
    if (outcome.replaced) {
        ++state_.replaced_count;
    }
    sync_async_busy();
    return true;
}

auto ModelWorkspace::poll_async() -> bool
{
    if (!async_) {
        state_.async_busy = false;
        return false;
    }
    auto completed = async_->runner.take_completed();
    bool applied = false;
    for (auto& result : completed) {
        apply_run_result(std::move(result));
        applied = true;
    }
    sync_async_busy();
    return applied;
}

void ModelWorkspace::wait_async_idle()
{
    if (async_) {
        async_->runner.wait_idle();
    }
    sync_async_busy();
}

auto ModelWorkspace::is_result_stale(bool has_latest, std::uint64_t latest_frame_id,
                                     std::uint64_t latest_generation) const noexcept -> bool
{
    if (!state_.has_result) {
        return false;
    }
    if (!has_latest) {
        return true;
    }
    return state_.result_frame_id != latest_frame_id ||
           state_.result_generation != latest_generation;
}

auto ModelWorkspace::state_json(bool has_latest, std::uint64_t latest_frame_id,
                                std::uint64_t latest_generation) const -> std::string
{
    Json root = Json::object();
    root["configured"] = state_.configured;
    root["status"] = state_.status;
    root["error"] = state_.error_message;
    root["run_error"] = state_.run_error;
    root["backend"] = state_.backend_name;
    root["profile_file"] = state_.profile_file;
    root["model_file"] = state_.model_file;
    root["runtime_file"] = state_.runtime_file;
    root["runtime_version"] = state_.runtime_version;
    root["has_profile"] = state_.has_profile;
    root["profile_path_configured"] = !config_.profile_path.empty();
    root["model_path_configured"] = !config_.model_path.empty();
    root["runtime_path_configured"] = !config_.runtime_library_path.empty();
    if (state_.has_profile) {
        const auto& profile = state_.profile;
        Json p = Json::object();
        p["id"] = profile.id;
        p["schema_version"] = profile.schema_version;
        p["task"] = task_name(profile.task);
        p["input_name"] = profile.input_name;
        p["output_name"] = profile.output_name;
        p["input_shape"] = profile.input_shape;
        p["layout"] = layout_name(profile.layout);
        p["color_order"] = color_order_name(profile.color_order);
        p["resize"] = resize_name(profile.resize);
        p["input_width"] = profile.input_width();
        p["input_height"] = profile.input_height();
        p["labels"] = profile.labels;
        p["confidence_threshold"] = profile.confidence_threshold;
        p["letterbox_enabled"] = profile.letterbox.enabled;
        p["letterbox_pad_value"] = profile.letterbox.pad_value;
        p["normalize_scale"] = profile.normalize.scale;
        root["profile"] = std::move(p);
    } else {
        root["profile"] = nullptr;
    }
    root["tensor_info"] = state_.tensor_info_lines;
    root["reload_count"] = state_.reload_count;
    root["attempt_count"] = state_.attempt_count;
    root["success_count"] = state_.success_count;
    root["execution"] = "async_worker";
    root["async_busy"] = state_.async_busy;
    root["replaced_count"] = state_.replaced_count;
    root["has_result"] = state_.has_result;
    root["result_frame_id"] = state_.result_frame_id;
    root["result_generation"] = state_.result_generation;
    root["result_stale"] = is_result_stale(has_latest, latest_frame_id, latest_generation);
    root["latest_has_observation"] = has_latest;
    root["latest_frame_id"] = has_latest ? latest_frame_id : 0;
    root["latest_generation"] = has_latest ? latest_generation : 0;
    root["wall_ms"] = state_.wall_ms;
    root["texts"] = state_.texts;
    Json detections = Json::array();
    for (auto const& detection : state_.detections) {
        Json item = Json::object();
        item["label"] = detection.label;
        item["confidence"] = detection.confidence;
        item["x_px"] = detection.x_px;
        item["y_px"] = detection.y_px;
        item["width_px"] = detection.width_px;
        item["height_px"] = detection.height_px;
        detections.push_back(std::move(item));
    }
    root["detections"] = std::move(detections);
    root["has_probabilities"] = state_.has_probabilities;
    Json probabilities = Json::array();
    for (auto const& item : state_.probabilities) {
        Json entry = Json::object();
        entry["label"] = item.first;
        entry["probability"] = item.second;
        probabilities.push_back(std::move(entry));
    }
    root["probabilities"] = std::move(probabilities);
    Json preview = Json::object();
    preview["available"] =
        state_.preview.width > 0 && state_.preview.height > 0 && !state_.preview.rgb.empty();
    preview["width"] = state_.preview.width;
    preview["height"] = state_.preview.height;
    preview["note"] = state_.preview_note;
    root["preview"] = std::move(preview);
    return root.dump(2);
}

}  // namespace fogrescue::workbench_ui
