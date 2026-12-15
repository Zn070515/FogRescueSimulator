#pragma once

#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "fogrescue/core/observation.hpp"

namespace fogrescue::workbench_ui {

/// Latest-wins background task runner shared by the workbench workspaces.
///
/// One job is pending at most; submitting a newer frame replaces the pending
/// job while the in-flight task finishes normally. Results are collected by
/// the owning UI thread through take_completed(), so user inference code never
/// runs on the rendering/main thread. The task callback must catch exceptions
/// and must not touch UI-owned mutable state.
template <typename Result>
class LatestWinsTaskRunner
{
   public:
    using Task = std::function<Result(core::Frame const&)>;

    struct SubmitOutcome
    {
        bool accepted = false;
        bool replaced = false;
    };

    struct Status
    {
        bool pending = false;
        bool in_flight = false;
        std::uint64_t submitted_count = 0;
        std::uint64_t replaced_count = 0;
        std::uint64_t completed_count = 0;
    };

    explicit LatestWinsTaskRunner(Task task)
        : task_(std::move(task)), thread_(&LatestWinsTaskRunner::run, this)
    {
    }

    ~LatestWinsTaskRunner()
    {
        stop();
    }

    LatestWinsTaskRunner(LatestWinsTaskRunner const&) = delete;
    auto operator=(LatestWinsTaskRunner const&) -> LatestWinsTaskRunner& = delete;

    auto submit(core::Frame frame) -> SubmitOutcome
    {
        bool replaced = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) {
                return SubmitOutcome{false, false};
            }
            replaced = pending_.has_value();
            pending_ = std::move(frame);
            ++submitted_count_;
            if (replaced) {
                ++replaced_count_;
            }
        }
        cv_.notify_one();
        return SubmitOutcome{true, replaced};
    }

    auto status() const -> Status
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return Status{pending_.has_value(), in_flight_, submitted_count_, replaced_count_,
                      completed_count_};
    }

    auto take_completed() -> std::vector<Result>
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Result> out;
        out.swap(completed_);
        return out;
    }

    void discard_completed()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        completed_.clear();
    }

    /// Drops any pending job and blocks until an in-flight task (if any) has finished.
    void cancel_and_wait()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        pending_.reset();
        idle_cv_.wait(lock, [this] { return !in_flight_; });
    }

    /// Blocks until neither a pending nor an in-flight job exists.
    void wait_idle()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        idle_cv_.wait(lock, [this] { return !in_flight_ && !pending_.has_value(); });
    }

    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) {
                return;
            }
            stop_ = true;
            pending_.reset();
        }
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

   private:
    void run()
    {
        while (true) {
            std::optional<core::Frame> frame;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] { return stop_ || pending_.has_value(); });
                if (stop_) {
                    return;
                }
                frame = std::move(pending_);
                pending_.reset();
                in_flight_ = true;
            }

            Result result{};
            try {
                result = task_(*frame);
            } catch (std::exception const& error) {
                if constexpr (requires(Result& value) {
                                  value.ok = false;
                                  value.error = std::string();
                              }) {
                    result.ok = false;
                    try {
                        result.error = std::string("worker exception: ") + error.what();
                    } catch (...) {
                        try {
                            result.error.clear();
                        } catch (...) {
                        }
                    }
                }
            } catch (...) {
                if constexpr (requires(Result& value) {
                                  value.ok = false;
                                  value.error = std::string();
                              }) {
                    result.ok = false;
                    try {
                        result.error = "worker exception: unknown";
                    } catch (...) {
                        try {
                            result.error.clear();
                        } catch (...) {
                        }
                    }
                }
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                in_flight_ = false;
                ++completed_count_;
                if (!stop_) {
                    completed_.push_back(std::move(result));
                }
                idle_cv_.notify_all();
            }
        }
    }

    Task task_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable idle_cv_;
    std::optional<core::Frame> pending_;
    std::vector<Result> completed_;
    std::uint64_t submitted_count_ = 0;
    std::uint64_t replaced_count_ = 0;
    std::uint64_t completed_count_ = 0;
    bool in_flight_ = false;
    bool stop_ = false;
    std::thread thread_;
};

}  // namespace fogrescue::workbench_ui
