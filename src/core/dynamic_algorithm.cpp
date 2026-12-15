#include "fogrescue/core/dynamic_algorithm.hpp"

#include <atomic>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

#include "fogrescue/c_api/fogrescue_algorithm.h"
#include "fogrescue/core/c_algorithm_adapter.hpp"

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

class SharedLibraryHandle
{
   public:
    explicit SharedLibraryHandle(std::filesystem::path const& path) : path_(path)
    {
        const std::filesystem::path absolute_path =
            std::filesystem::absolute(path).lexically_normal();
#if defined(_WIN32)
        // Restrict dependent-DLL resolution to the plugin directory and Windows
        // default system directories instead of the current working directory.
        handle_ = static_cast<void*>(
            LoadLibraryExW(absolute_path.wstring().c_str(), nullptr,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS));
        if (handle_ == nullptr) {
            throw std::runtime_error("failed to load algorithm library '" + path.string() +
                                     "' (error " + std::to_string(GetLastError()) + ")");
        }
#else
        handle_ = dlopen(absolute_path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle_ == nullptr) {
            const char* error = dlerror();
            throw std::runtime_error(std::string("failed to load algorithm library '") +
                                     path.string() +
                                     "': " + (error != nullptr ? error : "unknown"));
        }
#endif
    }

    ~SharedLibraryHandle()
    {
        reset();
    }

    SharedLibraryHandle(SharedLibraryHandle const&) = delete;
    auto operator=(SharedLibraryHandle const&) -> SharedLibraryHandle& = delete;
    SharedLibraryHandle(SharedLibraryHandle&&) = delete;
    auto operator=(SharedLibraryHandle&&) -> SharedLibraryHandle& = delete;

    void reset() noexcept
    {
        if (handle_ == nullptr) {
            return;
        }
#if defined(_WIN32)
        FreeLibrary(static_cast<HMODULE>(handle_));
#else
        dlclose(handle_);
#endif
        handle_ = nullptr;
    }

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
    std::filesystem::path path_;
};

template <typename FunctionPointer>
auto symbol_as(void const* symbol) noexcept -> FunctionPointer
{
    FunctionPointer function = nullptr;
    static_assert(sizeof(function) == sizeof(symbol));
    std::memcpy(&function, &symbol, sizeof(function));
    return function;
}

auto task_kind_bit(AlgorithmTaskKind kind) noexcept -> std::uint32_t
{
    switch (kind) {
        case AlgorithmTaskKind::kObservation:
            return FOGRE_TASK_KIND_BIT_OBSERVATION;
        case AlgorithmTaskKind::kDecision:
            return FOGRE_TASK_KIND_BIT_DECISION;
        case AlgorithmTaskKind::kControl:
            return FOGRE_TASK_KIND_BIT_CONTROL;
        case AlgorithmTaskKind::kEmergency:
            return FOGRE_TASK_KIND_BIT_EMERGENCY;
    }
    return 0U;
}

auto adapter_task_mask(CAlgorithmAdapter const& adapter) noexcept -> std::uint32_t
{
    if (adapter.is_v3()) {
        return adapter.ops_v3().accepted_task_kinds;
    }
    return FOGRE_TASK_KIND_BIT_OBSERVATION;
}

struct LoadedPlugin
{
    std::unique_ptr<SharedLibraryHandle> library;
    std::unique_ptr<CAlgorithmAdapter> adapter;
};

auto load_plugin(std::filesystem::path const& path) -> LoadedPlugin
{
    LoadedPlugin loaded;
    loaded.library = std::make_unique<SharedLibraryHandle>(path);

    void const* v3_symbol = loaded.library->get_symbol(FOGRE_ALGORITHM_ENTRY_NAME_V3);
    if (v3_symbol != nullptr) {
        const auto entry = symbol_as<fogre_algorithm_get_ops_v3_fn>(v3_symbol);
        fogre_algorithm_ops_v3_t ops{};
        fogre_status_t status = FOGRE_ALG_ERROR;
        try {
            status = entry(&ops);
        } catch (std::exception const& error) {
            throw std::runtime_error(std::string("algorithm plugin v3 entry threw: ") +
                                     error.what());
        } catch (...) {
            throw std::runtime_error("algorithm plugin v3 entry threw an exception");
        }
        if (status != FOGRE_ALG_OK) {
            throw std::runtime_error("algorithm plugin v3 entry returned error for '" +
                                     path.string() + "'");
        }
        try {
            loaded.adapter = std::make_unique<CAlgorithmAdapter>(ops);
        } catch (std::exception const& error) {
            throw std::runtime_error(std::string("invalid algorithm plugin '") + path.string() +
                                     "': " + error.what());
        }
        return loaded;
    }

    void const* v2_symbol = loaded.library->get_symbol(FOGRE_ALGORITHM_ENTRY_NAME_V2);
    if (v2_symbol != nullptr) {
        const auto entry = symbol_as<fogre_algorithm_get_ops_v2_fn>(v2_symbol);
        fogre_algorithm_ops_v2_t ops{};
        fogre_status_t status = FOGRE_ALG_ERROR;
        try {
            status = entry(&ops);
        } catch (std::exception const& error) {
            throw std::runtime_error(std::string("algorithm plugin v2 entry threw: ") +
                                     error.what());
        } catch (...) {
            throw std::runtime_error("algorithm plugin v2 entry threw an exception");
        }
        if (status != FOGRE_ALG_OK) {
            throw std::runtime_error("algorithm plugin v2 entry returned error for '" +
                                     path.string() + "'");
        }
        try {
            loaded.adapter = std::make_unique<CAlgorithmAdapter>(ops);
        } catch (std::exception const& error) {
            throw std::runtime_error(std::string("invalid algorithm plugin '") + path.string() +
                                     "': " + error.what());
        }
        return loaded;
    }

    void const* symbol = loaded.library->get_symbol(FOGRE_ALGORITHM_ENTRY_NAME);
    if (symbol == nullptr) {
        throw std::runtime_error("algorithm library '" + path.string() + "' does not export " +
                                 FOGRE_ALGORITHM_ENTRY_NAME_V3 + ", " +
                                 FOGRE_ALGORITHM_ENTRY_NAME_V2 + " or " +
                                 FOGRE_ALGORITHM_ENTRY_NAME);
    }
    const auto entry = symbol_as<fogre_algorithm_get_ops_v1_fn>(symbol);

    fogre_algorithm_ops_t ops{};
    fogre_status_t status = FOGRE_ALG_ERROR;
    try {
        status = entry(&ops);
    } catch (std::exception const& error) {
        throw std::runtime_error(std::string("algorithm plugin entry threw: ") + error.what());
    } catch (...) {
        throw std::runtime_error("algorithm plugin entry threw an exception");
    }
    if (status != FOGRE_ALG_OK) {
        throw std::runtime_error("algorithm plugin entry returned error for '" + path.string() +
                                 "'");
    }

    try {
        loaded.adapter = std::make_unique<CAlgorithmAdapter>(ops);
    } catch (std::exception const& error) {
        throw std::runtime_error(std::string("invalid algorithm plugin '") + path.string() +
                                 "': " + error.what());
    }
    return loaded;
}

}  // namespace

struct DynamicAlgorithm::Impl
{
    Impl() = default;
    Impl(Impl const&) = delete;
    auto operator=(Impl const&) -> Impl& = delete;
    Impl(Impl&&) = delete;
    auto operator=(Impl&&) -> Impl& = delete;
    std::filesystem::path path;
    std::unique_ptr<SharedLibraryHandle> library;
    std::unique_ptr<CAlgorithmAdapter> adapter;
    bool initialized = false;
    bool shutdown_called = false;
    mutable std::mutex mutex;
    // Capability snapshot readable without waiting for an in-flight plugin
    // on_step (async worker holds mutex while plugin code runs).
    std::atomic<std::uint32_t> task_kind_mask{FOGRE_TASK_KIND_BIT_OBSERVATION};

    void shutdown_current() noexcept
    {
        if (adapter != nullptr && initialized && !shutdown_called) {
            shutdown_called = true;
            adapter->on_shutdown();
        }
    }

    ~Impl()
    {
        shutdown_current();
        adapter.reset();
        library.reset();
    }
};

DynamicAlgorithm::DynamicAlgorithm(std::filesystem::path library_path)
    : impl_(std::make_unique<Impl>())
{
    LoadedPlugin loaded = load_plugin(library_path);
    impl_->path = std::move(library_path);
    impl_->library = std::move(loaded.library);
    impl_->adapter = std::move(loaded.adapter);
    impl_->task_kind_mask.store(adapter_task_mask(*impl_->adapter), std::memory_order_release);
}

DynamicAlgorithm::~DynamicAlgorithm() = default;

auto DynamicAlgorithm::on_init() -> AlgorithmStatus
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->adapter == nullptr) {
        return AlgorithmStatus::kError;
    }
    const AlgorithmStatus status = impl_->adapter->on_init();
    impl_->initialized = status == AlgorithmStatus::kOk;
    impl_->shutdown_called = false;
    return status;
}

auto DynamicAlgorithm::on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
    -> AlgorithmResult
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->adapter == nullptr) {
        AlgorithmResult result;
        result.status = AlgorithmStatus::kError;
        result.debug.texts.push_back("no algorithm plugin loaded");
        return result;
    }
    return impl_->adapter->on_step(observation, sim_time_ns);
}

auto DynamicAlgorithm::on_reset() -> void
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->adapter != nullptr) {
        impl_->adapter->on_reset();
    }
}

auto DynamicAlgorithm::on_shutdown() -> void
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->adapter != nullptr && !impl_->shutdown_called) {
        impl_->shutdown_called = true;
        impl_->adapter->on_shutdown();
    }
}

auto DynamicAlgorithm::accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool
{
    const std::uint32_t bit = task_kind_bit(kind);
    if (bit == 0U) {
        return false;
    }
    const std::uint32_t mask = impl_->task_kind_mask.load(std::memory_order_acquire);
    return (mask & bit) != 0U;
}

auto DynamicAlgorithm::reload(std::filesystem::path const& library_path) -> bool
{
    try {
        LoadedPlugin candidate = load_plugin(library_path);
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->initialized) {
            if (candidate.adapter->on_init() != AlgorithmStatus::kOk) {
                return false;
            }
        }

        if (impl_->adapter != nullptr && impl_->initialized && !impl_->shutdown_called) {
            impl_->shutdown_called = true;
            impl_->adapter->on_shutdown();
        }
        impl_->adapter.reset();
        impl_->library.reset();
        impl_->library = std::move(candidate.library);
        impl_->adapter = std::move(candidate.adapter);
        impl_->path = library_path;
        impl_->shutdown_called = false;
        impl_->task_kind_mask.store(adapter_task_mask(*impl_->adapter), std::memory_order_release);
        return true;
    } catch (...) {
        return false;
    }
}

auto DynamicAlgorithm::library_path() const -> std::filesystem::path
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->path;
}

}  // namespace fogrescue::core
