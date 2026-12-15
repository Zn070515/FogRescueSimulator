#include "fogrescue/core/frame_store.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

#include "fogrescue/core/file_replace.hpp"

namespace fogrescue::core {
namespace {

constexpr std::size_t kFileHeaderSize = 16U;
constexpr std::size_t kRecordHeaderSizeV1 = 88U;
constexpr std::size_t kRecordHeaderSize = 112U;  // v2 writer header size (array upper bound)
constexpr std::array<std::uint8_t, 4> kFileMagic{'F', 'G', 'F', 'S'};
constexpr std::array<std::uint8_t, 4> kRecordMagic{'F', 'R', 'E', 'C'};
constexpr std::uint64_t kMinimumBudgetBytes = kFileHeaderSize + kRecordHeaderSize + 1U;
constexpr std::size_t kMaxIndexedRecords = 2'000'000U;

void write_u32(std::array<std::uint8_t, kRecordHeaderSize>& buffer, std::size_t offset,
               std::uint32_t value) noexcept
{
    for (std::size_t i = 0; i < 4U; ++i) {
        buffer[offset + i] = static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU);
    }
}

void write_u64(std::array<std::uint8_t, kRecordHeaderSize>& buffer, std::size_t offset,
               std::uint64_t value) noexcept
{
    for (std::size_t i = 0; i < 8U; ++i) {
        buffer[offset + i] = static_cast<std::uint8_t>((value >> (8U * i)) & 0xFFU);
    }
}

auto read_u32(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept -> std::uint32_t
{
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4U; ++i) {
        value |= static_cast<std::uint32_t>(bytes[offset + i]) << (8U * i);
    }
    return value;
}

auto read_u64(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept -> std::uint64_t
{
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8U; ++i) {
        value |= static_cast<std::uint64_t>(bytes[offset + i]) << (8U * i);
    }
    return value;
}

auto pixel_format_code(PixelFormat format) noexcept -> std::int32_t
{
    return static_cast<std::int32_t>(format);
}

auto parse_pixel_format(std::int32_t code) noexcept -> PixelFormat
{
    switch (code) {
        case static_cast<std::int32_t>(PixelFormat::kRgb8):
            return PixelFormat::kRgb8;
        case static_cast<std::int32_t>(PixelFormat::kBgr8):
            return PixelFormat::kBgr8;
        case static_cast<std::int32_t>(PixelFormat::kGray8):
            return PixelFormat::kGray8;
        default:
            return static_cast<PixelFormat>(0);
    }
}

auto valid_pixel_layout(PixelFormat format, std::uint32_t channels) noexcept -> bool
{
    if (format == PixelFormat::kGray8) {
        return channels == 1U;
    }
    if (format == PixelFormat::kRgb8 || format == PixelFormat::kBgr8) {
        return channels == 3U;
    }
    return false;
}

auto make_file_header() noexcept -> std::array<std::uint8_t, kFileHeaderSize>
{
    std::array<std::uint8_t, kFileHeaderSize> header{};
    std::copy(kFileMagic.begin(), kFileMagic.end(), header.begin());
    header[4] = static_cast<std::uint8_t>(kFrameStoreFormatVersion & 0xFFU);
    header[5] = static_cast<std::uint8_t>((kFrameStoreFormatVersion >> 8U) & 0xFFU);
    header[6] = static_cast<std::uint8_t>((kFrameStoreFormatVersion >> 16U) & 0xFFU);
    header[7] = static_cast<std::uint8_t>((kFrameStoreFormatVersion >> 24U) & 0xFFU);
    const auto header_size = static_cast<std::uint32_t>(kFileHeaderSize);
    header[8] = static_cast<std::uint8_t>(header_size & 0xFFU);
    header[9] = static_cast<std::uint8_t>((header_size >> 8U) & 0xFFU);
    header[10] = static_cast<std::uint8_t>((header_size >> 16U) & 0xFFU);
    header[11] = static_cast<std::uint8_t>((header_size >> 24U) & 0xFFU);
    return header;
}

auto make_record_header(Frame const& frame, std::uint64_t record_index, std::uint32_t raw_crc32,
                        FrameCodec codec, std::uint32_t stored_crc32, std::uint64_t stored_bytes)
    -> std::array<std::uint8_t, kRecordHeaderSize>
{
    std::array<std::uint8_t, kRecordHeaderSize> header{};
    std::copy(kRecordMagic.begin(), kRecordMagic.end(), header.begin());
    write_u32(header, 4U, static_cast<std::uint32_t>(kRecordHeaderSize));
    write_u64(header, 8U, record_index);
    write_u64(header, 16U, frame.frame_id());
    write_u64(header, 24U, frame.session_generation());
    write_u64(header, 32U, static_cast<std::uint64_t>(frame.capture_time_ns()));
    write_u64(header, 40U, static_cast<std::uint64_t>(frame.delivery_time_ns()));
    write_u32(header, 48U, static_cast<std::uint32_t>(frame.width()));
    write_u32(header, 52U, static_cast<std::uint32_t>(frame.height()));
    write_u32(header, 56U, static_cast<std::uint32_t>(pixel_format_code(frame.pixel_format())));
    write_u32(header, 60U, static_cast<std::uint32_t>(frame.channels()));
    write_u32(header, 64U, static_cast<std::uint32_t>(frame.stride()));
    write_u32(header, 68U, raw_crc32);
    write_u64(header, 72U, static_cast<std::uint64_t>(frame.byte_size()));
    write_u64(header, 80U, 0U);
    // v2 extension fields (v1 headers end at 88 bytes).
    write_u32(header, 88U, static_cast<std::uint32_t>(codec));
    write_u32(header, 92U, stored_crc32);
    write_u64(header, 96U, stored_bytes);
    write_u64(header, 104U, 0U);
    return header;
}

}  // namespace

auto frame_store_crc32(std::span<const std::uint8_t> bytes) noexcept -> std::uint32_t
{
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::uint8_t byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

struct ExperimentFrameStore::Impl
{
    struct ActiveRecord
    {
        std::uint64_t record_index = 0;
        std::uint64_t offset = 0;
        std::uint64_t total_bytes = 0;
        bool independent = true;
    };

    struct QueuedJob
    {
        Frame frame;
        std::uint64_t record_index = 0;
        std::uint64_t estimated_bytes = 0;
    };

    FrameStoreConfig config;
    std::fstream file;
    bool opened = false;
    bool failed = false;
    std::string error;
    std::string file_name;
    std::uint64_t next_record_index = 0;
    std::uint64_t current_bytes = 0;
    std::deque<ActiveRecord> active;
    FrameStoreStats stats{};
    std::optional<Frame> reference_frame;
    std::uint32_t inter_chain_length = 0U;

    // Async orchestration and published stats snapshot (FRS-42).
    mutable std::recursive_mutex mutex_;
    std::condition_variable_any cv_;
    std::condition_variable_any idle_cv_;
    std::deque<QueuedJob> queue_;
    std::thread worker_;
    bool closing_ = false;
    bool working_ = false;
    std::uint64_t queued_payload_bytes_ = 0;
    std::uint64_t reserved_budget_bytes_ = 0;
    std::uint64_t accepted_in_flight_ = 0;
    std::uint64_t main_dropped_budget_ = 0;
    std::uint64_t main_dropped_io_ = 0;
    std::uint64_t main_dropped_queue_ = 0;
    bool main_failed_ = false;
    std::string main_error_;
    FrameStoreStats published_stats_{};
    std::map<std::uint64_t, FrameStoreReceipt> receipts_;
    std::vector<std::uint64_t> pending_evicted_indices_;

    explicit Impl(FrameStoreConfig input) : config(std::move(input))
    {
        stats.enabled = !config.path.empty();
        stats.max_bytes = config.max_bytes;
        stats.file = config.path.filename().string();
        file_name = stats.file;
        if (!stats.enabled) {
            publish_locked();
            return;
        }
        if (config.max_bytes < kMinimumBudgetBytes) {
            throw std::invalid_argument(
                "frame store max_bytes is too small for headers and a frame");
        }
        if (config.compression != FrameStoreCompression::kRawOnly &&
            config.compression != FrameStoreCompression::kAutoFrsq &&
            config.compression != FrameStoreCompression::kAutoFrsqInter) {
            throw std::invalid_argument("unsupported frame store compression mode");
        }
        if (config.queue_capacity == 0U) {
            throw std::invalid_argument("frame store queue_capacity must be positive");
        }
        if (config.path.has_parent_path()) {
            std::error_code dir_error;
            std::filesystem::create_directories(config.path.parent_path(), dir_error);
            if (dir_error) {
                mark_failed("failed to create frame store directory: " + dir_error.message());
                publish_locked();
                return;
            }
        }
        file.open(config.path, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        if (!file.is_open()) {
            mark_failed("failed to open frame store file for writing: " +
                        config.path.filename().string());
            publish_locked();
            return;
        }
        opened = true;
        const auto header = make_file_header();
        file.write(reinterpret_cast<char const*>(header.data()),
                   static_cast<std::streamsize>(header.size()));
        file.flush();
        if (!file) {
            mark_failed("failed to write frame store header");
            file.close();
            opened = false;
            publish_locked();
            return;
        }
        current_bytes = kFileHeaderSize;
        stats.current_bytes = current_bytes;
        publish_locked();
        if (config.async_writes && !failed) {
            worker_ = std::thread([this] { writer_loop(); });
        }
    }

    ~Impl()
    {
        close_all();
    }

    void mark_failed(std::string message)
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        failed = true;
        error = std::move(message);
        stats.healthy = false;
        stats.error = error;
    }

    void publish_locked()
    {
        published_stats_ = stats;
        published_stats_.frames_queued = accepted_in_flight_;
        published_stats_.frames_dropped_budget += main_dropped_budget_;
        published_stats_.frames_dropped_io += main_dropped_io_;
        published_stats_.frames_dropped_queue += main_dropped_queue_;
        published_stats_.healthy = !failed && !main_failed_;
        published_stats_.error = !error.empty() ? error : main_error_;
        published_stats_.current_bytes = current_bytes;
        published_stats_.active_records = static_cast<std::uint64_t>(active.size());
    }

    void record_receipt_locked(std::uint64_t record_index, FrameStoreStoreResult const& result)
    {
        FrameStoreReceipt& receipt = receipts_[record_index];
        receipt.record_index = record_index;
        switch (result.status) {
            case FrameStoreStoreStatus::kStored:
                receipt.state = FrameStoreRecordState::kCommitted;
                receipt.ref = result.ref;
                receipt.error.clear();
                break;
            case FrameStoreStoreStatus::kDroppedBudget:
                receipt.state = FrameStoreRecordState::kDroppedBudget;
                receipt.error = "frame store budget exceeded";
                break;
            case FrameStoreStoreStatus::kDroppedIo:
                receipt.state = FrameStoreRecordState::kDroppedIo;
                receipt.error = error.empty() ? "frame store I/O failure" : error;
                break;
            case FrameStoreStoreStatus::kDroppedQueue:
                receipt.state = FrameStoreRecordState::kDroppedQueue;
                receipt.error = "frame store queue full";
                break;
            default:
                receipt.state = FrameStoreRecordState::kQueued;
                break;
        }
        for (const std::uint64_t evicted_index : pending_evicted_indices_) {
            auto iter = receipts_.find(evicted_index);
            if (iter != receipts_.end()) {
                iter->second.state = FrameStoreRecordState::kEvicted;
                iter->second.error = "evicted by bounded frame store budget";
            }
        }
        pending_evicted_indices_.clear();
    }

    void writer_loop()
    {
        while (true) {
            std::optional<QueuedJob> job;
            {
                std::unique_lock<std::recursive_mutex> lock(mutex_);
                cv_.wait(lock, [this] { return closing_ || !queue_.empty(); });
                if (queue_.empty()) {
                    if (closing_) {
                        return;
                    }
                    continue;
                }
                job.emplace(std::move(queue_.front()));
                queue_.pop_front();
                queued_payload_bytes_ -= static_cast<std::uint64_t>(job->frame.byte_size());
                working_ = true;
            }

            const FrameStoreStoreResult result = store_live(job->frame, job->record_index);

            {
                std::lock_guard<std::recursive_mutex> lock(mutex_);
                reserved_budget_bytes_ = reserved_budget_bytes_ >= job->estimated_bytes
                                             ? reserved_budget_bytes_ - job->estimated_bytes
                                             : 0U;
                if (accepted_in_flight_ > 0U) {
                    --accepted_in_flight_;
                }
                record_receipt_locked(job->record_index, result);
                working_ = false;
                publish_locked();
                idle_cv_.notify_all();
            }
        }
    }

    auto validate_frame_basic(Frame const& frame, std::uint64_t& payload_bytes,
                              bool& packed_layout) const -> bool
    {
        payload_bytes = static_cast<std::uint64_t>(frame.byte_size());
        if (frame.width() <= 0 || frame.height() <= 0 || payload_bytes == 0U ||
            frame.data() == nullptr ||
            !valid_pixel_layout(frame.pixel_format(),
                                static_cast<std::uint32_t>(frame.channels())) ||
            frame.stride() < static_cast<std::size_t>(frame.width()) * frame.channels() ||
            payload_bytes != static_cast<std::uint64_t>(frame.stride()) *
                                 static_cast<std::uint64_t>(frame.height())) {
            return false;
        }
        packed_layout =
            frame.stride() == static_cast<std::size_t>(frame.width()) * frame.channels();
        return true;
    }

    auto store_public(Frame const& frame) -> FrameStoreStoreResult
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (!config.async_writes) {
            if (!stats.enabled) {
                return FrameStoreStoreResult{FrameStoreStoreStatus::kDisabled, {}};
            }
            const std::uint64_t index = next_record_index;
            const FrameStoreStoreResult result = store_live(frame, index);
            if (result.status == FrameStoreStoreStatus::kStored) {
                next_record_index = index + 1U;
                record_receipt_locked(index, result);
            } else {
                pending_evicted_indices_.clear();
            }
            publish_locked();
            return result;
        }
        if (!stats.enabled) {
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDisabled, {}};
        }
        if (closing_ || failed || main_failed_) {
            ++main_dropped_io_;
            ++published_stats_.frames_dropped_io;
            published_stats_.healthy = false;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedIo, {}};
        }
        std::uint64_t raw_bytes = 0U;
        bool packed_layout = false;
        if (!validate_frame_basic(frame, raw_bytes, packed_layout)) {
            main_failed_ = true;
            main_error_ = "invalid frame passed to frame store";
            ++main_dropped_io_;
            ++published_stats_.frames_dropped_io;
            published_stats_.healthy = false;
            published_stats_.error = main_error_;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedIo, {}};
        }
        if (queue_.size() >= config.queue_capacity ||
            (raw_bytes > config.max_queued_bytes ||
             queued_payload_bytes_ > config.max_queued_bytes - raw_bytes)) {
            ++main_dropped_queue_;
            ++published_stats_.frames_dropped_queue;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedQueue, {}};
        }
        const bool exact_size_known =
            config.compression == FrameStoreCompression::kRawOnly || !packed_layout;
        const std::uint64_t estimated_bytes =
            kRecordHeaderSize + raw_bytes;  // exact raw, worst-case compressed
        const std::uint64_t committed = published_stats_.current_bytes;
        const std::uint64_t used = committed > config.max_bytes ? config.max_bytes + 1U
                                   : reserved_budget_bytes_ > config.max_bytes - committed
                                       ? config.max_bytes + 1U
                                       : committed + reserved_budget_bytes_;
        bool reject_budget = false;
        if (config.overflow == FrameStoreOverflow::kDropNew) {
            if (estimated_bytes > config.max_bytes || used > config.max_bytes ||
                estimated_bytes > config.max_bytes - used) {
                reject_budget = true;
            }
        } else if (exact_size_known) {
            if (estimated_bytes > config.max_bytes ||
                estimated_bytes > config.max_bytes - kFileHeaderSize) {
                reject_budget = true;
            }
        } else if (kRecordHeaderSize + 1U > config.max_bytes - kFileHeaderSize) {
            reject_budget = true;
        }
        if (reject_budget) {
            ++main_dropped_budget_;
            ++published_stats_.frames_dropped_budget;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedBudget, {}};
        }
        const std::uint64_t record_index = next_record_index++;
        queue_.push_back(QueuedJob{frame, record_index, estimated_bytes});
        queued_payload_bytes_ += raw_bytes;
        reserved_budget_bytes_ += estimated_bytes;
        ++accepted_in_flight_;
        FrameStoreRecordRef ref;
        ref.file = file_name;
        ref.record_index = record_index;
        ref.payload_bytes = raw_bytes;
        ref.stored_bytes = 0U;
        ref.crc32 = 0U;  // computed by background writer; see frame_store.hpp
        FrameStoreReceipt receipt;
        receipt.record_index = record_index;
        receipt.state = FrameStoreRecordState::kQueued;
        receipt.ref = ref;
        receipts_[record_index] = std::move(receipt);
        published_stats_.frames_queued = accepted_in_flight_;
        cv_.notify_one();
        return FrameStoreStoreResult{FrameStoreStoreStatus::kQueued, std::move(ref)};
    }

    auto flush_public() -> bool
    {
        if (!config.async_writes) {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            if (!stats.enabled || failed || !opened) {
                publish_locked();
                return !failed;
            }
            file.flush();
            if (!file) {
                mark_failed("failed flushing frame store");
                publish_locked();
                return false;
            }
            publish_locked();
            return true;
        }
        std::unique_lock<std::recursive_mutex> lock(mutex_);
        if (!stats.enabled) {
            return !failed && !main_failed_;
        }
        idle_cv_.wait(lock, [this] { return queue_.empty() && !working_; });
        return !failed && !main_failed_;
    }

    void close_public() noexcept
    {
        if (config.async_writes) {
            {
                std::unique_lock<std::recursive_mutex> lock(mutex_);
                if (worker_.joinable()) {
                    idle_cv_.wait(lock, [this] { return queue_.empty() && !working_; });
                }
                closing_ = true;
                cv_.notify_all();
            }
            if (worker_.joinable()) {
                worker_.join();
            }
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            if (opened) {
                file.flush();
                file.close();
                opened = false;
            }
            publish_locked();
            return;
        }
        if (opened) {
            file.flush();
            file.close();
            opened = false;
        }
        publish_locked();
    }

    void close_all() noexcept
    {
        close_public();
    }

    auto open_append() -> bool
    {
        file.clear();
        file.open(config.path, std::ios::binary | std::ios::in | std::ios::out);
        if (!file.is_open()) {
            mark_failed("failed to reopen frame store file for append");
            return false;
        }
        file.seekp(static_cast<std::streamoff>(current_bytes), std::ios::beg);
        if (!file) {
            mark_failed("failed to seek to frame store append offset");
            file.close();
            return false;
        }
        opened = true;
        return true;
    }

    auto copy_stream(std::ifstream& input, std::ofstream& output, std::uint64_t bytes) -> bool
    {
        std::array<char, 65536U> buffer{};
        std::uint64_t remaining = bytes;
        while (remaining > 0U) {
            const std::size_t chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(remaining, static_cast<std::uint64_t>(buffer.size())));
            input.read(buffer.data(), static_cast<std::streamsize>(chunk));
            if (input.gcount() != static_cast<std::streamsize>(chunk)) {
                return false;
            }
            output.write(buffer.data(), static_cast<std::streamsize>(chunk));
            if (!output) {
                return false;
            }
            remaining -= chunk;
        }
        return true;
    }

    auto compact_survivors() -> bool
    {
        if (opened) {
            file.flush();
            file.close();
            opened = false;
        }
        std::filesystem::path temp_path = config.path;
        temp_path += ".compact.tmp";
        std::ifstream input(config.path, std::ios::binary);
        if (!input.is_open()) {
            mark_failed("failed to open frame store file for compaction");
            return false;
        }
        std::ofstream output(temp_path, std::ios::binary | std::ios::trunc);
        if (!output.is_open()) {
            mark_failed("failed to open frame store temp file for compaction");
            return false;
        }
        const auto header = make_file_header();
        output.write(reinterpret_cast<char const*>(header.data()),
                     static_cast<std::streamsize>(header.size()));
        std::uint64_t new_offset = kFileHeaderSize;
        for (auto& record : active) {
            input.seekg(static_cast<std::streamoff>(record.offset), std::ios::beg);
            if (!input) {
                output.close();
                std::error_code ignored;
                std::filesystem::remove(temp_path, ignored);
                mark_failed("failed to seek during frame store compaction");
                return false;
            }
            if (!copy_stream(input, output, record.total_bytes)) {
                output.close();
                std::error_code ignored;
                std::filesystem::remove(temp_path, ignored);
                mark_failed("failed reading record during frame store compaction");
                return false;
            }
            record.offset = new_offset;
            new_offset += record.total_bytes;
        }
        output.flush();
        const bool output_ok = static_cast<bool>(output);
        output.close();
        input.close();
        if (!output_ok) {
            std::error_code ignored;
            std::filesystem::remove(temp_path, ignored);
            mark_failed("failed writing compacted frame store file");
            return false;
        }
        std::error_code rename_error;
        if (!replace_file_safely(temp_path, config.path, rename_error)) {
            std::error_code ignored;
            std::filesystem::remove(temp_path, ignored);
            mark_failed("failed to replace frame store file during compaction: " +
                        rename_error.message());
            return false;
        }
        current_bytes = new_offset;
        if (!open_append()) {
            return false;
        }
        return true;
    }

    auto append_record(Frame const& frame, std::uint64_t record_index, std::uint64_t raw_bytes,
                       std::uint64_t stored_bytes, FrameCodec codec, std::uint32_t raw_crc32,
                       std::span<const std::uint8_t> stored_payload, std::uint32_t stored_crc32)
        -> FrameStoreStoreResult
    {
        const std::array<std::uint8_t, kRecordHeaderSize> header =
            make_record_header(frame, record_index, raw_crc32, codec, stored_crc32, stored_bytes);
        file.write(reinterpret_cast<char const*>(header.data()),
                   static_cast<std::streamsize>(header.size()));
        file.write(reinterpret_cast<char const*>(stored_payload.data()),
                   static_cast<std::streamsize>(stored_bytes));
        file.flush();
        if (!file) {
            mark_failed("failed writing frame store record");
            stats.frames_dropped_io++;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedIo, {}};
        }
        const std::uint64_t total_bytes = kRecordHeaderSize + stored_bytes;
        const bool independent = codec != FrameCodec::kFrsqInter;
        active.push_back(ActiveRecord{record_index, current_bytes, total_bytes, independent});
        current_bytes += total_bytes;
        stats.frames_stored++;
        if (codec != FrameCodec::kRaw) {
            stats.frames_compressed++;
        }
        if (codec == FrameCodec::kFrsqInter) {
            stats.frames_inter++;
            ++inter_chain_length;
        } else {
            inter_chain_length = 0U;
        }
        const bool packed_layout =
            frame.stride() == static_cast<std::size_t>(frame.width()) * frame.channels();
        if (packed_layout) {
            reference_frame = frame;
        } else {
            reference_frame.reset();
        }
        stats.payload_bytes_written += raw_bytes;
        stats.stored_payload_bytes_written += stored_bytes;
        stats.current_bytes = current_bytes;
        stats.active_records = active.size();
        FrameStoreRecordRef ref;
        ref.file = file_name;
        ref.record_index = record_index;
        ref.payload_bytes = raw_bytes;
        ref.stored_bytes = stored_bytes;
        ref.crc32 = raw_crc32;
        return FrameStoreStoreResult{FrameStoreStoreStatus::kStored, std::move(ref)};
    }

    auto store_live(Frame const& frame, std::uint64_t record_index) -> FrameStoreStoreResult
    {
        stats.healthy = !failed;
        stats.error = error;
        if (!stats.enabled) {
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDisabled, {}};
        }
        if (failed || !opened) {
            stats.frames_dropped_io++;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedIo, {}};
        }
        const std::uint64_t payload_bytes = static_cast<std::uint64_t>(frame.byte_size());
        if (frame.width() <= 0 || frame.height() <= 0 || payload_bytes == 0U ||
            frame.data() == nullptr ||
            !valid_pixel_layout(frame.pixel_format(),
                                static_cast<std::uint32_t>(frame.channels())) ||
            frame.stride() < static_cast<std::size_t>(frame.width()) * frame.channels() ||
            payload_bytes != static_cast<std::uint64_t>(frame.stride()) *
                                 static_cast<std::uint64_t>(frame.height())) {
            mark_failed("invalid frame passed to frame store");
            stats.frames_dropped_io++;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedIo, {}};
        }
        const auto raw_span = std::span<const std::uint8_t>(frame.data(), payload_bytes);
        const std::uint32_t raw_crc32 = frame_store_crc32(raw_span);
        const bool packed_layout =
            frame.stride() == static_cast<std::size_t>(frame.width()) * frame.channels();
        std::vector<std::uint8_t> compressed;
        FrameCodec codec = FrameCodec::kRaw;

        auto prepare_payload = [&](bool allow_inter) {
            compressed.clear();
            codec = FrameCodec::kRaw;
            if (config.compression == FrameStoreCompression::kRawOnly || !packed_layout) {
                return;
            }
            std::optional<std::vector<std::uint8_t>> intra;
            try {
                auto encoded =
                    frsq_compress(raw_span, frame.width(), frame.height(), frame.pixel_format());
                if (encoded.has_value() && !encoded->empty() && encoded->size() < raw_span.size()) {
                    intra = std::move(*encoded);
                }
            } catch (std::exception const&) {
                intra.reset();
            }
            std::optional<std::vector<std::uint8_t>> inter;
            const bool reference_usable =
                allow_inter && config.compression == FrameStoreCompression::kAutoFrsqInter &&
                config.max_inter_frames > 0U && inter_chain_length < config.max_inter_frames &&
                !active.empty() && reference_frame.has_value() &&
                reference_frame->width() == frame.width() &&
                reference_frame->height() == frame.height() &&
                reference_frame->pixel_format() == frame.pixel_format() &&
                reference_frame->stride() ==
                    static_cast<std::size_t>(frame.width()) * frame.channels();
            if (reference_usable) {
                try {
                    const auto reference_span = std::span<const std::uint8_t>(
                        reference_frame->data(), reference_frame->byte_size());
                    auto encoded = frsq_compress_inter(raw_span, reference_span, frame.width(),
                                                       frame.height(), frame.pixel_format());
                    if (encoded.has_value() && !encoded->empty() &&
                        encoded->size() < raw_span.size()) {
                        inter = std::move(*encoded);
                    }
                } catch (std::exception const&) {
                    inter.reset();
                }
            }
            if (inter.has_value() && (!intra.has_value() || inter->size() < intra->size())) {
                codec = FrameCodec::kFrsqInter;
                compressed = std::move(*inter);
            } else if (intra.has_value()) {
                codec = FrameCodec::kFrsq;
                compressed = std::move(*intra);
            }
        };

        auto stored_span = [&]() -> std::span<const std::uint8_t> {
            if (codec == FrameCodec::kRaw) {
                return raw_span;
            }
            return std::span<const std::uint8_t>(compressed.data(), compressed.size());
        };

        auto compute_stored = [&](std::uint64_t& out_stored_bytes,
                                  std::uint64_t& out_total) -> bool {
            const std::uint64_t stored = static_cast<std::uint64_t>(stored_span().size());
            if (stored > std::numeric_limits<std::uint64_t>::max() - kRecordHeaderSize) {
                return false;
            }
            const std::uint64_t total = kRecordHeaderSize + stored;
            if (total > config.max_bytes - kFileHeaderSize) {
                return false;
            }
            out_stored_bytes = stored;
            out_total = total;
            return true;
        };

        prepare_payload(true);
        std::uint64_t stored_bytes = 0U;
        std::uint64_t record_total = 0U;
        if (!compute_stored(stored_bytes, record_total)) {
            stats.frames_dropped_budget++;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedBudget, {}};
        }
        const bool exceeds_budget =
            current_bytes > config.max_bytes || record_total > config.max_bytes - current_bytes;
        if (exceeds_budget) {
            if (config.overflow == FrameStoreOverflow::kDropNew || active.empty()) {
                stats.frames_dropped_budget++;
                return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedBudget, {}};
            }
            // Plan eviction on a copy first: evict down to roughly half the
            // budget, fit the new record, and never leave a non-independent
            // inter record at the front (its reference would be evicted). If
            // no reference survives, fall back to an independent encoding.
            std::deque<ActiveRecord> survivors;
            std::uint64_t survivors_bytes = 0U;
            for (int attempt = 0; attempt < 2; ++attempt) {
                survivors = active;
                survivors_bytes = current_bytes;
                const std::uint64_t reclaim_target = config.max_bytes / 2U;
                while (!survivors.empty() && survivors_bytes > reclaim_target) {
                    survivors_bytes -= survivors.front().total_bytes;
                    survivors.pop_front();
                }
                while (!survivors.empty() && (survivors_bytes > config.max_bytes ||
                                              record_total > config.max_bytes - survivors_bytes)) {
                    survivors_bytes -= survivors.front().total_bytes;
                    survivors.pop_front();
                }
                while (!survivors.empty() && !survivors.front().independent) {
                    survivors_bytes -= survivors.front().total_bytes;
                    survivors.pop_front();
                }
                if (codec == FrameCodec::kFrsqInter && survivors.empty()) {
                    prepare_payload(false);
                    if (!compute_stored(stored_bytes, record_total)) {
                        stats.frames_dropped_budget++;
                        return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedBudget, {}};
                    }
                    continue;
                }
                break;
            }
            const std::size_t evict_count = active.size() - survivors.size();
            for (std::size_t i = 0; i < evict_count; ++i) {
                pending_evicted_indices_.push_back(active.front().record_index);
                current_bytes -= active.front().total_bytes;
                active.pop_front();
            }
            if (!compact_survivors()) {
                stats.frames_dropped_io++;
                return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedIo, {}};
            }
            stats.frames_evicted += evict_count;
            stats.current_bytes = current_bytes;
            stats.active_records = active.size();
        }
        const auto payload = stored_span();
        stored_bytes = static_cast<std::uint64_t>(payload.size());
        const std::uint32_t stored_crc32 =
            codec == FrameCodec::kRaw ? raw_crc32 : frame_store_crc32(payload);
        return append_record(frame, record_index, payload_bytes, stored_bytes, codec, raw_crc32,
                             payload, stored_crc32);
    }
};

ExperimentFrameStore::ExperimentFrameStore(FrameStoreConfig config)
    : impl_(std::make_unique<Impl>(std::move(config)))
{
}

ExperimentFrameStore::~ExperimentFrameStore() = default;

auto ExperimentFrameStore::config() const noexcept -> FrameStoreConfig const&
{
    return impl_->config;
}

auto ExperimentFrameStore::enabled() const noexcept -> bool
{
    return !impl_->config.path.empty();
}

auto ExperimentFrameStore::healthy() const noexcept -> bool
{
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex_);
    return !impl_->failed && !impl_->main_failed_;
}

auto ExperimentFrameStore::file_name() const -> std::string
{
    return impl_->file_name;
}

auto ExperimentFrameStore::store(Frame const& frame) -> FrameStoreStoreResult
{
    return impl_->store_public(frame);
}

auto ExperimentFrameStore::flush() -> bool
{
    return impl_->flush_public();
}

void ExperimentFrameStore::close() noexcept
{
    impl_->close_public();
}

auto ExperimentFrameStore::stats() const noexcept -> FrameStoreStats
{
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex_);
    return impl_->published_stats_;
}

auto ExperimentFrameStore::receipt(std::uint64_t record_index) const
    -> std::optional<FrameStoreReceipt>
{
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex_);
    const auto it = impl_->receipts_.find(record_index);
    if (it == impl_->receipts_.end()) {
        return std::nullopt;
    }
    return it->second;
}

auto ExperimentFrameStore::receipts() const -> std::vector<FrameStoreReceipt>
{
    std::lock_guard<std::recursive_mutex> lock(impl_->mutex_);
    std::vector<FrameStoreReceipt> out;
    out.reserve(impl_->receipts_.size());
    for (const auto& [index, receipt] : impl_->receipts_) {
        (void)index;
        out.push_back(receipt);
    }
    return out;
}

struct FrameStoreReader::Impl
{
    std::filesystem::path path;
    std::string file_name;
    std::uint64_t file_size = 0;
    std::vector<FrameStoreRecordInfo> records;
    mutable bool cache_valid = false;
    mutable std::size_t cache_pos = 0;
    mutable std::uint64_t cache_record_index = 0;
    mutable std::vector<std::uint8_t> cache_raw;

    auto read_stored(FrameStoreRecordInfo const& record) const -> std::vector<std::uint8_t>
    {
        if (record.stored_bytes == 0U || record.payload_offset > file_size ||
            record.stored_bytes > file_size - record.payload_offset) {
            throw FrameStoreError("frame store record payload lies outside file: " + file_name);
        }
        std::ifstream input(path, std::ios::binary);
        if (!input.is_open()) {
            throw FrameStoreError("failed to open frame store file for reading: " + file_name);
        }
        input.seekg(static_cast<std::streamoff>(record.payload_offset), std::ios::beg);
        if (!input) {
            throw FrameStoreError("failed to seek frame store payload: " + file_name);
        }
        std::vector<std::uint8_t> stored(static_cast<std::size_t>(record.stored_bytes));
        input.read(reinterpret_cast<char*>(stored.data()),
                   static_cast<std::streamsize>(stored.size()));
        if (input.gcount() != static_cast<std::streamsize>(stored.size())) {
            throw FrameStoreError("truncated frame store payload read: " + file_name);
        }
        if (frame_store_crc32(stored) != record.stored_crc32) {
            throw FrameStoreError("frame store stored payload CRC mismatch for record " +
                                  std::to_string(record.record_index) + " in " + file_name);
        }
        return stored;
    }

    Impl(std::filesystem::path input_path, std::size_t max_record_bytes)
        : path(std::move(input_path)), file_name(path.filename().string())
    {
        std::ifstream input(path, std::ios::binary);
        if (!input.is_open()) {
            throw FrameStoreError("failed to open frame store file: " + file_name);
        }
        input.seekg(0, std::ios::end);
        const std::streamoff end = input.tellg();
        if (end < static_cast<std::streamoff>(kFileHeaderSize)) {
            throw FrameStoreError("frame store file is truncated before header: " + file_name);
        }
        file_size = static_cast<std::uint64_t>(end);
        input.seekg(0, std::ios::beg);
        std::array<std::uint8_t, kFileHeaderSize> header{};
        input.read(reinterpret_cast<char*>(header.data()),
                   static_cast<std::streamsize>(header.size()));
        if (!input) {
            throw FrameStoreError("failed to read frame store header: " + file_name);
        }
        if (!std::equal(kFileMagic.begin(), kFileMagic.end(), header.begin())) {
            throw FrameStoreError("invalid frame store magic: " + file_name);
        }
        const std::uint32_t version = read_u32(header, 4U);
        const std::uint32_t header_size = read_u32(header, 8U);
        if (version != kFrameStoreFormatVersionV1 && version != kFrameStoreFormatVersionV2 &&
            version != kFrameStoreFormatVersion) {
            throw FrameStoreError("unsupported frame store version in " + file_name);
        }
        if (header_size != kFileHeaderSize) {
            throw FrameStoreError("invalid frame store header size in " + file_name);
        }
        const std::size_t record_header_size =
            version == kFrameStoreFormatVersionV1 ? kRecordHeaderSizeV1 : kRecordHeaderSize;
        std::uint64_t offset = kFileHeaderSize;
        bool has_previous_index = false;
        std::uint64_t previous_index = 0;
        while (offset < file_size) {
            if (records.size() >= kMaxIndexedRecords) {
                throw FrameStoreError("frame store record count limit exceeded: " + file_name);
            }
            if (file_size - offset < record_header_size) {
                throw FrameStoreError("truncated frame store record header in " + file_name);
            }
            std::array<std::uint8_t, kRecordHeaderSize> record_header{};
            input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
            input.read(reinterpret_cast<char*>(record_header.data()),
                       static_cast<std::streamsize>(record_header_size));
            if (!input) {
                throw FrameStoreError("failed to read frame store record header in " + file_name);
            }
            if (!std::equal(kRecordMagic.begin(), kRecordMagic.end(), record_header.begin())) {
                throw FrameStoreError("invalid frame store record magic in " + file_name);
            }
            if (read_u32(record_header, 4U) != record_header_size) {
                throw FrameStoreError("invalid frame store record header size in " + file_name);
            }
            FrameStoreRecordInfo info;
            info.record_index = read_u64(record_header, 8U);
            info.frame_id = read_u64(record_header, 16U);
            info.session_generation = read_u64(record_header, 24U);
            info.capture_time_ns = static_cast<TimeNs>(read_u64(record_header, 32U));
            info.delivery_time_ns = static_cast<TimeNs>(read_u64(record_header, 40U));
            const std::uint32_t width = read_u32(record_header, 48U);
            const std::uint32_t height = read_u32(record_header, 52U);
            const std::uint32_t format = read_u32(record_header, 56U);
            info.channels = read_u32(record_header, 60U);
            info.stride = read_u32(record_header, 64U);
            info.payload_crc32 = read_u32(record_header, 68U);
            info.payload_bytes = read_u64(record_header, 72U);
            info.codec = FrameCodec::kRaw;
            info.stored_bytes = info.payload_bytes;
            info.stored_crc32 = info.payload_crc32;
            if (version != kFrameStoreFormatVersionV1) {
                const std::uint32_t codec_code = read_u32(record_header, 88U);
                if (codec_code == static_cast<std::uint32_t>(FrameCodec::kRaw)) {
                    info.codec = FrameCodec::kRaw;
                } else if (codec_code == static_cast<std::uint32_t>(FrameCodec::kFrsq)) {
                    info.codec = FrameCodec::kFrsq;
                } else if (codec_code == static_cast<std::uint32_t>(FrameCodec::kFrsqInter) &&
                           version == kFrameStoreFormatVersion) {
                    info.codec = FrameCodec::kFrsqInter;
                } else {
                    throw FrameStoreError("unsupported frame store record codec in " + file_name);
                }
                info.stored_crc32 = read_u32(record_header, 92U);
                info.stored_bytes = read_u64(record_header, 96U);
                if (read_u64(record_header, 104U) != 0U) {
                    throw FrameStoreError("non-zero reserved field in frame store record: " +
                                          file_name);
                }
                if (info.codec == FrameCodec::kRaw && info.stored_bytes != info.payload_bytes) {
                    throw FrameStoreError("raw frame store record stored size mismatch in " +
                                          file_name);
                }
                if (info.codec != FrameCodec::kRaw && info.stored_bytes == 0U) {
                    throw FrameStoreError("empty compressed frame store record in " + file_name);
                }
            }
            if (has_previous_index && info.record_index <= previous_index) {
                throw FrameStoreError("non-monotonic frame store record index in " + file_name);
            }
            if (width == 0U || height == 0U ||
                width > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
                height > static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
                throw FrameStoreError("invalid frame dimensions in frame store: " + file_name);
            }
            info.width = static_cast<int>(width);
            info.height = static_cast<int>(height);
            info.pixel_format = parse_pixel_format(static_cast<std::int32_t>(format));
            if (!valid_pixel_layout(info.pixel_format, info.channels)) {
                throw FrameStoreError("invalid pixel format/channels in frame store: " + file_name);
            }
            const std::uint64_t minimum_stride =
                static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(info.channels);
            if (info.stride < minimum_stride) {
                throw FrameStoreError("invalid row stride in frame store: " + file_name);
            }
            if (info.codec != FrameCodec::kRaw && info.stride != minimum_stride) {
                throw FrameStoreError("compressed frame store record has padded stride in " +
                                      file_name);
            }
            if (info.codec == FrameCodec::kFrsqInter) {
                if (records.empty()) {
                    throw FrameStoreError(
                        "inter-frame record without a reference at start of frame store: " +
                        file_name);
                }
                const FrameStoreRecordInfo& previous = records.back();
                if (previous.width != info.width || previous.height != info.height ||
                    previous.pixel_format != info.pixel_format ||
                    previous.channels != info.channels || previous.stride != info.stride) {
                    throw FrameStoreError(
                        "inter-frame record reference format mismatch in frame store: " +
                        file_name);
                }
            }
            const std::uint64_t expected_payload =
                static_cast<std::uint64_t>(info.stride) * static_cast<std::uint64_t>(height);
            if (info.payload_bytes == 0U || info.payload_bytes != expected_payload) {
                throw FrameStoreError("invalid payload size in frame store: " + file_name);
            }
            if (info.payload_bytes > static_cast<std::uint64_t>(max_record_bytes) ||
                info.stored_bytes > static_cast<std::uint64_t>(max_record_bytes)) {
                throw FrameStoreError("frame store record exceeds payload limit: " + file_name);
            }
            if (info.stored_bytes > file_size - offset - record_header_size) {
                throw FrameStoreError("truncated frame store record payload in " + file_name);
            }
            info.payload_offset = offset + record_header_size;
            offset = info.payload_offset + info.stored_bytes;
            records.push_back(info);
            has_previous_index = true;
            previous_index = info.record_index;
        }
    }
};

FrameStoreReader::FrameStoreReader(std::filesystem::path path, std::size_t max_record_bytes)
    : impl_(std::make_unique<Impl>(std::move(path), max_record_bytes))
{
}

FrameStoreReader::~FrameStoreReader() = default;

auto FrameStoreReader::path() const noexcept -> std::filesystem::path const&
{
    return impl_->path;
}

auto FrameStoreReader::file_name() const -> std::string
{
    return impl_->file_name;
}

auto FrameStoreReader::records() const noexcept -> std::vector<FrameStoreRecordInfo> const&
{
    return impl_->records;
}

auto FrameStoreReader::find_record(std::uint64_t record_index) const noexcept
    -> FrameStoreRecordInfo const*
{
    const auto it = std::lower_bound(impl_->records.begin(), impl_->records.end(), record_index,
                                     [](FrameStoreRecordInfo const& info, std::uint64_t index) {
                                         return info.record_index < index;
                                     });
    if (it == impl_->records.end() || it->record_index != record_index) {
        return nullptr;
    }
    return &(*it);
}

auto FrameStoreReader::read_payload(FrameStoreRecordInfo const& record) const
    -> std::vector<std::uint8_t>
{
    const auto position_it =
        std::lower_bound(impl_->records.begin(), impl_->records.end(), record.record_index,
                         [](FrameStoreRecordInfo const& info, std::uint64_t index) {
                             return info.record_index < index;
                         });
    if (position_it == impl_->records.end() || position_it->record_index != record.record_index) {
        throw FrameStoreError("frame store record not found: " +
                              std::to_string(record.record_index) + " in " + impl_->file_name);
    }
    const std::size_t target_pos = static_cast<std::size_t>(position_it - impl_->records.begin());
    if (impl_->cache_valid && impl_->cache_pos == target_pos &&
        impl_->cache_record_index == record.record_index) {
        return impl_->cache_raw;
    }
    std::size_t start_pos = target_pos;
    while (start_pos > 0U && impl_->records[start_pos].codec == FrameCodec::kFrsqInter) {
        --start_pos;
    }
    if (impl_->records[start_pos].codec == FrameCodec::kFrsqInter) {
        throw FrameStoreError("frame store inter-frame record has no reference: " +
                              std::to_string(record.record_index) + " in " + impl_->file_name);
    }
    std::vector<std::uint8_t> previous_raw;
    std::size_t decode_from = start_pos;
    if (impl_->cache_valid && impl_->cache_pos >= start_pos && impl_->cache_pos < target_pos &&
        impl_->cache_record_index == impl_->records[impl_->cache_pos].record_index) {
        previous_raw = impl_->cache_raw;
        decode_from = impl_->cache_pos + 1U;
    }
    for (std::size_t i = decode_from; i <= target_pos; ++i) {
        const FrameStoreRecordInfo& current = impl_->records[i];
        const std::vector<std::uint8_t> stored = impl_->read_stored(current);
        std::vector<std::uint8_t> decoded;
        if (current.codec == FrameCodec::kRaw) {
            if (stored.size() != current.payload_bytes) {
                throw FrameStoreError("frame store raw payload size mismatch for record " +
                                      std::to_string(current.record_index) + " in " +
                                      impl_->file_name);
            }
            if (frame_store_crc32(stored) != current.payload_crc32) {
                throw FrameStoreError("frame store payload CRC mismatch for record " +
                                      std::to_string(current.record_index) + " in " +
                                      impl_->file_name);
            }
            decoded = stored;
        } else {
            try {
                if (current.codec == FrameCodec::kFrsq) {
                    decoded =
                        frsq_decompress(stored, static_cast<std::size_t>(current.payload_bytes),
                                        current.width, current.height, current.pixel_format);
                } else {
                    if (previous_raw.empty()) {
                        throw FrameStoreError("frame store inter-frame record missing reference: " +
                                              std::to_string(current.record_index) + " in " +
                                              impl_->file_name);
                    }
                    decoded = frsq_decompress_inter(
                        stored, previous_raw, static_cast<std::size_t>(current.payload_bytes),
                        current.width, current.height, current.pixel_format);
                }
            } catch (FrameStoreError const&) {
                throw;
            } catch (std::exception const& error) {
                throw FrameStoreError("frame store FRSQ decode error for record " +
                                      std::to_string(current.record_index) + " in " +
                                      impl_->file_name + ": " + error.what());
            }
            if (decoded.size() != current.payload_bytes) {
                throw FrameStoreError("frame store decompressed size mismatch for record " +
                                      std::to_string(current.record_index) + " in " +
                                      impl_->file_name);
            }
            if (frame_store_crc32(decoded) != current.payload_crc32) {
                throw FrameStoreError("frame store payload CRC mismatch for record " +
                                      std::to_string(current.record_index) + " in " +
                                      impl_->file_name);
            }
        }
        previous_raw = std::move(decoded);
    }
    impl_->cache_valid = true;
    impl_->cache_pos = target_pos;
    impl_->cache_record_index = record.record_index;
    impl_->cache_raw = previous_raw;
    return previous_raw;
}

auto FrameStoreReader::record_count() const noexcept -> std::size_t
{
    return impl_->records.size();
}

auto FrameStoreReader::file_size() const noexcept -> std::uint64_t
{
    return impl_->file_size;
}

}  // namespace fogrescue::core
