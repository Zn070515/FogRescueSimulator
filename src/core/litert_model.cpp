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
        case TensorDataType::kFloat32:
            return 4;
        case TensorDataType::kInt8:
        case TensorDataType::kUInt8:
            return 1;
        case TensorDataType::kOther:
            return 0;
    }
    return 0;
}

}  // namespace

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
    decltype(&LiteRtGetRankedTensorType) get_ranked_tensor_type = nullptr;
    decltype(&LiteRtGetQuantizationTypeId) get_quantization_type_id = nullptr;
    decltype(&LiteRtGetPerTensorQuantization) get_per_tensor_quantization = nullptr;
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
    LiteRtTensorBuffer input_buffer = nullptr;
    LiteRtTensorBuffer output_buffer = nullptr;
    LiteRtTensorInfo input_info;
    LiteRtTensorInfo output_info;
    std::size_t input_byte_size = 0;
    std::size_t output_byte_size = 0;

    ~Impl()
    {
        if (destroy_tensor_buffer != nullptr) {
            if (input_buffer != nullptr) {
                destroy_tensor_buffer(input_buffer);
            }
            if (output_buffer != nullptr) {
                destroy_tensor_buffer(output_buffer);
            }
        }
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

    auto read_tensor_info(LiteRtTensor tensor, LiteRtRankedTensorType& tensor_type,
                          bool& had_dynamic_dimensions) const -> LiteRtTensorInfo
    {
        LiteRtTensorTypeId type_id = kLiteRtRankedTensorType;
        check(get_tensor_type_id(tensor, &type_id), "LiteRtGetTensorTypeId");
        if (type_id != kLiteRtRankedTensorType) {
            throw TfliteModelError("only ranked tensors are supported");
        }
        tensor_type = LiteRtRankedTensorType{};
        check(get_ranked_tensor_type(tensor, &tensor_type), "LiteRtGetRankedTensorType");

        LiteRtTensorInfo info;
        switch (tensor_type.element_type) {
            case kLiteRtElementTypeFloat32:
                info.dtype = TensorDataType::kFloat32;
                break;
            case kLiteRtElementTypeInt8:
                info.dtype = TensorDataType::kInt8;
                break;
            case kLiteRtElementTypeUInt8:
                info.dtype = TensorDataType::kUInt8;
                break;
            default:
                throw TfliteModelError("unsupported tensor element type " +
                                       std::to_string(static_cast<int>(tensor_type.element_type)));
        }

        const unsigned int rank = tensor_type.layout.rank;
        if (rank > LITERT_TENSOR_MAX_RANK) {
            throw TfliteModelError("tensor rank exceeds LiteRT maximum");
        }
        info.shape.reserve(rank);
        for (unsigned int i = 0; i < rank; ++i) {
            const std::int32_t dim = tensor_type.layout.dimensions[i];
            if (dim == -1) {
                // Dynamic dimension: resolve to batch 1 via compiled model resize below.
                had_dynamic_dimensions = true;
                info.shape.push_back(1);
            } else if (dim <= 0) {
                throw TfliteModelError(
                    "unsupported tensor dimension (rank=" + std::to_string(rank) + ", dim[" +
                    std::to_string(i) + "]=" + std::to_string(dim) + ")");
            } else {
                info.shape.push_back(static_cast<std::int64_t>(dim));
            }
        }

        LiteRtQuantizationTypeId q_type = kLiteRtQuantizationNone;
        check(get_quantization_type_id(tensor, &q_type), "LiteRtGetQuantizationTypeId");
        if (q_type == kLiteRtQuantizationPerTensor) {
            LiteRtQuantizationPerTensor quantization{};
            check(get_per_tensor_quantization(tensor, &quantization),
                  "LiteRtGetPerTensorQuantization");
            info.quantization.present = true;
            info.quantization.scale = static_cast<double>(quantization.scale);
            info.quantization.zero_point = quantization.zero_point;
        } else if (q_type != kLiteRtQuantizationNone) {
            throw TfliteModelError("only per-tensor or no quantization is supported");
        }
        return info;
    }

    void create_buffer(LiteRtTensorBufferRequirements requirements,
                       LiteRtRankedTensorType const& tensor_type, std::size_t expected_bytes,
                       LiteRtTensorBuffer& out_buffer, char const* context)
    {
        LiteRtTensorBufferType buffer_type = kLiteRtTensorBufferTypeUnknown;
        check(get_supported_buffer_type(requirements, 0, &buffer_type), context);
        std::size_t required_size = 0;
        check(get_requirements_buffer_size(requirements, &required_size), context);
        if (required_size < expected_bytes) {
            throw TfliteModelError(std::string(context) +
                                   ": buffer requirement smaller than tensor");
        }
        check(create_managed_tensor_buffer(environment, buffer_type, &tensor_type, required_size,
                                           &out_buffer),
              context);
        std::size_t packed_size = 0;
        check(get_tensor_buffer_packed_size(out_buffer, &packed_size), context);
        if (packed_size != expected_bytes) {
            throw TfliteModelError(std::string(context) + ": unexpected packed buffer size");
        }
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
    impl_->get_ranked_tensor_type =
        resolve_required<decltype(&LiteRtGetRankedTensorType)>(lib, "LiteRtGetRankedTensorType");
    impl_->get_quantization_type_id = resolve_required<decltype(&LiteRtGetQuantizationTypeId)>(
        lib, "LiteRtGetQuantizationTypeId");
    impl_->get_per_tensor_quantization =
        resolve_required<decltype(&LiteRtGetPerTensorQuantization)>(
            lib, "LiteRtGetPerTensorQuantization");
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
    try {
        impl_->check(impl_->set_options_hardware_accelerators(options, kLiteRtHwAcceleratorCpu),
                     "LiteRtSetOptionsHardwareAccelerators");
        const std::string model_path_narrow = model_path.string();
        impl_->check(impl_->create_model_from_file(impl_->environment, model_path_narrow.c_str(),
                                                   &impl_->model),
                     "LiteRtCreateModelFromFile");
        impl_->check(impl_->create_compiled_model(impl_->environment, impl_->model, options,
                                                  &impl_->compiled_model),
                     "LiteRtCreateCompiledModel");
    } catch (...) {
        impl_->destroy_options(options);
        throw;
    }
    impl_->destroy_options(options);

    LiteRtSubgraph subgraph = nullptr;
    impl_->check(impl_->get_model_subgraph(impl_->model, 0, &subgraph), "LiteRtGetModelSubgraph");
    LiteRtParamIndex input_count = 0;
    LiteRtParamIndex output_count = 0;
    impl_->check(impl_->get_num_subgraph_inputs(subgraph, &input_count),
                 "LiteRtGetNumSubgraphInputs");
    impl_->check(impl_->get_num_subgraph_outputs(subgraph, &output_count),
                 "LiteRtGetNumSubgraphOutputs");
    if (input_count != 1 || output_count != 1) {
        throw TfliteModelError("only single-input single-output models are supported");
    }

    LiteRtTensor input_tensor = nullptr;
    LiteRtTensor output_tensor = nullptr;
    impl_->check(impl_->get_subgraph_input(subgraph, 0, &input_tensor), "LiteRtGetSubgraphInput");
    impl_->check(impl_->get_subgraph_output(subgraph, 0, &output_tensor),
                 "LiteRtGetSubgraphOutput");
    LiteRtRankedTensorType input_type{};
    LiteRtRankedTensorType output_type{};
    bool input_dynamic = false;
    bool output_dynamic = false;
    impl_->input_info = impl_->read_tensor_info(input_tensor, input_type, input_dynamic);
    impl_->output_info = impl_->read_tensor_info(output_tensor, output_type, output_dynamic);
    if (input_dynamic) {
        std::vector<int> dims;
        dims.reserve(impl_->input_info.shape.size());
        for (std::int64_t dim : impl_->input_info.shape) {
            dims.push_back(static_cast<int>(dim));
        }
        impl_->check(
            impl_->resize_input_tensor(impl_->compiled_model, 0, 0, dims.data(), dims.size()),
            "LiteRtCompiledModelResizeInputTensor");
        if (output_dynamic) {
            LiteRtLayout output_layout{};
            impl_->check(
                impl_->get_output_tensor_layouts(impl_->compiled_model, 0, 1, &output_layout, true),
                "LiteRtGetCompiledModelOutputTensorLayouts");
            if (output_layout.rank != impl_->output_info.shape.size()) {
                throw TfliteModelError("resized model output rank mismatch");
            }
            for (unsigned int i = 0; i < output_layout.rank; ++i) {
                if (output_layout.dimensions[i] <= 0) {
                    throw TfliteModelError("model output shape remains dynamic after resize");
                }
                impl_->output_info.shape[i] = output_layout.dimensions[i];
                output_type.layout.dimensions[i] = output_layout.dimensions[i];
            }
            output_type.layout.rank = output_layout.rank;
        }
    }

    auto apply_concrete_layout = [](LiteRtRankedTensorType& type,
                                    std::vector<std::int64_t> const& shape) {
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#endif
        // 7-bit rank bitfield: value is bounded by LITERT_TENSOR_MAX_RANK (8).
        type.layout.rank = static_cast<unsigned int>(shape.size());
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
        type.layout.has_strides = 0;
        for (std::size_t i = 0; i < shape.size(); ++i) {
            type.layout.dimensions[i] = static_cast<std::int32_t>(shape[i]);
        }
    };
    apply_concrete_layout(input_type, impl_->input_info.shape);
    apply_concrete_layout(output_type, impl_->output_info.shape);

    impl_->input_byte_size = impl_->input_info.byte_size();
    impl_->output_byte_size = impl_->output_info.byte_size();
    if (impl_->input_byte_size == 0 || impl_->output_byte_size == 0) {
        throw TfliteModelError("unsupported tensor byte size");
    }

    LiteRtTensorBufferRequirements input_requirements = nullptr;
    LiteRtTensorBufferRequirements output_requirements = nullptr;
    impl_->check(
        impl_->get_input_buffer_requirements(impl_->compiled_model, 0, 0, &input_requirements),
        "LiteRtGetCompiledModelInputBufferRequirements");
    impl_->check(
        impl_->get_output_buffer_requirements(impl_->compiled_model, 0, 0, &output_requirements),
        "LiteRtGetCompiledModelOutputBufferRequirements");
    impl_->create_buffer(input_requirements, input_type, impl_->input_byte_size,
                         impl_->input_buffer, "input tensor buffer");
    impl_->create_buffer(output_requirements, output_type, impl_->output_byte_size,
                         impl_->output_buffer, "output tensor buffer");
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

auto TfliteModel::input_info() const noexcept -> LiteRtTensorInfo const&
{
    static LiteRtTensorInfo const kEmpty;
    return impl_ ? impl_->input_info : kEmpty;
}

auto TfliteModel::output_info() const noexcept -> LiteRtTensorInfo const&
{
    static LiteRtTensorInfo const kEmpty;
    return impl_ ? impl_->output_info : kEmpty;
}

auto TfliteModel::input_byte_size() const noexcept -> std::size_t
{
    return impl_ ? impl_->input_byte_size : 0U;
}

auto TfliteModel::output_byte_size() const noexcept -> std::size_t
{
    return impl_ ? impl_->output_byte_size : 0U;
}

auto TfliteModel::run_raw(std::vector<std::uint8_t> const& input_bytes) -> std::vector<std::uint8_t>
{
    if (impl_ == nullptr || impl_->compiled_model == nullptr) {
        throw TfliteModelError("model is not loaded");
    }
    if (input_bytes.size() != impl_->input_byte_size) {
        throw TfliteModelError("input byte size mismatch: expected " +
                               std::to_string(impl_->input_byte_size) + ", got " +
                               std::to_string(input_bytes.size()));
    }

    void* host = nullptr;
    impl_->check(
        impl_->lock_tensor_buffer(impl_->input_buffer, &host, kLiteRtTensorBufferLockModeWrite),
        "LiteRtLockTensorBuffer(input)");
    std::memcpy(host, input_bytes.data(), impl_->input_byte_size);
    impl_->check(impl_->unlock_tensor_buffer(impl_->input_buffer),
                 "LiteRtUnlockTensorBuffer(input)");

    LiteRtTensorBuffer input_buffers[] = {impl_->input_buffer};
    LiteRtTensorBuffer output_buffers[] = {impl_->output_buffer};
    impl_->check(
        impl_->run_compiled_model(impl_->compiled_model, 0, 1, input_buffers, 1, output_buffers),
        "LiteRtRunCompiledModel");

    std::vector<std::uint8_t> output(impl_->output_byte_size);
    impl_->check(
        impl_->lock_tensor_buffer(impl_->output_buffer, &host, kLiteRtTensorBufferLockModeRead),
        "LiteRtLockTensorBuffer(output)");
    std::memcpy(output.data(), host, impl_->output_byte_size);
    impl_->check(impl_->unlock_tensor_buffer(impl_->output_buffer),
                 "LiteRtUnlockTensorBuffer(output)");
    return output;
}

}  // namespace fogrescue::core
