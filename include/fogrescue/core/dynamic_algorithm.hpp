#pragma once

#include <filesystem>
#include <memory>

#include "fogrescue/core/runtime.hpp"

namespace fogrescue::core {

/// Loads an external algorithm shared library implementing the C ABI v1/v2/v3
/// plugin entry point (prefers v3, then v2, then v1) and exposes it as an
/// IAlgorithm. v3 plugins may additionally opt into decision/control/emergency
/// task kinds via their accepted_task_kinds bitmask; v1/v2 remain observation-only.
/// The library stays loaded for the lifetime of this object and its adapters.
class DynamicAlgorithm : public IAlgorithm
{
   public:
    explicit DynamicAlgorithm(std::filesystem::path library_path);
    ~DynamicAlgorithm() override;

    DynamicAlgorithm(DynamicAlgorithm const&) = delete;
    auto operator=(DynamicAlgorithm const&) -> DynamicAlgorithm& = delete;

    auto on_init() -> AlgorithmStatus override;
    auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
        -> AlgorithmResult override;
    auto on_reset() -> void override;
    auto on_shutdown() -> void override;
    auto accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool override;

    /// Loads a new plugin build, initializes it if this algorithm was already
    /// initialized, and atomically replaces the previous plugin (shutting the old
    /// one down). Returns false and keeps the current plugin untouched if loading,
    /// ABI validation or initialization of the new library fails.
    /// Thread-safe with respect to on_step calls from an async worker: reload waits
    /// for any in-flight plugin call and never unloads a library in use. For runtime
    /// determinism, callers should still pause the runtime before reloading.
    auto reload(std::filesystem::path const& library_path) -> bool;

    /// Returns a copy of the current library path (safe under concurrent reload).
    auto library_path() const -> std::filesystem::path;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace fogrescue::core
