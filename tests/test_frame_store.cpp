// Binary frame sidecar store: format roundtrip, CRC/corruption rejection,
// bounded budget policies (drop_new / drop_oldest compaction) and strict index.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/frame_store.hpp"

using fogrescue::core::ExperimentFrameStore;
using fogrescue::core::Frame;
using fogrescue::core::frame_store_crc32;
using fogrescue::core::FrameStoreConfig;
using fogrescue::core::FrameStoreError;
using fogrescue::core::FrameStoreOverflow;
using fogrescue::core::FrameStoreReader;
using fogrescue::core::FrameStoreStoreStatus;
using fogrescue::core::ObservationSource;
using fogrescue::core::PixelFormat;

namespace {

auto make_frame(std::uint64_t frame_id, std::uint64_t generation, int width, int height,
                PixelFormat format, std::uint8_t seed) -> Frame
{
    const std::size_t channels = format == PixelFormat::kGray8 ? 1U : 3U;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) *
                                     static_cast<std::size_t>(height) * channels);
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = static_cast<std::uint8_t>((i * 13U + seed * 7U) % 256U);
    }
    return Frame(1, frame_id, generation, static_cast<fogrescue::core::TimeNs>(frame_id) * 1000,
                 static_cast<fogrescue::core::TimeNs>(frame_id) * 1000 + 50,
                 ObservationSource::kScreenCapture, width, height, format, std::move(pixels));
}

template <typename Fn>
bool throws_frame_store_error(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (FrameStoreError const&) {
        return true;
    } catch (...) {
        return false;
    }
}

template <typename Fn>
bool throws_invalid_argument(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::invalid_argument const&) {
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

int main()
{
    // Standard IEEE CRC-32 test vector.
    const std::string crc_input = "123456789";
    const std::vector<std::uint8_t> crc_bytes(crc_input.begin(), crc_input.end());
    FOGRE_CHECK(frame_store_crc32(std::span<const std::uint8_t>(crc_bytes.data(),
                                                                crc_bytes.size())) == 0xCBF43926U);
    FOGRE_CHECK(frame_store_crc32({}) == 0U);

    const auto temp_dir = std::filesystem::temp_directory_path() / "fogrescue_frame_store_test";
    std::error_code ignored;
    std::filesystem::remove_all(temp_dir, ignored);
    std::filesystem::create_directories(temp_dir);

    // Roundtrip RGB8 + GRAY8 records, metadata and CRC-verified payload reads.
    {
        const auto path = temp_dir / "roundtrip.frames.bin";
        FrameStoreConfig config;
        config.path = path;
        config.max_bytes = 1024ULL * 1024ULL;
        config.overflow = FrameStoreOverflow::kDropOldest;
        ExperimentFrameStore store(config);
        FOGRE_CHECK(store.enabled());
        FOGRE_CHECK(store.healthy());
        FOGRE_CHECK(store.file_name() == "roundtrip.frames.bin");
        const Frame frame1 = make_frame(10, 2, 4, 3, PixelFormat::kRgb8, 1);
        const Frame frame2 = make_frame(11, 2, 3, 2, PixelFormat::kGray8, 2);
        const auto result1 = store.store(frame1);
        const auto result2 = store.store(frame2);
        FOGRE_CHECK(result1.status == FrameStoreStoreStatus::kStored);
        FOGRE_CHECK(result1.ref.file == "roundtrip.frames.bin");
        FOGRE_CHECK(result1.ref.record_index == 0U);
        FOGRE_CHECK(result1.ref.payload_bytes == frame1.byte_size());
        FOGRE_CHECK(result2.status == FrameStoreStoreStatus::kStored);
        FOGRE_CHECK(result2.ref.record_index == 1U);
        FOGRE_CHECK(result2.ref.payload_bytes == frame2.byte_size());
        FOGRE_CHECK(store.flush());
        const auto stats = store.stats();
        FOGRE_CHECK(stats.frames_stored == 2U);
        FOGRE_CHECK(stats.frames_evicted == 0U);
        FOGRE_CHECK(stats.payload_bytes_written == frame1.byte_size() + frame2.byte_size());
        FOGRE_CHECK(stats.active_records == 2U);
        FOGRE_CHECK(stats.current_bytes ==
                    16U + 2U * 88U + frame1.byte_size() + frame2.byte_size());
        store.close();

        FrameStoreReader reader(path);
        FOGRE_CHECK(reader.file_name() == "roundtrip.frames.bin");
        FOGRE_CHECK(reader.record_count() == 2U);
        FOGRE_CHECK(reader.file_size() == stats.current_bytes);
        const auto* info1 = reader.find_record(0);
        FOGRE_CHECK(info1 != nullptr);
        if (info1 != nullptr) {
            FOGRE_CHECK(info1->frame_id == 10U);
            FOGRE_CHECK(info1->session_generation == 2U);
            FOGRE_CHECK(info1->width == 4 && info1->height == 3);
            FOGRE_CHECK(info1->pixel_format == PixelFormat::kRgb8);
            FOGRE_CHECK(info1->channels == 3U);
            FOGRE_CHECK(info1->stride == 12U);
            FOGRE_CHECK(info1->payload_bytes == frame1.byte_size());
            FOGRE_CHECK(info1->payload_crc32 == result1.ref.crc32);
            const auto payload = reader.read_payload(*info1);
            FOGRE_CHECK(payload == std::vector<std::uint8_t>(frame1.data(),
                                                             frame1.data() + frame1.byte_size()));
        }
        const auto* info2 = reader.find_record(1);
        FOGRE_CHECK(info2 != nullptr);
        if (info2 != nullptr) {
            FOGRE_CHECK(info2->width == 3 && info2->height == 2);
            FOGRE_CHECK(info2->pixel_format == PixelFormat::kGray8);
            FOGRE_CHECK(info2->channels == 1U);
            const auto payload = reader.read_payload(*info2);
            FOGRE_CHECK(payload == std::vector<std::uint8_t>(frame2.data(),
                                                             frame2.data() + frame2.byte_size()));
        }
        FOGRE_CHECK(reader.find_record(99) == nullptr);
        FOGRE_CHECK(throws_frame_store_error([&] { (void)FrameStoreReader(path, 8U); }));
        FOGRE_CHECK(throws_frame_store_error(
            [] { (void)FrameStoreReader(std::filesystem::path("nonexistent.frames.bin")); }));

        // Corrupt payload byte: index loads, payload read fails CRC check.
        std::vector<std::uint8_t> bytes;
        {
            std::ifstream in(path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        FOGRE_CHECK(!bytes.empty());
        const auto corrupt_path = temp_dir / "corrupt_payload.frames.bin";
        {
            std::vector<std::uint8_t> corrupted = bytes;
            const std::size_t payload_pos =
                static_cast<std::size_t>(info1 != nullptr ? info1->payload_offset : 16U + 88U);
            corrupted[payload_pos] ^= 0x5AU;
            std::ofstream out(corrupt_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<char const*>(corrupted.data()),
                      static_cast<std::streamsize>(corrupted.size()));
        }
        FrameStoreReader corrupt_reader(corrupt_path);
        FOGRE_CHECK(corrupt_reader.record_count() == 2U);
        if (const auto* corrupt_info = corrupt_reader.find_record(0); corrupt_info != nullptr) {
            FOGRE_CHECK(throws_frame_store_error(
                [&] { (void)corrupt_reader.read_payload(*corrupt_info); }));
        }

        // Bad magic and truncated record are rejected at load time.
        const auto bad_magic_path = temp_dir / "bad_magic.frames.bin";
        {
            std::vector<std::uint8_t> bad = bytes;
            bad[0] = 'X';
            std::ofstream out(bad_magic_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<char const*>(bad.data()),
                      static_cast<std::streamsize>(bad.size()));
        }
        FOGRE_CHECK(throws_frame_store_error([&] { (void)FrameStoreReader(bad_magic_path); }));
        const auto truncated_path = temp_dir / "truncated.frames.bin";
        {
            std::vector<std::uint8_t> truncated = bytes;
            truncated.resize(truncated.size() - 3U);
            std::ofstream out(truncated_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<char const*>(truncated.data()),
                      static_cast<std::streamsize>(truncated.size()));
        }
        FOGRE_CHECK(throws_frame_store_error([&] { (void)FrameStoreReader(truncated_path); }));
    }

    // drop_new stops accepting records once the byte budget is exhausted.
    {
        const Frame frame = make_frame(1, 1, 4, 3, PixelFormat::kRgb8, 3);
        const std::uint64_t one_record = 88U + frame.byte_size();
        FrameStoreConfig config;
        config.path = temp_dir / "drop_new.frames.bin";
        config.max_bytes = 16U + 2U * one_record - 1U;
        config.overflow = FrameStoreOverflow::kDropNew;
        ExperimentFrameStore store(config);
        FOGRE_CHECK(store.store(frame).status == FrameStoreStoreStatus::kStored);
        const auto second = store.store(frame);
        FOGRE_CHECK(second.status == FrameStoreStoreStatus::kDroppedBudget);
        FOGRE_CHECK(store.stats().frames_stored == 1U);
        FOGRE_CHECK(store.stats().frames_dropped_budget == 1U);
        FOGRE_CHECK(store.stats().frames_evicted == 0U);
        store.close();
        FrameStoreReader reader(config.path);
        FOGRE_CHECK(reader.record_count() == 1U);
    }

    // drop_oldest compacts the file in place, keeps surviving record indices and
    // stale references to evicted records resolve to missing.
    {
        const Frame frame0 = make_frame(100, 4, 4, 3, PixelFormat::kRgb8, 10);
        const std::uint64_t one_record = 88U + frame0.byte_size();
        FrameStoreConfig config;
        config.path = temp_dir / "ring.frames.bin";
        config.max_bytes = 16U + 4U * one_record;
        config.overflow = FrameStoreOverflow::kDropOldest;
        ExperimentFrameStore store(config);
        std::vector<Frame> frames;
        std::vector<std::uint64_t> ref_indices;
        for (std::uint64_t i = 0; i < 5U; ++i) {
            frames.push_back(make_frame(100U + i, 4, 4, 3, PixelFormat::kBgr8,
                                        static_cast<std::uint8_t>(10U + i)));
            const auto result = store.store(frames.back());
            FOGRE_CHECK(result.status == FrameStoreStoreStatus::kStored);
            FOGRE_CHECK(result.ref.record_index == i);
            ref_indices.push_back(result.ref.record_index);
        }
        const auto stats = store.stats();
        FOGRE_CHECK(stats.frames_stored == 5U);
        FOGRE_CHECK(stats.frames_evicted == 3U);
        FOGRE_CHECK(stats.active_records == 2U);
        FOGRE_CHECK(stats.current_bytes <= config.max_bytes);
        FOGRE_CHECK(store.healthy());
        store.close();

        FrameStoreReader reader(config.path);
        FOGRE_CHECK(reader.record_count() == 2U);
        FOGRE_CHECK(reader.file_size() <= config.max_bytes);
        FOGRE_CHECK(reader.find_record(0) == nullptr);
        FOGRE_CHECK(reader.find_record(1) == nullptr);
        FOGRE_CHECK(reader.find_record(2) == nullptr);
        for (std::uint64_t index : {3U, 4U}) {
            const auto* info = reader.find_record(index);
            FOGRE_CHECK(info != nullptr);
            if (info != nullptr) {
                const auto payload = reader.read_payload(*info);
                const Frame& expected = frames[static_cast<std::size_t>(index)];
                FOGRE_CHECK(payload ==
                            std::vector<std::uint8_t>(expected.data(),
                                                      expected.data() + expected.byte_size()));
                FOGRE_CHECK(info->frame_id == 100U + index);
                FOGRE_CHECK(info->pixel_format == PixelFormat::kBgr8);
            }
        }
        FOGRE_CHECK(ref_indices.size() == 5U);
    }

    // Robustness sweep: every truncation and single-byte corruption of a small
    // valid sidecar either rejects with FrameStoreError or reads safely.
    {
        const auto base_path = temp_dir / "robust_base.frames.bin";
        FrameStoreConfig config;
        config.path = base_path;
        config.max_bytes = 4096U;
        ExperimentFrameStore store(config);
        const Frame frame1 = make_frame(1, 1, 2, 2, PixelFormat::kRgb8, 4);
        const Frame frame2 = make_frame(2, 1, 2, 2, PixelFormat::kGray8, 5);
        FOGRE_CHECK(store.store(frame1).status == FrameStoreStoreStatus::kStored);
        FOGRE_CHECK(store.store(frame2).status == FrameStoreStoreStatus::kStored);
        store.close();
        std::vector<std::uint8_t> bytes;
        {
            std::ifstream in(base_path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        FOGRE_CHECK(!bytes.empty());
        const auto mutant_path = temp_dir / "robust_mutant.frames.bin";
        auto exercise = [&](std::vector<std::uint8_t> const& data) {
            {
                std::ofstream out(mutant_path, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<char const*>(data.data()),
                          static_cast<std::streamsize>(data.size()));
            }
            try {
                FrameStoreReader reader(mutant_path);
                for (auto const& record : reader.records()) {
                    try {
                        const auto payload = reader.read_payload(record);
                        FOGRE_CHECK(!payload.empty());
                    } catch (FrameStoreError const&) {
                    }
                }
            } catch (FrameStoreError const&) {
            }
        };
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
            exercise(std::vector<std::uint8_t>(bytes.begin(),
                                               bytes.begin() + static_cast<std::ptrdiff_t>(cut)));
        }
        for (std::size_t index = 0; index < bytes.size(); ++index) {
            std::vector<std::uint8_t> mutated = bytes;
            mutated[index] ^= 0xA5U;
            exercise(mutated);
        }
    }

    // Disabled store creates no file; IO failure is reported without throwing
    // from store(); invalid budgets are rejected up front.
    {
        FrameStoreConfig disabled;
        FOGRE_CHECK(disabled.path.empty());
        ExperimentFrameStore disabled_store(disabled);
        FOGRE_CHECK(!disabled_store.enabled());
        const Frame frame = make_frame(1, 1, 2, 2, PixelFormat::kRgb8, 1);
        FOGRE_CHECK(disabled_store.store(frame).status == FrameStoreStoreStatus::kDisabled);

        const auto directory_as_file = temp_dir / "directory_store_target";
        std::filesystem::create_directories(directory_as_file);
        FrameStoreConfig bad_target;
        bad_target.path = directory_as_file;
        bad_target.max_bytes = 1024U;
        ExperimentFrameStore failed_store(bad_target);
        FOGRE_CHECK(failed_store.enabled());
        FOGRE_CHECK(!failed_store.healthy());
        FOGRE_CHECK(!failed_store.stats().error.empty());
        FOGRE_CHECK(failed_store.store(frame).status == FrameStoreStoreStatus::kDroppedIo);
        FOGRE_CHECK(failed_store.stats().frames_dropped_io == 1U);

        FrameStoreConfig tiny_budget;
        tiny_budget.path = temp_dir / "tiny.frames.bin";
        tiny_budget.max_bytes = 32U;
        FOGRE_CHECK(throws_invalid_argument([&] { ExperimentFrameStore store(tiny_budget); }));

        // A single frame larger than the budget is dropped as budget, not IO.
        FrameStoreConfig too_small;
        too_small.path = temp_dir / "too_small.frames.bin";
        too_small.max_bytes = 16U + 88U + 4U;
        ExperimentFrameStore small_store(too_small);
        const auto too_big = small_store.store(frame);
        FOGRE_CHECK(too_big.status == FrameStoreStoreStatus::kDroppedBudget);
        FOGRE_CHECK(small_store.stats().frames_dropped_budget == 1U);
        FOGRE_CHECK(small_store.healthy());
    }

    std::filesystem::remove_all(temp_dir, ignored);
    return fogrescue::test::summary("test_frame_store");
}
