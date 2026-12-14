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

    auto on_init() -> AlgorithmStatus override;
    auto on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
        -> AlgorithmResult override;
    auto on_reset() -> void override;
    auto on_shutdown() -> void override;

    auto ops() const noexcept -> fogre_algorithm_ops_t const&;

   private:
    fogre_algorithm_ops_t ops_{};
};

}  // namespace fogrescue::core
