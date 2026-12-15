#include "fogrescue/core/frame_store.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <fstream>
#include <limits>
#include <system_error>
#include <utility>

namespace fogrescue::core {
namespace {

constexpr std::size_t kFileHeaderSize = 16U;
constexpr std::size_t kRecordHeaderSize = 88U;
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

auto make_record_header(Frame const& frame, std::uint64_t record_index, std::uint32_t crc32)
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
    write_u32(header, 68U, crc32);
    write_u64(header, 72U, static_cast<std::uint64_t>(frame.byte_size()));
    write_u64(header, 80U, 0U);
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

    explicit Impl(FrameStoreConfig input) : config(std::move(input))
    {
        stats.enabled = !config.path.empty();
        stats.max_bytes = config.max_bytes;
        stats.file = config.path.filename().string();
        file_name = stats.file;
        if (!stats.enabled) {
            return;
        }
        if (config.max_bytes < kMinimumBudgetBytes) {
            throw std::invalid_argument(
                "frame store max_bytes is too small for headers and a frame");
        }
        if (config.path.has_parent_path()) {
            std::error_code dir_error;
            std::filesystem::create_directories(config.path.parent_path(), dir_error);
            if (dir_error) {
                mark_failed("failed to create frame store directory: " + dir_error.message());
                return;
            }
        }
        file.open(config.path, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
        if (!file.is_open()) {
            mark_failed("failed to open frame store file for writing: " +
                        config.path.filename().string());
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
            return;
        }
        current_bytes = kFileHeaderSize;
        stats.current_bytes = current_bytes;
    }

    ~Impl()
    {
        if (opened) {
            file.flush();
            file.close();
        }
    }

    void mark_failed(std::string message)
    {
        failed = true;
        error = std::move(message);
        stats.healthy = false;
        stats.error = error;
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
        std::filesystem::rename(temp_path, config.path, rename_error);
        if (rename_error) {
            std::error_code remove_error;
            std::filesystem::remove(config.path, remove_error);
            if (!remove_error) {
                rename_error.clear();
                std::filesystem::rename(temp_path, config.path, rename_error);
            }
        }
        if (rename_error) {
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

    auto append_record(Frame const& frame, std::uint64_t payload_bytes) -> FrameStoreStoreResult
    {
        const auto payload_span = std::span<const std::uint8_t>(frame.data(), payload_bytes);
        const std::uint32_t crc32 = frame_store_crc32(payload_span);
        const std::uint64_t record_index = next_record_index;
        const std::array<std::uint8_t, kRecordHeaderSize> header =
            make_record_header(frame, record_index, crc32);
        file.write(reinterpret_cast<char const*>(header.data()),
                   static_cast<std::streamsize>(header.size()));
        file.write(reinterpret_cast<char const*>(frame.data()),
                   static_cast<std::streamsize>(payload_bytes));
        file.flush();
        if (!file) {
            mark_failed("failed writing frame store record");
            stats.frames_dropped_io++;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedIo, {}};
        }
        const std::uint64_t total_bytes = kRecordHeaderSize + payload_bytes;
        active.push_back(ActiveRecord{record_index, current_bytes, total_bytes});
        current_bytes += total_bytes;
        ++next_record_index;
        stats.frames_stored++;
        stats.payload_bytes_written += payload_bytes;
        stats.current_bytes = current_bytes;
        stats.active_records = active.size();
        FrameStoreRecordRef ref;
        ref.file = file_name;
        ref.record_index = record_index;
        ref.payload_bytes = payload_bytes;
        ref.crc32 = crc32;
        return FrameStoreStoreResult{FrameStoreStoreStatus::kStored, std::move(ref)};
    }

    auto store(Frame const& frame) -> FrameStoreStoreResult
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
        if (payload_bytes > std::numeric_limits<std::uint64_t>::max() - kRecordHeaderSize) {
            stats.frames_dropped_budget++;
            return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedBudget, {}};
        }
        const std::uint64_t record_total = kRecordHeaderSize + payload_bytes;
        if (record_total > config.max_bytes - kFileHeaderSize) {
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
            // Evict down to roughly half the budget before appending so each
            // compaction is amortized over many subsequent frames. If the new
            // record itself is large, continue evicting until it fits.
            const std::uint64_t reclaim_target = config.max_bytes / 2U;
            std::uint64_t evicted_now = 0U;
            while (!active.empty() && current_bytes > reclaim_target) {
                current_bytes -= active.front().total_bytes;
                active.pop_front();
                ++evicted_now;
            }
            while (!active.empty() && (current_bytes > config.max_bytes ||
                                       record_total > config.max_bytes - current_bytes)) {
                current_bytes -= active.front().total_bytes;
                active.pop_front();
                ++evicted_now;
            }
            if (!compact_survivors()) {
                stats.frames_dropped_io++;
                return FrameStoreStoreResult{FrameStoreStoreStatus::kDroppedIo, {}};
            }
            stats.frames_evicted += evicted_now;
            stats.current_bytes = current_bytes;
            stats.active_records = active.size();
        }
        return append_record(frame, payload_bytes);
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
    return impl_->stats.enabled;
}

auto ExperimentFrameStore::healthy() const noexcept -> bool
{
    return !impl_->failed;
}

auto ExperimentFrameStore::file_name() const -> std::string
{
    return impl_->file_name;
}

auto ExperimentFrameStore::store(Frame const& frame) -> FrameStoreStoreResult
{
    return impl_->store(frame);
}

auto ExperimentFrameStore::flush() -> bool
{
    if (!impl_->stats.enabled || impl_->failed || !impl_->opened) {
        return !impl_->failed;
    }
    impl_->file.flush();
    if (!impl_->file) {
        impl_->mark_failed("failed flushing frame store");
        return false;
    }
    return true;
}

void ExperimentFrameStore::close() noexcept
{
    if (impl_->opened) {
        impl_->file.flush();
        impl_->file.close();
        impl_->opened = false;
    }
}

auto ExperimentFrameStore::stats() const noexcept -> FrameStoreStats const&
{
    impl_->stats.healthy = !impl_->failed;
    impl_->stats.error = impl_->error;
    impl_->stats.current_bytes = impl_->current_bytes;
    impl_->stats.active_records = impl_->active.size();
    return impl_->stats;
}

struct FrameStoreReader::Impl
{
    std::filesystem::path path;
    std::string file_name;
    std::uint64_t file_size = 0;
    std::vector<FrameStoreRecordInfo> records;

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
        if (version != kFrameStoreFormatVersion) {
            throw FrameStoreError("unsupported frame store version in " + file_name);
        }
        if (header_size != kFileHeaderSize) {
            throw FrameStoreError("invalid frame store header size in " + file_name);
        }
        std::uint64_t offset = kFileHeaderSize;
        bool has_previous_index = false;
        std::uint64_t previous_index = 0;
        while (offset < file_size) {
            if (records.size() >= kMaxIndexedRecords) {
                throw FrameStoreError("frame store record count limit exceeded: " + file_name);
            }
            if (file_size - offset < kRecordHeaderSize) {
                throw FrameStoreError("truncated frame store record header in " + file_name);
            }
            std::array<std::uint8_t, kRecordHeaderSize> record_header{};
            input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
            input.read(reinterpret_cast<char*>(record_header.data()),
                       static_cast<std::streamsize>(record_header.size()));
            if (!input) {
                throw FrameStoreError("failed to read frame store record header in " + file_name);
            }
            if (!std::equal(kRecordMagic.begin(), kRecordMagic.end(), record_header.begin())) {
                throw FrameStoreError("invalid frame store record magic in " + file_name);
            }
            if (read_u32(record_header, 4U) != kRecordHeaderSize) {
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
            const std::uint64_t expected_payload =
                static_cast<std::uint64_t>(info.stride) * static_cast<std::uint64_t>(height);
            if (info.payload_bytes == 0U || info.payload_bytes != expected_payload) {
                throw FrameStoreError("invalid payload size in frame store: " + file_name);
            }
            if (info.payload_bytes > static_cast<std::uint64_t>(max_record_bytes)) {
                throw FrameStoreError("frame store record exceeds payload limit: " + file_name);
            }
            if (info.payload_bytes > file_size - offset - kRecordHeaderSize) {
                throw FrameStoreError("truncated frame store record payload in " + file_name);
            }
            info.payload_offset = offset + kRecordHeaderSize;
            offset = info.payload_offset + info.payload_bytes;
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
    if (record.payload_offset > impl_->file_size ||
        record.payload_bytes > impl_->file_size - record.payload_offset) {
        throw FrameStoreError("frame store record payload lies outside file: " + impl_->file_name);
    }
    std::ifstream input(impl_->path, std::ios::binary);
    if (!input.is_open()) {
        throw FrameStoreError("failed to open frame store file for reading: " + impl_->file_name);
    }
    input.seekg(static_cast<std::streamoff>(record.payload_offset), std::ios::beg);
    if (!input) {
        throw FrameStoreError("failed to seek frame store payload: " + impl_->file_name);
    }
    std::vector<std::uint8_t> payload(static_cast<std::size_t>(record.payload_bytes));
    input.read(reinterpret_cast<char*>(payload.data()),
               static_cast<std::streamsize>(payload.size()));
    if (input.gcount() != static_cast<std::streamsize>(payload.size())) {
        throw FrameStoreError("truncated frame store payload read: " + impl_->file_name);
    }
    if (frame_store_crc32(payload) != record.payload_crc32) {
        throw FrameStoreError("frame store payload CRC mismatch for record " +
                              std::to_string(record.record_index) + " in " + impl_->file_name);
    }
    return payload;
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
