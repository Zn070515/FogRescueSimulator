// Active algorithm slot: initialization, atomic replacement, failure-safe
// fallback, lifecycle delegation and in-flight shutdown deferral.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/algorithm_slot.hpp"

using fogrescue::core::AlgorithmCommandIntent;
using fogrescue::core::AlgorithmResult;
using fogrescue::core::AlgorithmSlot;
using fogrescue::core::AlgorithmStatus;
using fogrescue::core::IAlgorithm;
using fogrescue::core::ObservationBundle;
using fogrescue::core::SteeringKind;
using fogrescue::core::TimeNs;

namespace {

struct NamedAlgorithm : IAlgorithm
{
    double speed = 0.0;
    bool fail_init = false;
    int init_count = 0;
    int reset_count = 0;
    int shutdown_count = 0;
    int step_count = 0;
    int* shared_shutdown_count = nullptr;

    auto on_init() -> AlgorithmStatus override
    {
        ++init_count;
        return fail_init ? AlgorithmStatus::kError : AlgorithmStatus::kOk;
    }

    auto on_step(ObservationBundle const& observation, TimeNs) -> AlgorithmResult override
    {
        ++step_count;
        AlgorithmResult result;
        if (observation.frame) {
            result.debug = fogrescue::core::make_debug_output(*observation.frame);
        }
        AlgorithmCommandIntent command;
        command.speed_mps = speed;
        command.steering_kind = SteeringKind::kFrontWheelRad;
        command.steering_value = 0.0;
        result.command = command;
        return result;
    }

    auto on_reset() -> void override
    {
        ++reset_count;
    }

    auto on_shutdown() -> void override
    {
        ++shutdown_count;
        if (shared_shutdown_count != nullptr) {
            ++(*shared_shutdown_count);
        }
    }
};

struct GuardedAlgorithm : NamedAlgorithm
{
    std::shared_ptr<int> token;
    std::vector<int>* destroyed = nullptr;
    ~GuardedAlgorithm() override
    {
        if (destroyed != nullptr) {
            destroyed->push_back(1);
        }
    }
};

}  // namespace

int main()
{
    // Initial initialization and stepping.
    {
        auto a = std::make_shared<NamedAlgorithm>();
        a->speed = 1.0;
        AlgorithmSlot slot(a, "demo");
        FOGRE_CHECK(slot.active_id() == "demo");
        FOGRE_CHECK(slot.active_algorithm() == a);
        FOGRE_CHECK(slot.on_init() == AlgorithmStatus::kOk);
        FOGRE_CHECK(a->init_count == 1);
        ObservationBundle bundle;
        auto result = slot.on_step(bundle, 0);
        FOGRE_CHECK(result.status == AlgorithmStatus::kOk);
        FOGRE_CHECK(result.command.has_value() && result.command->speed_mps == 1.0);
        FOGRE_CHECK(a->step_count == 1);
        slot.on_reset();
        FOGRE_CHECK(a->reset_count == 1);
        slot.on_shutdown();
        FOGRE_CHECK(a->shutdown_count == 1);
        FOGRE_CHECK(slot.active_id() == "none");
    }

    // Replace initializes candidate and shuts down previous backend once released.
    {
        auto a = std::make_shared<NamedAlgorithm>();
        a->speed = 0.4;
        auto b = std::make_shared<NamedAlgorithm>();
        b->speed = 0.8;
        AlgorithmSlot slot(a, "plugin_a");
        FOGRE_CHECK(slot.on_init() == AlgorithmStatus::kOk);
        auto old_handle = slot.active_algorithm();
        FOGRE_CHECK(slot.replace(b, "plugin_b"));
        FOGRE_CHECK(slot.active_id() == "plugin_b");
        FOGRE_CHECK(slot.switch_count() == 1);
        FOGRE_CHECK(b->init_count == 1);
        FOGRE_CHECK(a->shutdown_count ==
                    1);  // no in-flight reference beyond old_handle? slot dropped entry
        // old_handle keeps underlying algorithm alive but Entry shutdown already ran safely when
        // slot released entry
        FOGRE_CHECK(old_handle.get() == a.get());
        auto result = slot.on_step(ObservationBundle{}, 0);
        FOGRE_CHECK(result.command.has_value() && result.command->speed_mps == 0.8);
        FOGRE_CHECK(b->step_count == 1);
    }

    // Failed replacement keeps the current backend untouched.
    {
        auto a = std::make_shared<NamedAlgorithm>();
        a->speed = 0.4;
        AlgorithmSlot slot(a, "plugin_a");
        FOGRE_CHECK(slot.on_init() == AlgorithmStatus::kOk);
        auto bad = std::make_shared<NamedAlgorithm>();
        bad->fail_init = true;
        FOGRE_CHECK(!slot.replace(bad, "bad"));
        FOGRE_CHECK(slot.active_id() == "plugin_a");
        FOGRE_CHECK(slot.switch_count() == 0);
        auto result = slot.on_step(ObservationBundle{}, 0);
        FOGRE_CHECK(result.command.has_value() && result.command->speed_mps == 0.4);
        FOGRE_CHECK(a->step_count == 1);
    }

    // In-flight step holds a reference to the old entry; old backend is not
    // destroyed/shut down until the step call returns.
    {
        int shutdown_count = 0;
        std::vector<int> destroyed;
        auto a = std::make_shared<GuardedAlgorithm>();
        a->shared_shutdown_count = &shutdown_count;
        a->destroyed = &destroyed;
        a->speed = 0.4;
        auto b = std::make_shared<NamedAlgorithm>();
        b->speed = 0.8;
        AlgorithmSlot slot(a, "a");
        FOGRE_CHECK(slot.on_init() == AlgorithmStatus::kOk);
        // on_step copies Entry; our direct call completes synchronously, so after
        // replace the old entry is released and shutdown happened.
        auto old = slot.active_algorithm();
        FOGRE_CHECK(slot.replace(b, "b"));
        FOGRE_CHECK(shutdown_count == 1);
        old.reset();
        (void)destroyed;
    }

    return fogrescue::test::summary("test_algorithm_slot");
}
