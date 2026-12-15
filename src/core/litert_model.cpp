#define LITERT_STATIC 1

#include "fogrescue/core/litert_model.hpp"

#include <litert/c/litert_common.h>
#include <litert/c/litert_compiled_model.h>
#include <litert/c/litert_environment.h>
#include <litert/c/litert_layout.h>
#include <litert/c/litert_model.h>
#include <litert/c/litert_model_types.h>
#include <litert/c/litert_options.h>
#include <litert/c/litert_tensor_buffer.h>
#include <litert/c/litert_tensor_buffer_requirements.h>

#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fogrescue::core {
namespace {

class RuntimeLibrary
{
   public:
    explicit RuntimeLibrary(std::filesystem::path const& path)
    {
#if defined(_WIN32)
        handle_ = static_cast<void*>(LoadLibraryW(path.wstring().c_str()));
        if (handle_ == nullptr) {
            throw TfliteModelError("failed to load LiteRT runtime '" + path.string() + "' (error " +
                                   std::to_string(GetLastError()) + ")");
        }
#else
        handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle_ == nullptr) {
            const char* error = dlerror();
            throw TfliteModelError(std::string("failed to load LiteRT runtime '") + path.string() +
                                   "': " + (error != nullptr ? error : "unknown"));
        }
#endif
    }

    ~RuntimeLibrary()
    {
#if defined(_WIN32)
        if (handle_ != nullptr) {
            FreeLibrary(static_cast<HMODULE>(handle_));
        }
#else
        if (handle_ != nullptr) {
            dlclose(handle_);
        }
#endif
    }

    RuntimeLibrary(RuntimeLibrary const&) = delete;
    auto operator=(RuntimeLibrary const&) -> RuntimeLibrary& = delete;
    RuntimeLibrary(RuntimeLibrary&&) = delete;
    auto operator=(RuntimeLibrary&&) -> RuntimeLibrary& = delete;

    auto get_symbol(char const* name) const noexcept -> void const*
    {
        if (handle_ == nullptr) {
            return nullptr;
        }
#if defined(_WIN32)
        return reinterpret_cast<void const*>(GetProcAddress(static_cast<HMODULE>(handle_), name));
#else
        return dlsym(handle_, name);
#endif
    }

   private:
    void* handle_ = nullptr;
};

template <typename FunctionPointer>
auto symbol_as(void const* symbol) noexcept -> FunctionPointer
{
    FunctionPointer function = nullptr;
    static_assert(sizeof(function) == sizeof(symbol));
    std::memcpy(&function, &symbol, sizeof(function));
    return function;
}

template <typename FunctionPointer>
auto resolve_required(RuntimeLibrary const& library, char const* name) -> FunctionPointer
{
    void const* symbol = library.get_symbol(name);
    if (symbol == nullptr) {
        throw TfliteModelError(std::string("LiteRT runtime is missing symbol: ") + name);
    }
    return symbol_as<FunctionPointer>(symbol);
}

auto element_byte_size(TensorDataType dtype) noexcept -> std::size_t
{
    switch (dtype) {
        case TensorDataType::kBool:
        case TensorDataType::kInt8:
        case TensorDataType::kUInt8:
        case TensorDataType::kFloat8E4M3FN:
        case TensorDataType::kFloat8E5M2:
            return 1;
        case TensorDataType::kInt16:
        case TensorDataType::kUInt16:
        case TensorDataType::kFloat16:
        case TensorDataType::kBFloat16:
            return 2;
        case TensorDataType::kInt32:
        case TensorDataType::kUInt32:
        case TensorDataType::kFloat32:
            return 4;
        case TensorDataType::kInt64:
        case TensorDataType::kUInt64:
        case TensorDataType::kFloat64:
        case TensorDataType::kComplex64:
            return 8;
        case TensorDataType::kComplex128:
            return 16;
        default:
            return 0;
    }
}

auto is_known_element_type(int value) noexcept -> bool
{
    return value >= 0 && value <= 23;
}

auto make_ranked_tensor_type(LiteRtTensorInfo const& info) -> LiteRtRankedTensorType
{
    LiteRtRankedTensorType type{};
    type.element_type = static_cast<LiteRtElementType>(static_cast<int>(info.dtype));
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#endif
    // 7-bit rank bitfield: value is bounded by LITERT_TENSOR_MAX_RANK.
    type.layout.rank = static_cast<unsigned int>(info.shape.size());
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
    type.layout.has_strides = 0;
    for (std::size_t i = 0; i < info.shape.size(); ++i) {
        type.layout.dimensions[i] = static_cast<std::int32_t>(info.shape[i]);
    }
    return type;
}

}  // namespace

auto LiteRtTensorInfo::has_dynamic_dimensions() const noexcept -> bool
{
    for (std::int64_t dim : shape) {
        if (dim < 0) {
            return true;
        }
    }
    return false;
}

auto LiteRtTensorInfo::element_count() const noexcept -> std::size_t
{
    if (shape.empty()) {
        return 1;
    }
    std::size_t count = 1;
    for (std::int64_t dim : shape) {
        if (dim <= 0) {
            return 0;
        }
        const auto unsigned_dim = static_cast<std::uint64_t>(dim);
        if (unsigned_dim > std::numeric_limits<std::size_t>::max() / count) {
            return 0;
        }
        count *= static_cast<std::size_t>(unsigned_dim);
    }
    return count;
}

auto LiteRtTensorInfo::byte_size() const noexcept -> std::size_t
{
    const std::size_t bytes = element_byte_size(dtype);
    if (bytes == 0) {
        return 0;
    }
    return element_count() * bytes;
}

struct TfliteModel::Impl
{
    Impl() = default;
    Impl(Impl const&) = delete;
    auto operator=(Impl const&) -> Impl& = delete;
    Impl(Impl&&) = delete;
    auto operator=(Impl&&) -> Impl& = delete;
    std::unique_ptr<RuntimeLibrary> library;

    decltype(&LiteRtCreateEnvironment) create_environment = nullptr;
    decltype(&LiteRtCreateOptions) create_options = nullptr;
    decltype(&LiteRtSetOptionsHardwareAccelerators) set_options_hardware_accelerators = nullptr;
    decltype(&LiteRtCreateModelFromFile) create_model_from_file = nullptr;
    decltype(&LiteRtCreateCompiledModel) create_compiled_model = nullptr;
    decltype(&LiteRtDestroyOptions) destroy_options = nullptr;
    decltype(&LiteRtDestroyCompiledModel) destroy_compiled_model = nullptr;
    decltype(&LiteRtDestroyModel) destroy_model = nullptr;
    decltype(&LiteRtDestroyEnvironment) destroy_environment = nullptr;
    decltype(&LiteRtDestroyTensorBuffer) destroy_tensor_buffer = nullptr;
    decltype(&LiteRtGetModelSubgraph) get_model_subgraph = nullptr;
    decltype(&LiteRtGetNumSubgraphInputs) get_num_subgraph_inputs = nullptr;
    decltype(&LiteRtGetNumSubgraphOutputs) get_num_subgraph_outputs = nullptr;
    decltype(&LiteRtGetSubgraphInput) get_subgraph_input = nullptr;
    decltype(&LiteRtGetSubgraphOutput) get_subgraph_output = nullptr;
    decltype(&LiteRtGetTensorTypeId) get_tensor_type_id = nullptr;
    decltype(&LiteRtGetTensorName) get_tensor_name = nullptr;
    decltype(&LiteRtGetRankedTensorType) get_ranked_tensor_type = nullptr;
    decltype(&LiteRtGetQuantizationTypeId) get_quantization_type_id = nullptr;
    decltype(&LiteRtGetPerTensorQuantization) get_per_tensor_quantization = nullptr;
    decltype(&LiteRtGetPerChannelQuantization) get_per_channel_quantization = nullptr;
    decltype(&LiteRtGetCompiledModelInputBufferRequirements) get_input_buffer_requirements =
        nullptr;
    decltype(&LiteRtGetCompiledModelOutputBufferRequirements) get_output_buffer_requirements =
        nullptr;
    decltype(&LiteRtCompiledModelResizeInputTensor) resize_input_tensor = nullptr;
    decltype(&LiteRtGetCompiledModelOutputTensorLayouts) get_output_tensor_layouts = nullptr;
    decltype(&LiteRtGetTensorBufferRequirementsSupportedTensorBufferType)
        get_supported_buffer_type = nullptr;
    decltype(&LiteRtGetTensorBufferRequirementsBufferSize) get_requirements_buffer_size = nullptr;
    decltype(&LiteRtCreateManagedTensorBuffer) create_managed_tensor_buffer = nullptr;
    decltype(&LiteRtLockTensorBuffer) lock_tensor_buffer = nullptr;
    decltype(&LiteRtUnlockTensorBuffer) unlock_tensor_buffer = nullptr;
    decltype(&LiteRtRunCompiledModel) run_compiled_model = nullptr;
    decltype(&LiteRtGetTensorBufferPackedSize) get_tensor_buffer_packed_size = nullptr;

    LiteRtEnvironment environment = nullptr;
    ::LiteRtModel model = nullptr;
    LiteRtCompiledModel compiled_model = nullptr;

    std::vector<LiteRtTensorInfo> input_infos;
    std::vector<LiteRtTensorInfo> output_infos;
    std::vector<LiteRtTensorBuffer> input_buffers;
    std::vector<LiteRtTensorBuffer> output_buffers;
    bool buffers_ready = false;
    std::string buffer_error;

    ~Impl()
    {
        destroy_buffers();
        if (destroy_compiled_model != nullptr && compiled_model != nullptr) {
            destroy_compiled_model(compiled_model);
        }
        if (destroy_model != nullptr && model != nullptr) {
            destroy_model(model);
        }
        if (destroy_environment != nullptr && environment != nullptr) {
            destroy_environment(environment);
        }
    }

    void check(LiteRtStatus status, char const* context) const
    {
        if (status == kLiteRtStatusOk) {
            return;
        }
        throw TfliteModelError(std::string(context) + ": LiteRT status " +
                               std::to_string(static_cast<int>(status)));
    }

    void destroy_buffers() noexcept
    {
        if (destroy_tensor_buffer != nullptr) {
            for (LiteRtTensorBuffer buffer : input_buffers) {
                if (buffer != nullptr) {
                    destroy_tensor_buffer(buffer);
                }
            }
            for (LiteRtTensorBuffer buffer : output_buffers) {
                if (buffer != nullptr) {
                    destroy_tensor_buffer(buffer);
                }
            }
        }
        input_buffers.clear();
        output_buffers.clear();
        buffers_ready = false;
    }

    /// Reads tensor metadata without rejecting legal-but-unusual models: unknown
    /// ranks/types/quantization are represented rather than treated as errors.
    auto read_tensor_info(LiteRtTensor tensor) const -> LiteRtTensorInfo
    {
        LiteRtTensorInfo info;
        const char* tensor_name = nullptr;
        if (get_tensor_name(tensor, &tensor_name) == kLiteRtStatusOk && tensor_name != nullptr) {
            info.name = tensor_name;
        }
        LiteRtTensorTypeId type_id = kLiteRtRankedTensorType;
        const LiteRtStatus type_status = get_tensor_type_id(tensor, &type_id);
        if (type_status == kLiteRtStatusOk && type_id == kLiteRtRankedTensorType) {
            LiteRtRankedTensorType ranked{};
            const LiteRtStatus rank_status = get_ranked_tensor_type(tensor, &ranked);
            if (rank_status == kLiteRtStatusOk) {
                const int element_value = static_cast<int>(ranked.element_type);
                info.dtype = is_known_element_type(element_value)
                                 ? static_cast<TensorDataType>(element_value)
                                 : TensorDataType::kUnknown;
                const unsigned int rank = ranked.layout.rank;
                if (rank <= LITERT_TENSOR_MAX_RANK) {
                    info.shape.reserve(rank);
                    for (unsigned int i = 0; i < rank; ++i) {
                        info.shape.push_back(
                            static_cast<std::int64_t>(ranked.layout.dimensions[i]));
                    }
                }
            }
        }

        LiteRtQuantizationTypeId q_type = kLiteRtQuantizationNone;
        if (get_quantization_type_id(tensor, &q_type) == kLiteRtStatusOk) {
            if (q_type == kLiteRtQuantizationPerTensor) {
                LiteRtQuantizationPerTensor quantization{};
                if (get_per_tensor_quantization(tensor, &quantization) == kLiteRtStatusOk) {
                    info.quantization.kind = TensorQuantizationKind::kPerTensor;
                    info.quantization.scale = static_cast<double>(quantization.scale);
                    info.quantization.zero_point = quantization.zero_point;
                }
            } else if (q_type == kLiteRtQuantizationPerChannel) {
                LiteRtQuantizationPerChannel quantization{};
                if (get_per_channel_quantization(tensor, &quantization) == kLiteRtStatusOk) {
                    info.quantization.kind = TensorQuantizationKind::kPerChannel;
                    info.quantization.quantized_dimension = quantization.quantized_dimension;
                    if (quantization.num_channels > 0 && quantization.scales != nullptr &&
                        quantization.zero_points != nullptr) {
                        info.quantization.scales.reserve(
                            static_cast<std::size_t>(quantization.num_channels));
                        info.quantization.zero_points.reserve(
                            static_cast<std::size_t>(quantization.num_channels));
                        const std::size_t channels =
                            static_cast<std::size_t>(quantization.num_channels);
                        for (std::size_t i = 0; i < channels; ++i) {
                            info.quantization.scales.push_back(
                                static_cast<double>(quantization.scales[i]));
                            info.quantization.zero_points.push_back(quantization.zero_points[i]);
                        }
                    }
                }
            } else if (q_type == kLiteRtQuantizationBlockWise) {
                info.quantization.kind = TensorQuantizationKind::kBlockWise;
            } else if (q_type != kLiteRtQuantizationNone) {
                info.quantization.kind = TensorQuantizationKind::kUnsupported;
            }
        }
        return info;
    }

    auto refresh_output_layouts() -> bool
    {
        const std::size_t count = output_infos.size();
        if (count == 0) {
            return true;
        }
        std::vector<LiteRtLayout> layouts(count);
        const LiteRtStatus status =
            get_output_tensor_layouts(compiled_model, 0, count, layouts.data(), true);
        if (status != kLiteRtStatusOk) {
            return false;
        }
        // Validate all layouts before mutating metadata so a failure keeps the
        // previous output shapes consistent with the input metadata.
        std::vector<std::vector<std::int64_t>> shapes(count);
        for (std::size_t i = 0; i < count; ++i) {
            const unsigned int rank = layouts[i].rank;
            if (rank > LITERT_TENSOR_MAX_RANK) {
                return false;
            }
            shapes[i].reserve(rank);
            for (unsigned int j = 0; j < rank; ++j) {
                shapes[i].push_back(static_cast<std::int64_t>(layouts[i].dimensions[j]));
            }
        }
        for (std::size_t i = 0; i < count; ++i) {
            output_infos[i].shape = std::move(shapes[i]);
        }
        return true;
    }

    auto validate_tensor_info(LiteRtTensorInfo const& info, char const* label,
                              LiteRtRankedTensorType& concrete_type) -> bool
    {
        if (info.has_dynamic_dimensions()) {
            buffer_error = std::string(label) + " has unresolved dynamic dimensions";
            return false;
        }
        if (info.shape.size() > LITERT_TENSOR_MAX_RANK) {
            buffer_error = std::string(label) + " rank exceeds LiteRT maximum";
            return false;
        }
        for (std::int64_t dim : info.shape) {
            if (dim <= 0 || dim > std::numeric_limits<std::int32_t>::max()) {
                buffer_error = std::string(label) + " has unsupported dimension size";
                return false;
            }
        }
        if (info.byte_size() == 0) {
            buffer_error =
                std::string(label) + " has an unsupported element type or empty tensor size";
            return false;
        }
        concrete_type = make_ranked_tensor_type(info);
        return true;
    }

    auto create_buffer(LiteRtTensorBufferRequirements requirements,
                       LiteRtRankedTensorType const& tensor_type, std::size_t expected_bytes,
                       char const* label, LiteRtTensorBuffer& out_buffer) -> bool
    {
        if (requirements == nullptr) {
            buffer_error = std::string(label) + " has no buffer requirements";
            return false;
        }
        LiteRtTensorBufferType buffer_type = kLiteRtTensorBufferTypeUnknown;
        if (get_supported_buffer_type(requirements, 0, &buffer_type) != kLiteRtStatusOk) {
            buffer_error = std::string(label) + " has no supported buffer type";
            return false;
        }
        std::size_t required_size = 0;
        if (get_requirements_buffer_size(requirements, &required_size) != kLiteRtStatusOk) {
            buffer_error = std::string(label) + " buffer size is unavailable";
            return false;
        }
        if (required_size < expected_bytes) {
            buffer_error = std::string(label) + " buffer requirement is smaller than tensor";
            return false;
        }
        LiteRtTensorBuffer buffer = nullptr;
        const LiteRtStatus create_status = create_managed_tensor_buffer(
            environment, buffer_type, &tensor_type, required_size, &buffer);
        if (create_status != kLiteRtStatusOk || buffer == nullptr) {
            if (buffer != nullptr) {
                destroy_tensor_buffer(buffer);
            }
            buffer_error = std::string(label) + " allocation failed (LiteRT status " +
                           std::to_string(static_cast<int>(create_status)) + ")";
            return false;
        }
        std::size_t packed_size = 0;
        const LiteRtStatus packed_status = get_tensor_buffer_packed_size(buffer, &packed_size);
        if (packed_status != kLiteRtStatusOk || packed_size != expected_bytes) {
            destroy_tensor_buffer(buffer);
            buffer_error = std::string(label) + " packed size does not match tensor byte size";
            return false;
        }
        out_buffer = buffer;
        return true;
    }

    /// Allocates buffers when possible; never throws so the model stays importable.
    auto prepare_buffers() -> bool
    {
        destroy_buffers();
        buffer_error.clear();

        std::vector<LiteRtRankedTensorType> input_types(input_infos.size());
        std::vector<LiteRtRankedTensorType> output_types(output_infos.size());
        for (std::size_t i = 0; i < input_infos.size(); ++i) {
            const std::string label = "input[" + std::to_string(i) + "]";
            if (!validate_tensor_info(input_infos[i], label.c_str(), input_types[i])) {
                return false;
            }
        }
        for (std::size_t i = 0; i < output_infos.size(); ++i) {
            const std::string label = "output[" + std::to_string(i) + "]";
            if (!validate_tensor_info(output_infos[i], label.c_str(), output_types[i])) {
                return false;
            }
        }

        std::vector<LiteRtTensorBuffer> new_inputs(input_infos.size(), nullptr);
        std::vector<LiteRtTensorBuffer> new_outputs(output_infos.size(), nullptr);
        auto cleanup = [&]() noexcept {
            for (LiteRtTensorBuffer buffer : new_inputs) {
                if (buffer != nullptr) {
                    destroy_tensor_buffer(buffer);
                }
            }
            for (LiteRtTensorBuffer buffer : new_outputs) {
                if (buffer != nullptr) {
                    destroy_tensor_buffer(buffer);
                }
            }
        };

        for (std::size_t i = 0; i < input_infos.size(); ++i) {
            LiteRtTensorBufferRequirements requirements = nullptr;
            const LiteRtParamIndex index = static_cast<LiteRtParamIndex>(i);
            if (get_input_buffer_requirements(compiled_model, 0, index, &requirements) !=
                kLiteRtStatusOk) {
                buffer_error = "input[" + std::to_string(i) + "] buffer requirements unavailable";
                cleanup();
                return false;
            }
            if (!create_buffer(requirements, input_types[i], input_infos[i].byte_size(),
                               ("input[" + std::to_string(i) + "]").c_str(), new_inputs[i])) {
                cleanup();
                return false;
            }
        }
        for (std::size_t i = 0; i < output_infos.size(); ++i) {
            LiteRtTensorBufferRequirements requirements = nullptr;
            const LiteRtParamIndex index = static_cast<LiteRtParamIndex>(i);
            if (get_output_buffer_requirements(compiled_model, 0, index, &requirements) !=
                kLiteRtStatusOk) {
                buffer_error = "output[" + std::to_string(i) + "] buffer requirements unavailable";
                cleanup();
                return false;
            }
            if (!create_buffer(requirements, output_types[i], output_infos[i].byte_size(),
                               ("output[" + std::to_string(i) + "]").c_str(), new_outputs[i])) {
                cleanup();
                return false;
            }
        }
        input_buffers = std::move(new_inputs);
        output_buffers = std::move(new_outputs);
        buffers_ready = true;
        return true;
    }
};

TfliteModel::TfliteModel(std::filesystem::path const& runtime_library_path,
                         std::filesystem::path const& model_path)
    : impl_(std::make_unique<Impl>())
{
    impl_->library = std::make_unique<RuntimeLibrary>(runtime_library_path);
    RuntimeLibrary const& lib = *impl_->library;
    impl_->create_environment =
        resolve_required<decltype(&LiteRtCreateEnvironment)>(lib, "LiteRtCreateEnvironment");
    impl_->create_options =
        resolve_required<decltype(&LiteRtCreateOptions)>(lib, "LiteRtCreateOptions");
    impl_->set_options_hardware_accelerators =
        resolve_required<decltype(&LiteRtSetOptionsHardwareAccelerators)>(
            lib, "LiteRtSetOptionsHardwareAccelerators");
    impl_->create_model_from_file =
        resolve_required<decltype(&LiteRtCreateModelFromFile)>(lib, "LiteRtCreateModelFromFile");
    impl_->create_compiled_model =
        resolve_required<decltype(&LiteRtCreateCompiledModel)>(lib, "LiteRtCreateCompiledModel");
    impl_->destroy_options =
        resolve_required<decltype(&LiteRtDestroyOptions)>(lib, "LiteRtDestroyOptions");
    impl_->destroy_compiled_model =
        resolve_required<decltype(&LiteRtDestroyCompiledModel)>(lib, "LiteRtDestroyCompiledModel");
    impl_->destroy_model =
        resolve_required<decltype(&LiteRtDestroyModel)>(lib, "LiteRtDestroyModel");
    impl_->destroy_environment =
        resolve_required<decltype(&LiteRtDestroyEnvironment)>(lib, "LiteRtDestroyEnvironment");
    impl_->destroy_tensor_buffer =
        resolve_required<decltype(&LiteRtDestroyTensorBuffer)>(lib, "LiteRtDestroyTensorBuffer");
    impl_->get_model_subgraph =
        resolve_required<decltype(&LiteRtGetModelSubgraph)>(lib, "LiteRtGetModelSubgraph");
    impl_->get_num_subgraph_inputs =
        resolve_required<decltype(&LiteRtGetNumSubgraphInputs)>(lib, "LiteRtGetNumSubgraphInputs");
    impl_->get_num_subgraph_outputs = resolve_required<decltype(&LiteRtGetNumSubgraphOutputs)>(
        lib, "LiteRtGetNumSubgraphOutputs");
    impl_->get_subgraph_input =
        resolve_required<decltype(&LiteRtGetSubgraphInput)>(lib, "LiteRtGetSubgraphInput");
    impl_->get_subgraph_output =
        resolve_required<decltype(&LiteRtGetSubgraphOutput)>(lib, "LiteRtGetSubgraphOutput");
    impl_->get_tensor_type_id =
        resolve_required<decltype(&LiteRtGetTensorTypeId)>(lib, "LiteRtGetTensorTypeId");
    impl_->get_tensor_name =
        resolve_required<decltype(&LiteRtGetTensorName)>(lib, "LiteRtGetTensorName");
    impl_->get_ranked_tensor_type =
        resolve_required<decltype(&LiteRtGetRankedTensorType)>(lib, "LiteRtGetRankedTensorType");
    impl_->get_quantization_type_id = resolve_required<decltype(&LiteRtGetQuantizationTypeId)>(
        lib, "LiteRtGetQuantizationTypeId");
    impl_->get_per_tensor_quantization =
        resolve_required<decltype(&LiteRtGetPerTensorQuantization)>(
            lib, "LiteRtGetPerTensorQuantization");
    impl_->get_per_channel_quantization =
        resolve_required<decltype(&LiteRtGetPerChannelQuantization)>(
            lib, "LiteRtGetPerChannelQuantization");
    impl_->get_input_buffer_requirements =
        resolve_required<decltype(&LiteRtGetCompiledModelInputBufferRequirements)>(
            lib, "LiteRtGetCompiledModelInputBufferRequirements");
    impl_->get_output_buffer_requirements =
        resolve_required<decltype(&LiteRtGetCompiledModelOutputBufferRequirements)>(
            lib, "LiteRtGetCompiledModelOutputBufferRequirements");
    impl_->resize_input_tensor = resolve_required<decltype(&LiteRtCompiledModelResizeInputTensor)>(
        lib, "LiteRtCompiledModelResizeInputTensor");
    impl_->get_output_tensor_layouts =
        resolve_required<decltype(&LiteRtGetCompiledModelOutputTensorLayouts)>(
            lib, "LiteRtGetCompiledModelOutputTensorLayouts");
    impl_->get_supported_buffer_type =
        resolve_required<decltype(&LiteRtGetTensorBufferRequirementsSupportedTensorBufferType)>(
            lib, "LiteRtGetTensorBufferRequirementsSupportedTensorBufferType");
    impl_->get_requirements_buffer_size =
        resolve_required<decltype(&LiteRtGetTensorBufferRequirementsBufferSize)>(
            lib, "LiteRtGetTensorBufferRequirementsBufferSize");
    impl_->create_managed_tensor_buffer =
        resolve_required<decltype(&LiteRtCreateManagedTensorBuffer)>(
            lib, "LiteRtCreateManagedTensorBuffer");
    impl_->lock_tensor_buffer =
        resolve_required<decltype(&LiteRtLockTensorBuffer)>(lib, "LiteRtLockTensorBuffer");
    impl_->unlock_tensor_buffer =
        resolve_required<decltype(&LiteRtUnlockTensorBuffer)>(lib, "LiteRtUnlockTensorBuffer");
    impl_->run_compiled_model =
        resolve_required<decltype(&LiteRtRunCompiledModel)>(lib, "LiteRtRunCompiledModel");
    impl_->get_tensor_buffer_packed_size =
        resolve_required<decltype(&LiteRtGetTensorBufferPackedSize)>(
            lib, "LiteRtGetTensorBufferPackedSize");

    impl_->check(impl_->create_environment(0, nullptr, &impl_->environment),
                 "LiteRtCreateEnvironment");

    LiteRtOptions options = nullptr;
    impl_->check(impl_->create_options(&options), "LiteRtCreateOptions");
    const std::string model_path_narrow = model_path.string();
    const LiteRtStatus model_status =
        impl_->create_model_from_file(impl_->environment, model_path_narrow.c_str(), &impl_->model);
    if (model_status != kLiteRtStatusOk) {
        impl_->destroy_options(options);
        impl_->check(model_status, "LiteRtCreateModelFromFile");
    }
    LiteRtStatus compile_status =
        impl_->set_options_hardware_accelerators(options, kLiteRtHwAcceleratorCpu);
    if (compile_status == kLiteRtStatusOk) {
        compile_status = impl_->create_compiled_model(impl_->environment, impl_->model, options,
                                                      &impl_->compiled_model);
    }
    impl_->destroy_options(options);
    if (compile_status != kLiteRtStatusOk) {
        impl_->compiled_model = nullptr;
        impl_->buffer_error = "LiteRT failed to compile model (status " +
                              std::to_string(static_cast<int>(compile_status)) +
                              "); model may use unsupported or custom ops";
    }

    LiteRtSubgraph subgraph = nullptr;
    impl_->check(impl_->get_model_subgraph(impl_->model, 0, &subgraph), "LiteRtGetModelSubgraph");
    LiteRtParamIndex input_count = 0;
    LiteRtParamIndex output_count = 0;
    impl_->check(impl_->get_num_subgraph_inputs(subgraph, &input_count),
                 "LiteRtGetNumSubgraphInputs");
    impl_->check(impl_->get_num_subgraph_outputs(subgraph, &output_count),
                 "LiteRtGetNumSubgraphOutputs");

    impl_->input_infos.reserve(input_count);
    for (LiteRtParamIndex i = 0; i < input_count; ++i) {
        LiteRtTensor tensor = nullptr;
        impl_->check(impl_->get_subgraph_input(subgraph, i, &tensor), "LiteRtGetSubgraphInput");
        impl_->input_infos.push_back(impl_->read_tensor_info(tensor));
    }
    impl_->output_infos.reserve(output_count);
    for (LiteRtParamIndex i = 0; i < output_count; ++i) {
        LiteRtTensor tensor = nullptr;
        impl_->check(impl_->get_subgraph_output(subgraph, i, &tensor), "LiteRtGetSubgraphOutput");
        impl_->output_infos.push_back(impl_->read_tensor_info(tensor));
    }

    // A syntactically valid model that the local LiteRT cannot compile (e.g. a
    // model using custom ops) is still imported with metadata intact.
    if (impl_->compiled_model == nullptr) {
        impl_->destroy_buffers();
        return;
    }

    // Try resolving dynamic input dimensions to 1 so common dynamic-batch models
    // work out of the box. Failure keeps the model importable; callers can resize.
    bool resized_any = false;
    bool resize_failed = false;
    for (std::size_t i = 0; i < impl_->input_infos.size(); ++i) {
        if (!impl_->input_infos[i].has_dynamic_dimensions()) {
            continue;
        }
        std::vector<std::int64_t> default_shape = impl_->input_infos[i].shape;
        std::vector<int> dims;
        dims.reserve(default_shape.size());
        bool convertible = true;
        for (std::int64_t& dim : default_shape) {
            if (dim < 0) {
                dim = 1;
            }
            if (dim <= 0 || dim > std::numeric_limits<int>::max()) {
                convertible = false;
                break;
            }
            dims.push_back(static_cast<int>(dim));
        }
        if (!convertible) {
            resize_failed = true;
            continue;
        }
        const LiteRtStatus status = impl_->resize_input_tensor(
            impl_->compiled_model, 0, static_cast<LiteRtParamIndex>(i), dims.data(), dims.size());
        if (status == kLiteRtStatusOk) {
            impl_->input_infos[i].shape = std::move(default_shape);
            resized_any = true;
        } else {
            resize_failed = true;
        }
    }
    if (resized_any) {
        if (!impl_->refresh_output_layouts()) {
            resize_failed = true;
        }
    }
    if (resize_failed) {
        impl_->buffer_error =
            "dynamic tensor dimensions could not be resolved automatically; call resize_input()";
    }
    if (!resize_failed) {
        impl_->prepare_buffers();
    } else {
        // Do not allocate buffers while input metadata may still be dynamic.
        impl_->destroy_buffers();
    }
}

TfliteModel::~TfliteModel() = default;
TfliteModel::TfliteModel(TfliteModel&& other) noexcept = default;
auto TfliteModel::operator=(TfliteModel&& other) noexcept -> TfliteModel&
{
    if (this != &other) {
        impl_ = std::move(other.impl_);
    }
    return *this;
}

auto TfliteModel::input_count() const noexcept -> std::size_t
{
    return impl_ ? impl_->input_infos.size() : 0U;
}

auto TfliteModel::output_count() const noexcept -> std::size_t
{
    return impl_ ? impl_->output_infos.size() : 0U;
}

auto TfliteModel::inputs() const noexcept -> std::vector<LiteRtTensorInfo> const&
{
    static std::vector<LiteRtTensorInfo> const kEmpty;
    return impl_ ? impl_->input_infos : kEmpty;
}

auto TfliteModel::outputs() const noexcept -> std::vector<LiteRtTensorInfo> const&
{
    static std::vector<LiteRtTensorInfo> const kEmpty;
    return impl_ ? impl_->output_infos : kEmpty;
}

auto TfliteModel::input_info(std::size_t index) const -> LiteRtTensorInfo const&
{
    if (impl_ == nullptr) {
        throw TfliteModelError("model is not loaded");
    }
    if (index >= impl_->input_infos.size()) {
        throw TfliteModelError("input index out of range");
    }
    return impl_->input_infos[index];
}

auto TfliteModel::output_info(std::size_t index) const -> LiteRtTensorInfo const&
{
    if (impl_ == nullptr) {
        throw TfliteModelError("model is not loaded");
    }
    if (index >= impl_->output_infos.size()) {
        throw TfliteModelError("output index out of range");
    }
    return impl_->output_infos[index];
}

auto TfliteModel::ready() const noexcept -> bool
{
    return impl_ ? impl_->buffers_ready : false;
}

auto TfliteModel::readiness_error() const noexcept -> std::string const&
{
    static std::string const kEmpty;
    return impl_ ? impl_->buffer_error : kEmpty;
}

void TfliteModel::resize_input(std::size_t input_index, std::vector<std::int64_t> const& shape)
{
    if (impl_ == nullptr) {
        throw TfliteModelError("model is not loaded");
    }
    if (impl_->compiled_model == nullptr) {
        throw TfliteModelError("model is not compiled: " + (impl_->buffer_error.empty()
                                                                ? std::string("unknown reason")
                                                                : impl_->buffer_error));
    }
    if (input_index >= impl_->input_infos.size()) {
        throw TfliteModelError("input index out of range");
    }
    auto const& current = impl_->input_infos[input_index];
    if (shape.size() != current.shape.size()) {
        throw TfliteModelError("input shape rank mismatch: expected " +
                               std::to_string(current.shape.size()) + ", got " +
                               std::to_string(shape.size()));
    }
    if (shape.size() > LITERT_TENSOR_MAX_RANK) {
        throw TfliteModelError("input shape rank exceeds LiteRT maximum");
    }
    std::vector<int> dims;
    dims.reserve(shape.size());
    for (std::int64_t dim : shape) {
        if (dim <= 0 || dim > std::numeric_limits<std::int32_t>::max()) {
            throw TfliteModelError("input shape dimensions must be positive int32 values");
        }
        dims.push_back(static_cast<int>(dim));
    }
    impl_->check(impl_->resize_input_tensor(impl_->compiled_model, 0,
                                            static_cast<LiteRtParamIndex>(input_index), dims.data(),
                                            dims.size()),
                 "LiteRtCompiledModelResizeInputTensor");
    impl_->input_infos[input_index].shape = shape;
    if (!impl_->refresh_output_layouts()) {
        // The compiled model may already have the new shape, so old tensor
        // buffers must not be reported as ready after this failure.
        impl_->destroy_buffers();
        impl_->buffer_error =
            "output tensor layouts could not be read after input resize; model is not ready";
        throw TfliteModelError("LiteRtGetCompiledModelOutputTensorLayouts failed after resize");
    }
    impl_->prepare_buffers();
}

auto TfliteModel::run_raw(std::vector<std::vector<std::uint8_t>> const& inputs)
    -> std::vector<std::vector<std::uint8_t>>
{
    if (impl_ == nullptr) {
        throw TfliteModelError("model is not loaded");
    }
    if (!impl_->buffers_ready) {
        throw TfliteModelError("model is not ready for inference: " +
                               (impl_->buffer_error.empty()
                                    ? std::string("unsupported tensor shapes or types")
                                    : impl_->buffer_error));
    }
    if (inputs.size() != impl_->input_infos.size()) {
        throw TfliteModelError("input count mismatch: expected " +
                               std::to_string(impl_->input_infos.size()) + ", got " +
                               std::to_string(inputs.size()));
    }
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const std::size_t expected = impl_->input_infos[i].byte_size();
        if (inputs[i].size() != expected) {
            throw TfliteModelError("input[" + std::to_string(i) +
                                   "] byte size mismatch: expected " + std::to_string(expected) +
                                   ", got " + std::to_string(inputs[i].size()));
        }
    }

    for (std::size_t i = 0; i < inputs.size(); ++i) {
        void* host = nullptr;
        impl_->check(impl_->lock_tensor_buffer(impl_->input_buffers[i], &host,
                                               kLiteRtTensorBufferLockModeWrite),
                     "LiteRtLockTensorBuffer(input)");
        if (host == nullptr) {
            (void)impl_->unlock_tensor_buffer(impl_->input_buffers[i]);
            throw TfliteModelError("LiteRT returned a null input buffer host pointer");
        }
        std::memcpy(host, inputs[i].data(), inputs[i].size());
        impl_->check(impl_->unlock_tensor_buffer(impl_->input_buffers[i]),
                     "LiteRtUnlockTensorBuffer(input)");
    }

    impl_->check(impl_->run_compiled_model(
                     impl_->compiled_model, 0, impl_->input_buffers.size(),
                     impl_->input_buffers.empty() ? nullptr : impl_->input_buffers.data(),
                     impl_->output_buffers.size(),
                     impl_->output_buffers.empty() ? nullptr : impl_->output_buffers.data()),
                 "LiteRtRunCompiledModel");

    std::vector<std::vector<std::uint8_t>> outputs;
    outputs.reserve(impl_->output_buffers.size());
    for (std::size_t i = 0; i < impl_->output_buffers.size(); ++i) {
        std::vector<std::uint8_t> data(impl_->output_infos[i].byte_size());
        void* host = nullptr;
        impl_->check(impl_->lock_tensor_buffer(impl_->output_buffers[i], &host,
                                               kLiteRtTensorBufferLockModeRead),
                     "LiteRtLockTensorBuffer(output)");
        if (host == nullptr) {
            (void)impl_->unlock_tensor_buffer(impl_->output_buffers[i]);
            throw TfliteModelError("LiteRT returned a null output buffer host pointer");
        }
        std::memcpy(data.data(), host, data.size());
        impl_->check(impl_->unlock_tensor_buffer(impl_->output_buffers[i]),
                     "LiteRtUnlockTensorBuffer(output)");
        outputs.push_back(std::move(data));
    }
    return outputs;
}

}  // namespace fogrescue::core
