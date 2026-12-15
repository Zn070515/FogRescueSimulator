#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

class ExperimentLogError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

/// One recorded experiment event in strict recording order.
struct ExperimentEvent
{
    std::uint64_t sequence = 0;
    TimeNs sim_time_ns = 0;
    std::uint64_t session_generation = 0;
    std::string kind;
    std::string payload_json;  // JSON value, usually an object
};

enum class ExperimentLogOverflow : std::uint8_t {
    /// Keep the oldest events and drop newly arriving events once full.
    kDropNew = 1,
    /// Keep the newest events by evicting the oldest event once full (ring-buffer
    /// behavior for long-running interactive workbench sessions).
    kDropOldest = 2,
};

struct ExperimentRecorderConfig
{
    /// Bounded event log capacity. Overflow behavior is selected by `overflow`.
    std::size_t max_events = 4096;
    ExperimentLogOverflow overflow = ExperimentLogOverflow::kDropNew;
};

/// Bounded in-memory experiment event recorder with JSON/CSV export.
/// Metadata is a JSON value (object recommended) describing scenario/config/seed/
/// algorithm/model/build. Event payloads must be valid JSON so exports stay valid.
class ExperimentRecorder
{
   public:
    ExperimentRecorder(ExperimentRecorderConfig config, std::string metadata_json);

    /// Records one event and returns its monotonic sequence number, or 0 when
    /// the event was dropped under the configured overflow policy.
    auto record(TimeNs sim_time_ns, std::string kind, std::string payload_json,
                std::uint64_t session_generation = 0) -> std::uint64_t;

    auto events() const noexcept -> std::vector<ExperimentEvent> const&;
    auto dropped_events() const noexcept -> std::uint64_t;
    auto metadata_json() const noexcept -> std::string const&;
    auto config() const noexcept -> ExperimentRecorderConfig const&;

    /// Updates the active/final manifest; per-generation initial manifests are
    /// immutable and never overwritten (FRS-41 identity epochs).
    void update_metadata(std::string metadata_json, std::uint64_t generation = 0);
    /// Records an immutable initial manifest snapshot for a session generation.
    void set_generation_manifest(std::uint64_t generation, std::string metadata_json);
    auto generation_manifests() const noexcept -> std::map<std::uint64_t, std::string> const&;
    /// Updates an existing retained event payload (frame-store final receipts).
    auto update_event_payload(std::uint64_t sequence, std::string payload_json) -> bool;
    /// Export integrity summary embedded as top-level "integrity" in JSON.
    void set_integrity(std::string integrity_json);
    auto integrity_json() const noexcept -> std::string const&;

    auto export_json(int indent = 2) const -> std::string;
    auto export_csv() const -> std::string;
    void save_json(std::filesystem::path const& path, int indent = 2) const;
    void save_csv(std::filesystem::path const& path) const;

   private:
    ExperimentRecorderConfig config_;
    std::string metadata_json_;
    std::map<std::uint64_t, std::string> generation_manifests_;
    std::string integrity_json_;
    std::vector<ExperimentEvent> events_;
    std::uint64_t dropped_events_ = 0;
};

/// Parsed experiment log for replay/inspection.
struct ExperimentLog
{
    int schema_version = 1;
    std::string metadata_json;
    std::uint64_t dropped_events = 0;
    std::vector<ExperimentEvent> events;
    /// Generation-indexed manifest snapshots (FRS-41; absent in legacy logs).
    std::map<std::uint64_t, std::string> generation_manifests;
    /// Optional export integrity summary (FRS-57/FRS-58).
    std::string integrity_json;
};

/// Parses and validates an experiment log JSON document. Throws ExperimentLogError
/// with field context for malformed JSON, unknown/missing fields or invalid values.
auto load_experiment_log_from_json(std::string_view json_text) -> ExperimentLog;
auto load_experiment_log_from_file(std::filesystem::path const& path) -> ExperimentLog;

/// Sequential replay cursor preserving recorded event order (A13).
class ExperimentReplay
{
   public:
    explicit ExperimentReplay(ExperimentLog log);

    auto log() const noexcept -> ExperimentLog const&;
    auto remaining() const noexcept -> std::size_t;
    auto current_index() const noexcept -> std::size_t;
    auto next_time_ns() const noexcept -> std::optional<TimeNs>;

    /// Pops the next recorded event regardless of timestamp.
    auto pop_next() -> std::optional<ExperimentEvent>;

    /// Pops leading events with sim_time_ns <= sim_time_ns, preserving stored order.
    /// For logs spanning a reset (simulation time rewinds), use pop_next().
    auto pop_until(TimeNs target_ns) -> std::vector<ExperimentEvent>;

    /// Rewinds the replay cursor to the first event.
    void reset() noexcept;

    /// Returns a replay cursor filtered to one session generation. Session
    /// simulation time is per-generation; global record order remains available
    /// through the original log/replay.
    auto for_generation(std::uint64_t generation) const -> ExperimentReplay;

   private:
    ExperimentLog log_;
    std::size_t index_ = 0;
};

auto base64_encode(std::span<const std::uint8_t> bytes) -> std::string;
auto base64_decode(std::string_view text) -> std::vector<std::uint8_t>;

}  // namespace fogrescue::core
