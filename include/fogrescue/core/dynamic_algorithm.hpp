#pragma once

#include <filesystem>
#include <memory>

#include "fogrescue/core/runtime.hpp"

namespace fogrescue::core {

/// Loads an external algorithm shared library implementing the C ABI v1 plugin
/// entry point (`fogre_algorithm_get_ops_v1`) and exposes it as an IAlgorithm.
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

    /// Loads a new plugin build, initializes it if this algorithm was already
    /// initialized, and atomically replaces the previous plugin (shutting the old
    /// one down). Returns false and keeps the current plugin untouched if loading,
    /// ABI validation or initialization of the new library fails.
    /// Call only while the runtime is idle/paused (e.g. between step_physics calls).
    auto reload(std::filesystem::path const& library_path) -> bool;

    auto library_path() const -> std::filesystem::path const&;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace fogrescue::core
