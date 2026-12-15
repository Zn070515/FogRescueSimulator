#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "fogrescue/core/frame_codec.hpp"
#include "fogrescue/core/observation.hpp"
#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

/// Default sidecar frame-store filename written next to an experiment JSON log.
inline constexpr char const* kFrameStoreDefaultFileName = "experiment.frames.bin";
/// Current writer version (v3 adds inter-frame P-record references; v2 added
/// per-record lossless codec metadata; reader still accepts legacy v1/v2 files).
inline constexpr std::uint32_t kFrameStoreFormatVersion = 3U;
inline constexpr std::uint32_t kFrameStoreFormatVersionV2 = 2U;
inline constexpr std::uint32_t kFrameStoreFormatVersionV1 = 1U;

class FrameStoreError : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

enum class FrameStoreOverflow : std::uint8_t {
    /// Stop accepting frames once the configured byte budget is exhausted.
    kDropNew = 1,
    /// Evict oldest active records by compacting the file to stay in budget.
    kDropOldest = 2,
};

enum class FrameStoreCompression : std::uint8_t {
    /// Store raw pixel payloads (no compression; still FGFS v3 framing).
    kRawOnly = 1,
    /// Intra-frame FRSQ only (self-contained keyframe per frame).
    kAutoFrsq = 2,
    /// Inter-frame FRSQ P-records when they beat intra FRSQ, with periodic
    /// intra keyframes (max_inter_frames) and raw fallback.
    kAutoFrsqInter = 3,
};

struct FrameStoreConfig
{
    /// Sidecar file path. Empty path disables the store.
    std::filesystem::path path;
    /// Hard upper bound for the sidecar file size in bytes (including headers).
    std::uint64_t max_bytes = 256ULL * 1024ULL * 1024ULL;
    FrameStoreOverflow overflow = FrameStoreOverflow::kDropOldest;
    FrameStoreCompression compression = FrameStoreCompression::kAutoFrsqInter;
    /// Maximum consecutive inter-frame records before forcing an intra keyframe
    /// (0 disables inter prediction even in kAutoFrsqInter mode).
    std::uint32_t max_inter_frames = 30U;
};

enum class FrameStoreStoreStatus : std::uint8_t {
    kStored = 1,
    kDisabled = 2,
    kDroppedBudget = 3,
    kDroppedIo = 4,
};

/// Reference recorded into an observation event payload. Lookup in the sidecar
/// is by `record_index`; offsets may change after bounded-store compaction.
struct FrameStoreRecordRef
{
    std::string file;
    std::uint64_t record_index = 0;
    std::uint64_t payload_bytes = 0;
    std::uint32_t crc32 = 0;
};

struct FrameStoreStoreResult
{
    FrameStoreStoreStatus status = FrameStoreStoreStatus::kDisabled;
    FrameStoreRecordRef ref{};
};

struct FrameStoreStats
{
    bool enabled = false;
    bool healthy = true;
    std::uint64_t frames_stored = 0;
    std::uint64_t frames_dropped_budget = 0;
    std::uint64_t frames_dropped_io = 0;
    std::uint64_t frames_evicted = 0;
    /// Frames stored with FRSQ intra or inter codec (cumulative).
    std::uint64_t frames_compressed = 0;
    /// Frames stored as inter-frame P-records (subset of frames_compressed).
    std::uint64_t frames_inter = 0;
    /// Raw (logical) pixel bytes stored (cumulative).
    std::uint64_t payload_bytes_written = 0;
    /// Encoded bytes actually written to disk payloads (cumulative; <= raw).
    std::uint64_t stored_payload_bytes_written = 0;
    std::uint64_t current_bytes = 0;
    std::uint64_t max_bytes = 0;
    std::uint64_t active_records = 0;
    std::string file;
    std::string error;
};

struct FrameStoreRecordInfo
{
    std::uint64_t record_index = 0;
    std::uint64_t frame_id = 0;
    std::uint64_t session_generation = 0;
    TimeNs capture_time_ns = 0;
    TimeNs delivery_time_ns = 0;
    int width = 0;
    int height = 0;
    PixelFormat pixel_format = PixelFormat::kRgb8;
    std::uint32_t channels = 0;
    std::uint32_t stride = 0;
    /// File offset of the stored (possibly compressed) payload bytes.
    std::uint64_t payload_offset = 0;
    /// Raw logical pixel byte size (uncompressed; matches frame byte_size).
    std::uint64_t payload_bytes = 0;
    /// CRC-32 of the raw logical pixel bytes (reference compatibility).
    std::uint32_t payload_crc32 = 0;
    /// Stored codec/bytes/CRC on disk (v2/v3; legacy v1 records are raw).
    /// kFrsqInter records reference the immediately preceding record in this file.
    FrameCodec codec = FrameCodec::kRaw;
    std::uint64_t stored_bytes = 0;
    std::uint32_t stored_crc32 = 0;
};

/// Standard IEEE CRC-32 used to detect sidecar record corruption.
auto frame_store_crc32(std::span<const std::uint8_t> bytes) noexcept -> std::uint32_t;

/// Append-only binary frame store with bounded size ("FGFS" v3 sidecar).
/// Events remain in the JSON experiment log; pixel payloads live in this
/// sidecar so long recordings do not inflate JSON via Base64. v3 records carry
/// a per-record codec (raw, FRSQ intra, or FRSQ inter referencing the previous
/// record); writes are flushed per frame and IO failures are surfaced via stats
/// rather than throwing from the runtime callback path.
class ExperimentFrameStore
{
   public:
    explicit ExperimentFrameStore(FrameStoreConfig config);
    ~ExperimentFrameStore();

    ExperimentFrameStore(ExperimentFrameStore const&) = delete;
    auto operator=(ExperimentFrameStore const&) -> ExperimentFrameStore& = delete;

    auto config() const noexcept -> FrameStoreConfig const&;
    auto enabled() const noexcept -> bool;
    auto healthy() const noexcept -> bool;
    auto file_name() const -> std::string;
    auto store(Frame const& frame) -> FrameStoreStoreResult;
    auto flush() -> bool;
    void close() noexcept;
    auto stats() const noexcept -> FrameStoreStats const&;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Strict reader/index for FGFS v1/v2/v3 sidecar files. Scans and validates
/// record headers on construction, builds an index by monotonic record_index
/// and verifies stored/raw CRC-32 (decompressing FRSQ intra/inter records and
/// resolving inter-frame reference chains) when a frame loads.
class FrameStoreReader
{
   public:
    explicit FrameStoreReader(std::filesystem::path path,
                              std::size_t max_record_bytes = 64ULL * 1024ULL * 1024ULL);
    ~FrameStoreReader();

    FrameStoreReader(FrameStoreReader const&) = delete;
    auto operator=(FrameStoreReader const&) -> FrameStoreReader& = delete;

    auto path() const noexcept -> std::filesystem::path const&;
    auto file_name() const -> std::string;
    auto records() const noexcept -> std::vector<FrameStoreRecordInfo> const&;
    auto find_record(std::uint64_t record_index) const noexcept -> FrameStoreRecordInfo const*;
    auto read_payload(FrameStoreRecordInfo const& record) const -> std::vector<std::uint8_t>;
    auto record_count() const noexcept -> std::size_t;
    auto file_size() const noexcept -> std::uint64_t;

   private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace fogrescue::core
