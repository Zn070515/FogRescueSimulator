#pragma once

#include <stdexcept>

#include "fogrescue/c_api/fogrescue_algorithm.h"
#include "fogrescue/core/runtime.hpp"

namespace fogrescue::core {

/// Adapts a C ABI algorithm callback table to the in-process IAlgorithm interface.
/// The adapter validates ABI version/struct size/callbacks and translates
/// ObservationBundle <-> observation view, command and debug sink.
class CAlgorithmAdapter : public IAlgorithm
{
   public:
    explicit CAlgorithmAdapter(fogre_algorithm_ops_t ops);
    explicit CAlgorithmAdapter(fogre_algorithm_ops_v2_t ops);
    explicit CAlgorithmAdapter(fogre_algorithm_ops_v3_t ops);

    auto on_init() -> AlgorithmStatus override;
    auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
        -> AlgorithmResult override;
    auto on_reset() -> void override;
    auto on_shutdown() -> void override;
    auto accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool override;

    auto ops() const noexcept -> fogre_algorithm_ops_t const&;
    auto ops_v2() const noexcept -> fogre_algorithm_ops_v2_t const&;
    auto ops_v3() const noexcept -> fogre_algorithm_ops_v3_t const&;
    auto is_v2() const noexcept -> bool;
    auto is_v3() const noexcept -> bool;

   private:
    bool is_v2_ = false;
    bool is_v3_ = false;
    fogre_algorithm_ops_t ops_{};
    fogre_algorithm_ops_v2_t ops_v2_{};
    fogre_algorithm_ops_v3_t ops_v3_{};
};

}  // namespace fogrescue::core
