#include "fogrescue/core/runtime.hpp"

#include <exception>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {

SimulationRuntime::SimulationRuntime(RuntimeConfig config, IAlgorithm& algorithm)
    : config_(std::move(config)), algorithm_(&algorithm), session_(config_.session)
{
    if (!config_.session.scene) {
        throw std::invalid_argument("SimulationRuntime requires a non-null scene");
    }
    rebuild_io();

    try {
        const AlgorithmStatus status = algorithm_->on_init();
        if (status != AlgorithmStatus::kOk) {
            init_failed_ = true;
            record_error("algorithm init failed");
        }
    } catch (std::exception const& error) {
        init_failed_ = true;
        record_error(std::string("algorithm init exception: ") + error.what());
    } catch (...) {
        init_failed_ = true;
        record_error("algorithm init exception: unknown");
    }
}

SimulationRuntime::~SimulationRuntime()
{
    if (algorithm_ != nullptr && !shutdown_called_) {
        shutdown_called_ = true;
        try {
            algorithm_->on_shutdown();
        } catch (...) {
            // Destructors must not propagate algorithm exceptions.
        }
    }
}

auto SimulationRuntime::now_ns() const noexcept -> TimeNs
{
    return session_.now_ns();
}

auto SimulationRuntime::generation() const noexcept -> std::uint64_t
{
    return session_.generation();
}

auto SimulationRuntime::is_paused() const noexcept -> bool
{
    return session_.is_paused();
}

void SimulationRuntime::pause() noexcept
{
    session_.pause();
}

void SimulationRuntime::resume() noexcept
{
    session_.resume();
}

auto SimulationRuntime::current_snapshot() const noexcept -> WorldSnapshot
{
    return session_.current_snapshot();
}

auto SimulationRuntime::is_healthy() const noexcept -> bool
{
    return !init_failed_;
}

auto SimulationRuntime::error_count() const noexcept -> std::size_t
{
    return errors_.size();
}

auto SimulationRuntime::last_error() const -> std::string
{
    if (errors_.empty()) {
        return {};
    }
    return errors_.back();
}

auto SimulationRuntime::submit_frame(Frame const& frame) -> FrameSubmissionResult
{
    return observation_pipeline_->submit(frame, session_.generation());
}

auto SimulationRuntime::step_physics() -> bool
{
    if (!session_.step_physics()) {
        return false;
    }

    const TimeNs now = session_.now_ns();
    const std::uint64_t generation = session_.generation();
    auto delivered = observation_pipeline_->poll_delivered(now, generation);
    for (auto& observation : delivered) {
        delivered_observations_.push_back(observation);
        if (init_failed_) {
            continue;
        }

        ObservationBundle bundle;
        bundle.session_generation = generation;
        bundle.frame = observation.frame;

        const std::size_t errors_before = errors_.size();
        AlgorithmResult result;
        try {
            result = algorithm_->on_step(bundle, now);
        } catch (std::exception const& error) {
            result = AlgorithmResult{};
            result.status = AlgorithmStatus::kError;
            result.debug = make_debug_output(observation.frame);
            result.debug.texts.push_back(std::string("algorithm exception: ") + error.what());
            record_error(result.debug.texts.back());
        } catch (...) {
            result = AlgorithmResult{};
            result.status = AlgorithmStatus::kError;
            result.debug = make_debug_output(observation.frame);
            result.debug.texts.push_back("algorithm exception: unknown");
            record_error("algorithm exception: unknown");
        }

        if (result.status == AlgorithmStatus::kOk) {
            debug_outputs_.push_back(result.debug);
            if (result.command) {
                submit_command(*result.command, now);
            }
        } else {
            if (errors_.size() == errors_before) {
                record_error("algorithm returned error status");
            }
            debug_outputs_.push_back(result.debug);
        }
    }

    auto effective = command_channel_->collect_effective(now);
    for (auto& command : effective) {
        effective_commands_.push_back(std::move(command));
    }
    return true;
}

auto SimulationRuntime::advance_to(TimeNs target_ns) -> std::int64_t
{
    if (is_paused() || target_ns <= session_.now_ns()) {
        return 0;
    }
    std::int64_t steps = 0;
    const DurationNs step_ns = config_.session.physics_step_ns;
    while (target_ns - session_.now_ns() >= step_ns) {
        if (!step_physics()) {
            break;
        }
        ++steps;
    }
    return steps;
}

void SimulationRuntime::reset(TimeNs start_ns)
{
    if (algorithm_ != nullptr && !shutdown_called_) {
        try {
            algorithm_->on_reset();
        } catch (std::exception const& error) {
            record_error(std::string("algorithm reset exception: ") + error.what());
        } catch (...) {
            record_error("algorithm reset exception: unknown");
        }
    }

    // Release IO objects before resetting session RNG streams so no dangling
    // stream references remain alive during teardown.
    observation_pipeline_.reset();
    command_channel_.reset();
    session_.reset(start_ns);
    rebuild_io();
    delivered_observations_.clear();
    debug_outputs_.clear();
    effective_commands_.clear();
    submitted_command_count_ = 0;
    next_command_sequence_ = 1;
}

auto SimulationRuntime::delivered_observations() const noexcept
    -> std::vector<DeliveredObservation> const&
{
    return delivered_observations_;
}

auto SimulationRuntime::debug_outputs() const noexcept -> std::vector<DebugOutput> const&
{
    return debug_outputs_;
}

auto SimulationRuntime::effective_commands() const noexcept -> std::vector<AppliedCommand> const&
{
    return effective_commands_;
}

auto SimulationRuntime::submitted_command_count() const noexcept -> std::uint64_t
{
    return submitted_command_count_;
}

void SimulationRuntime::rebuild_io()
{
    observation_pipeline_ = std::make_unique<ObservationPipeline>(
        config_.observation, session_.random_stream("observation_jitter"));
    command_channel_ = std::make_unique<CommandChannel>(
        config_.command, session_.random_stream("command_jitter"),
        session_.random_stream("speed_noise"), session_.random_stream("steering_noise"));
}

void SimulationRuntime::submit_command(AlgorithmCommandIntent const& intent, TimeNs issued_time_ns)
{
    ControlCommandDraft draft;
    draft.speed_mps = intent.speed_mps;
    draft.steering_kind = intent.steering_kind;
    draft.steering_value = intent.steering_value;
    draft.issued_time_ns = issued_time_ns;
    draft.sequence = next_command_sequence_++;
    draft.session_generation = session_.generation();

    const SubmissionResult result = command_channel_->submit(draft, session_.generation());
    if (result == SubmissionResult::kAccepted) {
        ++submitted_command_count_;
    }
}

void SimulationRuntime::record_error(std::string message)
{
    errors_.push_back(std::move(message));
}

}  // namespace fogrescue::core
