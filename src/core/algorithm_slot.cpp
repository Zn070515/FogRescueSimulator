#include "fogrescue/core/algorithm_slot.hpp"

#include <exception>
#include <stdexcept>
#include <utility>

namespace fogrescue::core {

AlgorithmSlot::Entry::~Entry()
{
    if (algorithm && initialized) {
        initialized = false;
        try {
            algorithm->on_shutdown();
        } catch (...) {
            // Entry destruction must not propagate algorithm exceptions.
        }
    }
}

AlgorithmSlot::AlgorithmSlot(std::shared_ptr<IAlgorithm> initial, std::string active_id)
{
    if (!initial) {
        throw std::invalid_argument("AlgorithmSlot requires a non-null initial algorithm");
    }
    auto entry = std::make_shared<Entry>();
    entry->algorithm = std::move(initial);
    entry->id = std::move(active_id);
    current_ = std::move(entry);
}

AlgorithmSlot::~AlgorithmSlot()
{
    shutdown_active();
}

auto AlgorithmSlot::on_init() -> AlgorithmStatus
{
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entry = current_;
    }
    if (!entry || !entry->algorithm) {
        return AlgorithmStatus::kError;
    }
    const AlgorithmStatus status = entry->algorithm->on_init();
    entry->initialized = status == AlgorithmStatus::kOk;
    return status;
}

auto AlgorithmSlot::on_step(ObservationBundle const& observation, TimeNs sim_time_ns)
    -> AlgorithmResult
{
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entry = current_;
    }
    if (!entry || !entry->algorithm) {
        AlgorithmResult result;
        result.status = AlgorithmStatus::kError;
        result.debug.texts.push_back("no active algorithm in slot");
        return result;
    }
    return entry->algorithm->on_step(observation, sim_time_ns);
}

auto AlgorithmSlot::on_reset() -> void
{
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entry = current_;
    }
    if (entry && entry->algorithm) {
        entry->algorithm->on_reset();
    }
}

auto AlgorithmSlot::on_shutdown() -> void
{
    shutdown_active();
}

auto AlgorithmSlot::accepts_task_kind(AlgorithmTaskKind kind) const noexcept -> bool
{
    try {
        std::shared_ptr<Entry> entry;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            entry = current_;
        }
        return entry && entry->algorithm && entry->algorithm->accepts_task_kind(kind);
    } catch (...) {
        return false;
    }
}

void AlgorithmSlot::shutdown_active() noexcept
{
    try {
        std::shared_ptr<Entry> entry;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            entry = std::move(current_);
        }
        if (entry && entry->algorithm && entry->initialized) {
            entry->initialized = false;
            try {
                entry->algorithm->on_shutdown();
            } catch (...) {
                // Shutdown must not propagate exceptions.
            }
        }
    } catch (...) {
        // Mutex acquisition failure cannot be recovered from in a destructor path.
    }
}

auto AlgorithmSlot::replace(std::shared_ptr<IAlgorithm> replacement, std::string replacement_id)
    -> bool
{
    if (!replacement) {
        return false;
    }
    auto candidate = std::make_shared<Entry>();
    candidate->algorithm = std::move(replacement);
    candidate->id = std::move(replacement_id);
    AlgorithmStatus status = AlgorithmStatus::kError;
    try {
        status = candidate->algorithm->on_init();
    } catch (...) {
        status = AlgorithmStatus::kError;
    }
    if (status != AlgorithmStatus::kOk) {
        candidate->initialized = false;
        try {
            candidate->algorithm->on_shutdown();
        } catch (...) {
        }
        return false;
    }
    candidate->initialized = true;
    std::shared_ptr<Entry> previous;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        previous = std::move(current_);
        current_ = std::move(candidate);
        ++switch_count_;
    }
    // previous Entry shuts down its backend in its destructor once no in-flight
    // entry reference (copied by on_step/on_reset) remains alive.
    return true;
}

auto AlgorithmSlot::active_id() const -> std::string
{
    std::lock_guard<std::mutex> lock(mutex_);
    return current_ ? current_->id : std::string("none");
}

auto AlgorithmSlot::active_algorithm() const -> std::shared_ptr<IAlgorithm>
{
    std::lock_guard<std::mutex> lock(mutex_);
    return current_ ? current_->algorithm : nullptr;
}

auto AlgorithmSlot::switch_count() const noexcept -> std::uint64_t
{
    std::lock_guard<std::mutex> lock(mutex_);
    return switch_count_;
}

}  // namespace fogrescue::core
