#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include "fogrescue/core/runtime.hpp"

namespace fogrescue::core {

/// Thread-safe swappable active-algorithm slot implementing IAlgorithm.
/// Delegates lifecycle/step calls to the current backend; replace() initializes
/// the candidate before atomically swapping, keeps the previous backend on
/// initialization failure, and defers old-backend shutdown until no in-flight
/// on_step/on_reset call still references it.
class AlgorithmSlot : public IAlgorithm
{
   public:
    AlgorithmSlot(std::shared_ptr<IAlgorithm> initial, std::string active_id);
    ~AlgorithmSlot() override;

    AlgorithmSlot(AlgorithmSlot const&) = delete;
    auto operator=(AlgorithmSlot const&) -> AlgorithmSlot& = delete;

    auto on_init() -> AlgorithmStatus override;
    auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
        -> AlgorithmResult override;
    auto on_reset() -> void override;
    auto on_shutdown() -> void override;
    auto accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool override;

    /// Replaces the active backend after initializing the candidate. Returns
    /// false (and keeps the current backend active) if initialization fails.
    auto replace(std::shared_ptr<IAlgorithm> replacement, std::string replacement_id) -> bool;

    auto active_id() const -> std::string;
    auto active_algorithm() const -> std::shared_ptr<IAlgorithm>;
    auto switch_count() const noexcept -> std::uint64_t;

   private:
    void shutdown_active() noexcept;
    struct Entry
    {
        std::shared_ptr<IAlgorithm> algorithm;
        std::string id;
        bool initialized = false;
        ~Entry();
    };

    mutable std::mutex mutex_;
    std::shared_ptr<Entry> current_;
    std::uint64_t switch_count_ = 0;
};

}  // namespace fogrescue::core
