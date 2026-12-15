#include "fogrescue/core/onnx_model.hpp"

#include <onnxruntime/onnxruntime_c_api.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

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
            throw OnnxModelError("failed to load ONNX Runtime library '" + path.string() +
                                 "' (error " + std::to_string(GetLastError()) + ")");
        }
#else
        handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle_ == nullptr) {
            const char* error = dlerror();
            throw OnnxModelError(std::string("failed to load ONNX Runtime library '") +
                                 path.string() + "': " + (error != nullptr ? error : "unknown"));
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

using OrtGetApiBaseFn = OrtApiBase const*(ORT_API_CALL*)(void);

struct SessionOptionsDeleter
{
    OrtApi const* api;
    void operator()(OrtSessionOptions* value) const noexcept
    {
        if (value != nullptr) {
            api->ReleaseSessionOptions(value);
        }
    }
};

struct TypeInfoDeleter
{
    OrtApi const* api;
    void operator()(OrtTypeInfo* value) const noexcept
    {
        if (value != nullptr) {
            api->ReleaseTypeInfo(value);
        }
    }
};

struct TensorInfoDeleter
{
    OrtApi const* api;
    void operator()(OrtTensorTypeAndShapeInfo* value) const noexcept
    {
        if (value != nullptr) {
            api->ReleaseTensorTypeAndShapeInfo(value);
        }
    }
};

struct ValueDeleter
{
    OrtApi const* api;
    void operator()(OrtValue* value) const noexcept
    {
        if (value != nullptr) {
            api->ReleaseValue(value);
        }
    }
};

auto tensor_element_count(std::vector<std::int64_t> const& shape) -> std::size_t
{
    std::size_t elements = 1;
    for (std::int64_t dim : shape) {
        if (dim <= 0) {
            throw OnnxModelError("only fixed tensor shapes with positive dimensions are supported");
        }
        const auto unsigned_dim = static_cast<std::uint64_t>(dim);
        if (unsigned_dim > std::numeric_limits<std::size_t>::max() / elements) {
            throw OnnxModelError("tensor shape overflow");
        }
        elements *= static_cast<std::size_t>(unsigned_dim);
    }
    return elements;
}

}  // namespace

struct OnnxModel::Impl
{
    Impl() = default;
    Impl(Impl const&) = delete;
    auto operator=(Impl const&) -> Impl& = delete;
    Impl(Impl&&) = delete;
    auto operator=(Impl&&) -> Impl& = delete;
    std::unique_ptr<RuntimeLibrary> library;
    OrtApi const* api = nullptr;
    std::string runtime_version;
    OrtEnv* env = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* memory_info = nullptr;
    OnnxTensorInfo input_info;
    OnnxTensorInfo output_info;
    std::size_t input_elements = 0;
    std::size_t output_elements = 0;

    ~Impl()
    {
        if (api != nullptr) {
            if (session != nullptr) {
                api->ReleaseSession(session);
            }
            if (memory_info != nullptr) {
                api->ReleaseMemoryInfo(memory_info);
            }
            if (env != nullptr) {
                api->ReleaseEnv(env);
            }
        }
    }

    void check(OrtStatus* status, char const* context)
    {
        if (status == nullptr) {
            return;
        }
        const char* raw_message = api->GetErrorMessage(status);
        std::string message = raw_message != nullptr ? raw_message : "unknown error";
        api->ReleaseStatus(status);
        throw OnnxModelError(std::string(context) + ": " + message);
    }
};

OnnxModel::OnnxModel(std::filesystem::path const& runtime_library_path,
                     std::filesystem::path const& model_path)
    : impl_(std::make_unique<Impl>())
{
    impl_->library = std::make_unique<RuntimeLibrary>(runtime_library_path);
    void const* base_symbol = impl_->library->get_symbol("OrtGetApiBase");
    if (base_symbol == nullptr) {
        throw OnnxModelError("ONNX Runtime library does not export OrtGetApiBase");
    }
    const auto get_api_base = symbol_as<OrtGetApiBaseFn>(base_symbol);
    const OrtApiBase* api_base = get_api_base();
    if (api_base == nullptr) {
        throw OnnxModelError("OrtGetApiBase returned null");
    }
    if (api_base->GetVersionString != nullptr) {
        const char* version = api_base->GetVersionString();
        impl_->runtime_version = version != nullptr ? version : "";
    }
    impl_->api = api_base->GetApi(ORT_API_VERSION);
    if (impl_->api == nullptr) {
        throw OnnxModelError("ONNX Runtime library does not support API version " +
                             std::to_string(ORT_API_VERSION));
    }
    OrtApi const* api = impl_->api;

    impl_->check(api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "fogrescue", &impl_->env), "CreateEnv");

    std::ifstream input(model_path, std::ios::binary);
    if (!input) {
        throw OnnxModelError("failed to open model file: " + model_path.string());
    }
    std::vector<char> model_bytes((std::istreambuf_iterator<char>(input)),
                                  std::istreambuf_iterator<char>());
    if (input.bad()) {
        throw OnnxModelError("failed to read model file: " + model_path.string());
    }
    if (model_bytes.empty()) {
        throw OnnxModelError("model file is empty: " + model_path.string());
    }

    OrtSessionOptions* raw_options = nullptr;
    impl_->check(api->CreateSessionOptions(&raw_options), "CreateSessionOptions");
    std::unique_ptr<OrtSessionOptions, SessionOptionsDeleter> options{raw_options, {api}};
    impl_->check(api->SetIntraOpNumThreads(options.get(), 1), "SetIntraOpNumThreads");
    impl_->check(api->SetInterOpNumThreads(options.get(), 1), "SetInterOpNumThreads");
    impl_->check(api->SetSessionGraphOptimizationLevel(options.get(), ORT_ENABLE_BASIC),
                 "SetSessionGraphOptimizationLevel");
    impl_->check(api->CreateSessionFromArray(impl_->env, model_bytes.data(), model_bytes.size(),
                                             options.get(), &impl_->session),
                 "CreateSessionFromArray");
    impl_->check(
        api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &impl_->memory_info),
        "CreateCpuMemoryInfo");

    std::size_t input_count = 0;
    std::size_t output_count = 0;
    impl_->check(api->SessionGetInputCount(impl_->session, &input_count), "SessionGetInputCount");
    impl_->check(api->SessionGetOutputCount(impl_->session, &output_count),
                 "SessionGetOutputCount");
    if (input_count != 1 || output_count != 1) {
        throw OnnxModelError("only single-input single-output models are supported");
    }

    OrtAllocator* allocator = nullptr;
    impl_->check(api->GetAllocatorWithDefaultOptions(&allocator), "GetAllocatorWithDefaultOptions");

    auto read_tensor_info = [&](bool is_input, OnnxTensorInfo& info) {
        char* name = nullptr;
        if (is_input) {
            impl_->check(api->SessionGetInputName(impl_->session, 0, allocator, &name),
                         "SessionGetInputName");
        } else {
            impl_->check(api->SessionGetOutputName(impl_->session, 0, allocator, &name),
                         "SessionGetOutputName");
        }
        if (name != nullptr) {
            info.name = name;
            impl_->check(api->AllocatorFree(allocator, name), "AllocatorFree");
        }

        OrtTypeInfo* raw_type_info = nullptr;
        if (is_input) {
            impl_->check(api->SessionGetInputTypeInfo(impl_->session, 0, &raw_type_info),
                         "SessionGetInputTypeInfo");
        } else {
            impl_->check(api->SessionGetOutputTypeInfo(impl_->session, 0, &raw_type_info),
                         "SessionGetOutputTypeInfo");
        }
        std::unique_ptr<OrtTypeInfo, TypeInfoDeleter> type_info{raw_type_info, {api}};

        const OrtTensorTypeAndShapeInfo* tensor_info = nullptr;
        impl_->check(api->CastTypeInfoToTensorInfo(type_info.get(), &tensor_info),
                     "CastTypeInfoToTensorInfo");
        if (tensor_info == nullptr) {
            throw OnnxModelError("model input/output is not a tensor");
        }
        ONNXTensorElementDataType element_type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        impl_->check(api->GetTensorElementType(tensor_info, &element_type), "GetTensorElementType");
        if (element_type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            throw OnnxModelError("only float32 input/output tensors are supported");
        }
        std::size_t dim_count = 0;
        impl_->check(api->GetDimensionsCount(tensor_info, &dim_count), "GetDimensionsCount");
        info.shape.resize(dim_count);
        if (dim_count > 0) {
            impl_->check(api->GetDimensions(tensor_info, info.shape.data(), dim_count),
                         "GetDimensions");
        }
    };

    read_tensor_info(true, impl_->input_info);
    read_tensor_info(false, impl_->output_info);
    impl_->input_elements = tensor_element_count(impl_->input_info.shape);
    impl_->output_elements = tensor_element_count(impl_->output_info.shape);
}

OnnxModel::~OnnxModel() = default;
OnnxModel::OnnxModel(OnnxModel&& other) noexcept = default;
auto OnnxModel::operator=(OnnxModel&& other) noexcept -> OnnxModel&
{
    if (this != &other) {
        impl_ = std::move(other.impl_);
    }
    return *this;
}

auto OnnxModel::runtime_version() const -> std::string
{
    if (impl_ == nullptr) {
        return {};
    }
    return impl_->runtime_version;
}

auto OnnxModel::input_info() const noexcept -> OnnxTensorInfo const&
{
    static OnnxTensorInfo const kEmptyInfo;
    if (impl_ == nullptr) {
        return kEmptyInfo;
    }
    return impl_->input_info;
}

auto OnnxModel::output_info() const noexcept -> OnnxTensorInfo const&
{
    static OnnxTensorInfo const kEmptyInfo;
    if (impl_ == nullptr) {
        return kEmptyInfo;
    }
    return impl_->output_info;
}

auto OnnxModel::run(std::vector<float> const& input) -> std::vector<float>
{
    if (impl_ == nullptr || impl_->api == nullptr || impl_->session == nullptr) {
        throw OnnxModelError("model is not loaded");
    }
    if (input.size() != impl_->input_elements) {
        throw OnnxModelError("input size mismatch: expected " +
                             std::to_string(impl_->input_elements) + " elements, got " +
                             std::to_string(input.size()));
    }

    OrtApi const* api = impl_->api;
    OrtValue* raw_input_value = nullptr;
    impl_->check(
        api->CreateTensorWithDataAsOrtValue(
            impl_->memory_info, const_cast<float*>(input.data()), input.size() * sizeof(float),
            impl_->input_info.shape.data(), impl_->input_info.shape.size(),
            ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &raw_input_value),
        "CreateTensorWithDataAsOrtValue");
    std::unique_ptr<OrtValue, ValueDeleter> input_value{raw_input_value, {api}};

    const char* input_names[] = {impl_->input_info.name.c_str()};
    const char* output_names[] = {impl_->output_info.name.c_str()};
    const OrtValue* inputs[] = {input_value.get()};
    OrtValue* raw_output_value = nullptr;
    impl_->check(api->Run(impl_->session, nullptr, input_names, inputs, 1, output_names, 1,
                          &raw_output_value),
                 "Run");
    std::unique_ptr<OrtValue, ValueDeleter> output_value{raw_output_value, {api}};

    OrtTensorTypeAndShapeInfo* raw_tensor_info = nullptr;
    impl_->check(api->GetTensorTypeAndShape(output_value.get(), &raw_tensor_info),
                 "GetTensorTypeAndShape");
    std::unique_ptr<OrtTensorTypeAndShapeInfo, TensorInfoDeleter> tensor_info{raw_tensor_info,
                                                                              {api}};
    ONNXTensorElementDataType element_type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    impl_->check(api->GetTensorElementType(tensor_info.get(), &element_type),
                 "GetTensorElementType");
    if (element_type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        throw OnnxModelError("model output tensor is not float32");
    }
    std::size_t count = 0;
    impl_->check(api->GetTensorShapeElementCount(tensor_info.get(), &count),
                 "GetTensorShapeElementCount");
    if (count != impl_->output_elements) {
        throw OnnxModelError("output tensor size does not match declared output shape");
    }
    if (count == 0) {
        return {};
    }
    void* data = nullptr;
    impl_->check(api->GetTensorMutableData(output_value.get(), &data), "GetTensorMutableData");
    if (data == nullptr) {
        throw OnnxModelError("model returned null output data");
    }
    std::vector<float> result(count);
    std::memcpy(result.data(), data, count * sizeof(float));
    return result;
}

}  // namespace fogrescue::core
