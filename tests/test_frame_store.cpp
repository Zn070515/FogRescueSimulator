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
#include "fogrescue/core/file_replace.hpp"
#include "fogrescue/core/frame_store.hpp"

using fogrescue::core::ExperimentFrameStore;
using fogrescue::core::Frame;
using fogrescue::core::frame_store_crc32;
using fogrescue::core::FrameCodec;
using fogrescue::core::FrameStoreCompression;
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

// 64x48 RGB frame with a static fine checkerboard top half and static gradient
// bottom half; `variant` moves a small colored box in the lower half so temporal
// prediction has both skipped blocks and a compact motion-compensated residual.
auto make_inter_frame(std::uint64_t frame_id, std::uint64_t generation, int variant) -> Frame
{
    constexpr int kWidth = 64;
    constexpr int kHeight = 48;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kWidth * kHeight * 3));
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const std::size_t i = static_cast<std::size_t>((y * kWidth + x) * 3);
            if (y < 24) {
                const bool bit = ((x + y) & 1) != 0;
                pixels[i] = bit ? 250U : 20U;
                pixels[i + 1U] = 20U;
                pixels[i + 2U] = bit ? 20U : 250U;
            } else {
                pixels[i] = static_cast<std::uint8_t>((x * 3 + y) & 0xFF);
                pixels[i + 1U] = static_cast<std::uint8_t>((y * 3 + 10) & 0xFF);
                pixels[i + 2U] = static_cast<std::uint8_t>(((x + y) * 2) & 0xFF);
            }
        }
    }
    const int box_x = 8 + (variant % 8) * 4;
    const int box_y = 28 + (variant % 3) * 2;
    for (int y = box_y; y < box_y + 8 && y < kHeight; ++y) {
        for (int x = box_x; x < box_x + 8 && x < kWidth; ++x) {
            const std::size_t i = static_cast<std::size_t>((y * kWidth + x) * 3);
            pixels[i] = static_cast<std::uint8_t>(230U - static_cast<unsigned>(variant % 5) * 9U);
            pixels[i + 1U] = static_cast<std::uint8_t>((variant * 37 + x) & 0xFF);
            pixels[i + 2U] = static_cast<std::uint8_t>((variant * 53 + y) & 0xFF);
        }
    }
    return Frame(1, frame_id, generation, static_cast<fogrescue::core::TimeNs>(frame_id) * 1000,
                 static_cast<fogrescue::core::TimeNs>(frame_id) * 1000 + 50,
                 ObservationSource::kScreenCapture, kWidth, kHeight, PixelFormat::kRgb8,
                 std::move(pixels));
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
        config.compression = FrameStoreCompression::kRawOnly;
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
        FOGRE_CHECK(stats.frames_compressed == 0U);
        FOGRE_CHECK(stats.payload_bytes_written == frame1.byte_size() + frame2.byte_size());
        FOGRE_CHECK(stats.stored_payload_bytes_written == frame1.byte_size() + frame2.byte_size());
        FOGRE_CHECK(stats.active_records == 2U);
        FOGRE_CHECK(stats.current_bytes ==
                    16U + 2U * 112U + frame1.byte_size() + frame2.byte_size());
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
            FOGRE_CHECK(info1->codec == FrameCodec::kRaw);
            FOGRE_CHECK(info1->stored_bytes == frame1.byte_size());
            FOGRE_CHECK(info1->stored_crc32 == result1.ref.crc32);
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
                static_cast<std::size_t>(info1 != nullptr ? info1->payload_offset : 16U + 112U);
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
        const std::uint64_t one_record = 112U + frame.byte_size();
        FrameStoreConfig config;
        config.path = temp_dir / "drop_new.frames.bin";
        config.max_bytes = 16U + 2U * one_record - 1U;
        config.overflow = FrameStoreOverflow::kDropNew;
        config.compression = FrameStoreCompression::kRawOnly;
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
        const std::uint64_t one_record = 112U + frame0.byte_size();
        FrameStoreConfig config;
        config.path = temp_dir / "ring.frames.bin";
        config.max_bytes = 16U + 4U * one_record;
        config.overflow = FrameStoreOverflow::kDropOldest;
        config.compression = FrameStoreCompression::kRawOnly;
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
        too_small.max_bytes = 16U + 112U + 4U;
        too_small.compression = FrameStoreCompression::kRawOnly;
        ExperimentFrameStore small_store(too_small);
        const auto too_big = small_store.store(frame);
        FOGRE_CHECK(too_big.status == FrameStoreStoreStatus::kDroppedBudget);
        FOGRE_CHECK(small_store.stats().frames_dropped_budget == 1U);
        FOGRE_CHECK(small_store.healthy());

        FrameStoreConfig bad_compression;
        bad_compression.path = temp_dir / "bad_compression.frames.bin";
        bad_compression.max_bytes = 4096U;
        bad_compression.compression = static_cast<FrameStoreCompression>(99);
        FOGRE_CHECK(throws_invalid_argument([&] { ExperimentFrameStore failed(bad_compression); }));
    }

    // FRSQ lossless compression: flat/smooth synthetic frames shrink on disk,
    // raw fallback keeps incompressible frames bounded, and the reader restores
    // bit-exact pixels with both stored and raw CRC verification.
    {
        const auto compressed_path = temp_dir / "compressed.frames.bin";
        constexpr int kWidth = 64;
        constexpr int kHeight = 48;
        std::vector<std::uint8_t> smooth(static_cast<std::size_t>(kWidth * kHeight * 3));
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < kWidth; ++x) {
                const std::size_t index = static_cast<std::size_t>((y * kWidth + x) * 3);
                smooth[index] = static_cast<std::uint8_t>(40 + x / 4);
                smooth[index + 1U] = static_cast<std::uint8_t>(50 + y / 4);
                smooth[index + 2U] = static_cast<std::uint8_t>(60 + (x + y) / 8);
            }
        }
        const Frame smooth_frame(1, 77, 3, 1000, 1050, ObservationSource::kScreenCapture, kWidth,
                                 kHeight, PixelFormat::kRgb8, smooth);
        std::vector<std::uint8_t> noise(static_cast<std::size_t>(32 * 32 * 3));
        std::uint32_t state = 0x12345678U;
        for (auto& byte : noise) {
            state = state * 1664525U + 1013904223U;
            byte = static_cast<std::uint8_t>((state >> 16U) & 0xFFU);
        }
        const Frame noise_frame(1, 78, 3, 2000, 2050, ObservationSource::kVirtualCamera, 32, 32,
                                PixelFormat::kRgb8, noise);
        const Frame flat_gray(1, 79, 3, 3000, 3050, ObservationSource::kScreenCapture, 16, 16,
                              PixelFormat::kGray8, std::vector<std::uint8_t>(16U * 16U, 0x33U));
        FrameStoreConfig config;
        config.path = compressed_path;
        config.max_bytes = 1024U * 1024U;
        ExperimentFrameStore store(config);
        const auto r1 = store.store(smooth_frame);
        const auto r2 = store.store(noise_frame);
        const auto r3 = store.store(flat_gray);
        FOGRE_CHECK(r1.status == FrameStoreStoreStatus::kStored);
        FOGRE_CHECK(r2.status == FrameStoreStoreStatus::kStored);
        FOGRE_CHECK(r3.status == FrameStoreStoreStatus::kStored);
        FOGRE_CHECK(r1.ref.payload_bytes == smooth_frame.byte_size());
        const auto stats = store.stats();
        FOGRE_CHECK(stats.frames_stored == 3U);
        FOGRE_CHECK(stats.frames_compressed == 2U);
        FOGRE_CHECK(stats.payload_bytes_written ==
                    smooth_frame.byte_size() + noise_frame.byte_size() + flat_gray.byte_size());
        FOGRE_CHECK(stats.stored_payload_bytes_written < stats.payload_bytes_written);
        store.close();

        FrameStoreReader reader(compressed_path);
        const auto* smooth_info = reader.find_record(0);
        const auto* noise_info = reader.find_record(1);
        const auto* gray_info = reader.find_record(2);
        FOGRE_CHECK(smooth_info != nullptr && noise_info != nullptr && gray_info != nullptr);
        if (smooth_info != nullptr && noise_info != nullptr && gray_info != nullptr) {
            FOGRE_CHECK(smooth_info->codec == FrameCodec::kFrsq);
            FOGRE_CHECK(smooth_info->payload_bytes == smooth_frame.byte_size());
            FOGRE_CHECK(smooth_info->stored_bytes < smooth_info->payload_bytes);
            FOGRE_CHECK(smooth_info->payload_crc32 == r1.ref.crc32);
            FOGRE_CHECK(noise_info->codec == FrameCodec::kRaw);
            FOGRE_CHECK(noise_info->stored_bytes == noise_info->payload_bytes);
            FOGRE_CHECK(gray_info->codec == FrameCodec::kFrsq);
            FOGRE_CHECK(gray_info->stored_bytes < gray_info->payload_bytes);
            const auto smooth_payload = reader.read_payload(*smooth_info);
            FOGRE_CHECK(smooth_payload == smooth);
            const auto noise_payload = reader.read_payload(*noise_info);
            FOGRE_CHECK(noise_payload == noise);
            const auto gray_payload = reader.read_payload(*gray_info);
            FOGRE_CHECK(gray_payload == std::vector<std::uint8_t>(16U * 16U, 0x33U));
            FOGRE_CHECK(reader.file_size() == 16U + 3U * 112U + smooth_info->stored_bytes +
                                                  noise_info->stored_bytes +
                                                  gray_info->stored_bytes);
        }

        std::vector<std::uint8_t> bytes;
        {
            std::ifstream in(compressed_path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        FOGRE_CHECK(!bytes.empty());
        // Header-level validation: unknown codec or non-zero reserved field.
        if (smooth_info != nullptr && bytes.size() > 16U + 112U) {
            const auto bad_codec_path = temp_dir / "bad_codec.frames.bin";
            auto bad_codec = bytes;
            bad_codec[16U + 88U] = 9U;
            std::ofstream out(bad_codec_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<char const*>(bad_codec.data()),
                      static_cast<std::streamsize>(bad_codec.size()));
            out.close();
            FOGRE_CHECK(throws_frame_store_error([&] { (void)FrameStoreReader(bad_codec_path); }));

            const auto nonzero_reserved_path = temp_dir / "reserved.frames.bin";
            auto nonzero_reserved = bytes;
            nonzero_reserved[16U + 104U] = 1U;
            std::ofstream out2(nonzero_reserved_path, std::ios::binary | std::ios::trunc);
            out2.write(reinterpret_cast<char const*>(nonzero_reserved.data()),
                       static_cast<std::streamsize>(nonzero_reserved.size()));
            out2.close();
            FOGRE_CHECK(
                throws_frame_store_error([&] { (void)FrameStoreReader(nonzero_reserved_path); }));

            // Corrupting stored bytes fails stored CRC; corrupting logical raw CRC
            // is only detected after decompression.
            const auto corrupt_stored_path = temp_dir / "corrupt_stored.frames.bin";
            auto corrupt_stored = bytes;
            corrupt_stored[static_cast<std::size_t>(smooth_info->payload_offset)] ^= 0xFFU;
            std::ofstream out3(corrupt_stored_path, std::ios::binary | std::ios::trunc);
            out3.write(reinterpret_cast<char const*>(corrupt_stored.data()),
                       static_cast<std::streamsize>(corrupt_stored.size()));
            out3.close();
            FrameStoreReader corrupt_stored_reader(corrupt_stored_path);
            const auto* corrupted = corrupt_stored_reader.find_record(0);
            FOGRE_CHECK(corrupted != nullptr);
            if (corrupted != nullptr) {
                FOGRE_CHECK(throws_frame_store_error(
                    [&] { (void)corrupt_stored_reader.read_payload(*corrupted); }));
            }

            const auto wrong_raw_crc_path = temp_dir / "wrong_raw_crc.frames.bin";
            auto wrong_raw_crc = bytes;
            wrong_raw_crc[16U + 68U] ^= 0x01U;
            std::ofstream out4(wrong_raw_crc_path, std::ios::binary | std::ios::trunc);
            out4.write(reinterpret_cast<char const*>(wrong_raw_crc.data()),
                       static_cast<std::streamsize>(wrong_raw_crc.size()));
            out4.close();
            FrameStoreReader wrong_raw_crc_reader(wrong_raw_crc_path);
            const auto* wrong_crc_record = wrong_raw_crc_reader.find_record(0);
            FOGRE_CHECK(wrong_crc_record != nullptr);
            if (wrong_crc_record != nullptr) {
                bool crc_error = false;
                try {
                    (void)wrong_raw_crc_reader.read_payload(*wrong_crc_record);
                } catch (FrameStoreError const& error) {
                    crc_error = std::string(error.what()).find("CRC mismatch") != std::string::npos;
                }
                FOGRE_CHECK(crc_error);
            }
        }
    }

    // Backward compatibility: legacy FGFS v1 files (88-byte raw records) remain
    // readable by FrameStoreReader.
    {
        const auto v2_path = temp_dir / "v2_raw.frames.bin";
        const Frame frame1 = make_frame(201, 2, 5, 4, PixelFormat::kRgb8, 6);
        const Frame frame2 = make_frame(202, 2, 3, 2, PixelFormat::kGray8, 7);
        {
            FrameStoreConfig config;
            config.path = v2_path;
            config.max_bytes = 4096U;
            config.compression = FrameStoreCompression::kRawOnly;
            ExperimentFrameStore store(config);
            FOGRE_CHECK(store.store(frame1).status == FrameStoreStoreStatus::kStored);
            FOGRE_CHECK(store.store(frame2).status == FrameStoreStoreStatus::kStored);
        }
        std::vector<std::uint8_t> v2;
        {
            std::ifstream in(v2_path, std::ios::binary);
            v2.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        auto read_u64_le = [](std::vector<std::uint8_t> const& data, std::size_t offset) {
            std::uint64_t value = 0;
            for (std::size_t i = 0; i < 8U; ++i) {
                value |= static_cast<std::uint64_t>(data[offset + i]) << (8U * i);
            }
            return value;
        };
        std::vector<std::uint8_t> v1(v2.begin(), v2.begin() + 16);
        v1[4] = 1U;
        v1[5] = 0U;
        v1[6] = 0U;
        v1[7] = 0U;
        std::size_t pos = 16;
        while (pos + 112U <= v2.size()) {
            const std::uint64_t payload_bytes = read_u64_le(v2, pos + 72U);
            v1.insert(v1.end(), v2.begin() + static_cast<std::ptrdiff_t>(pos),
                      v2.begin() + static_cast<std::ptrdiff_t>(pos + 88U));
            v1[v1.size() - 88U + 4U] = 88U;
            v1[v1.size() - 88U + 5U] = 0U;
            v1[v1.size() - 88U + 6U] = 0U;
            v1[v1.size() - 88U + 7U] = 0U;
            v1.insert(v1.end(), v2.begin() + static_cast<std::ptrdiff_t>(pos + 112U),
                      v2.begin() + static_cast<std::ptrdiff_t>(pos + 112U + payload_bytes));
            pos += 112U + static_cast<std::size_t>(payload_bytes);
        }
        FOGRE_CHECK(pos == v2.size());
        const auto v1_path = temp_dir / "legacy_v1.frames.bin";
        {
            std::ofstream out(v1_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<char const*>(v1.data()),
                      static_cast<std::streamsize>(v1.size()));
        }
        FrameStoreReader reader(v1_path);
        FOGRE_CHECK(reader.record_count() == 2U);
        const auto* legacy1 = reader.find_record(0);
        const auto* legacy2 = reader.find_record(1);
        FOGRE_CHECK(legacy1 != nullptr && legacy2 != nullptr);
        if (legacy1 != nullptr && legacy2 != nullptr) {
            FOGRE_CHECK(legacy1->codec == FrameCodec::kRaw);
            FOGRE_CHECK(legacy1->stored_bytes == frame1.byte_size());
            FOGRE_CHECK(
                reader.read_payload(*legacy1) ==
                std::vector<std::uint8_t>(frame1.data(), frame1.data() + frame1.byte_size()));
            FOGRE_CHECK(
                reader.read_payload(*legacy2) ==
                std::vector<std::uint8_t>(frame2.data(), frame2.data() + frame2.byte_size()));
        }
        // Legacy v2 files (112-byte records, raw/FRSQ only) remain readable.
        const auto legacy_v2_path = temp_dir / "legacy_v2.frames.bin";
        {
            auto v2_bytes = v2;
            v2_bytes[4] = 2U;
            v2_bytes[5] = 0U;
            v2_bytes[6] = 0U;
            v2_bytes[7] = 0U;
            std::ofstream out(legacy_v2_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<char const*>(v2_bytes.data()),
                      static_cast<std::streamsize>(v2_bytes.size()));
        }
        FrameStoreReader v2_reader(legacy_v2_path);
        FOGRE_CHECK(v2_reader.record_count() == 2U);
        if (const auto* v2_record = v2_reader.find_record(0); v2_record != nullptr) {
            FOGRE_CHECK(v2_record->codec == FrameCodec::kRaw);
            FOGRE_CHECK(
                v2_reader.read_payload(*v2_record) ==
                std::vector<std::uint8_t>(frame1.data(), frame1.data() + frame1.byte_size()));
        }
    }

    // Inter-frame FRSQ: codec selection, max_inter_frames GOP keyframes,
    // sequential/random chain reads and intra-only mode.
    {
        std::vector<Frame> frames;
        for (int i = 0; i < 5; ++i) {
            frames.push_back(make_inter_frame(300U + static_cast<std::uint64_t>(i), 5U, i));
        }
        const auto inter_path = temp_dir / "inter_gop.frames.bin";
        FrameStoreConfig config;
        config.path = inter_path;
        config.max_bytes = 1024U * 1024U;
        config.compression = FrameStoreCompression::kAutoFrsqInter;
        config.max_inter_frames = 2U;
        ExperimentFrameStore store(config);
        for (const auto& frame : frames) {
            const auto result = store.store(frame);
            FOGRE_CHECK(result.status == FrameStoreStoreStatus::kStored);
        }
        const auto stats = store.stats();
        FOGRE_CHECK(stats.frames_stored == 5U);
        FOGRE_CHECK(stats.frames_compressed == 5U);
        FOGRE_CHECK(stats.frames_inter == 3U);
        FOGRE_CHECK(stats.stored_payload_bytes_written < stats.payload_bytes_written);
        store.close();
        FrameStoreReader reader(inter_path);
        FOGRE_CHECK(reader.record_count() == 5U);
        const auto& records = reader.records();
        if (records.size() == 5U) {
            FOGRE_CHECK(records[0].codec == FrameCodec::kFrsq);
            FOGRE_CHECK(records[1].codec == FrameCodec::kFrsqInter);
            FOGRE_CHECK(records[2].codec == FrameCodec::kFrsqInter);
            FOGRE_CHECK(records[3].codec == FrameCodec::kFrsq);
            FOGRE_CHECK(records[4].codec == FrameCodec::kFrsqInter);
        }
        for (std::uint64_t index : {3U, 0U, 2U, 1U, 4U, 1U, 2U}) {
            const auto* info = reader.find_record(index);
            FOGRE_CHECK(info != nullptr);
            if (info != nullptr) {
                const auto payload = reader.read_payload(*info);
                const Frame& expected = frames[static_cast<std::size_t>(index)];
                FOGRE_CHECK(payload ==
                            std::vector<std::uint8_t>(expected.data(),
                                                      expected.data() + expected.byte_size()));
            }
        }

        // A v2 file cannot claim the v3 inter codec.
        FrameStoreReader inter_reader(inter_path);
        FOGRE_CHECK(inter_reader.record_count() == 5U);
        std::vector<std::uint8_t> inter_bytes;
        {
            std::ifstream in(inter_path, std::ios::binary);
            inter_bytes.assign(std::istreambuf_iterator<char>(in),
                               std::istreambuf_iterator<char>());
        }
        inter_bytes[4] = 2U;
        const auto wrong_version_path = temp_dir / "inter_in_v2.frames.bin";
        {
            std::ofstream out(wrong_version_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<char const*>(inter_bytes.data()),
                      static_cast<std::streamsize>(inter_bytes.size()));
        }
        FOGRE_CHECK(throws_frame_store_error([&] { (void)FrameStoreReader(wrong_version_path); }));

        // An inter record cannot start a stream (no reference frame).
        auto leading_inter = inter_bytes;
        leading_inter[16U + 88U] = static_cast<std::uint8_t>(FrameCodec::kFrsqInter);
        leading_inter[16U + 89U] = 0U;
        leading_inter[16U + 90U] = 0U;
        leading_inter[16U + 91U] = 0U;
        const auto leading_inter_path = temp_dir / "leading_inter.frames.bin";
        {
            std::ofstream out(leading_inter_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<char const*>(leading_inter.data()),
                      static_cast<std::streamsize>(leading_inter.size()));
        }
        FOGRE_CHECK(throws_frame_store_error([&] { (void)FrameStoreReader(leading_inter_path); }));

        // Intra-only mode never emits inter records even on identical frames.
        const auto intra_path = temp_dir / "intra_only.frames.bin";
        FrameStoreConfig intra_config;
        intra_config.path = intra_path;
        intra_config.max_bytes = 1024U * 1024U;
        intra_config.compression = FrameStoreCompression::kAutoFrsq;
        ExperimentFrameStore intra_store(intra_config);
        FOGRE_CHECK(intra_store.store(frames[0]).status == FrameStoreStoreStatus::kStored);
        FOGRE_CHECK(intra_store.store(frames[1]).status == FrameStoreStoreStatus::kStored);
        FOGRE_CHECK(intra_store.stats().frames_inter == 0U);
        intra_store.close();
        FrameStoreReader intra_reader(intra_path);
        FOGRE_CHECK(intra_reader.records().size() == 2U);
        if (intra_reader.records().size() == 2U) {
            FOGRE_CHECK(intra_reader.records()[0].codec == FrameCodec::kFrsq);
            FOGRE_CHECK(intra_reader.records()[1].codec == FrameCodec::kFrsq);
        }
    }

    // Bounded drop_oldest compaction keeps inter-frame chains decodable: evicted
    // records are removed at independent keyframe boundaries.
    {
        std::vector<Frame> frames;
        for (int i = 0; i < 5; ++i) {
            frames.push_back(make_inter_frame(400U + static_cast<std::uint64_t>(i), 6U, i));
        }
        const auto measure_path = temp_dir / "inter_measure.frames.bin";
        FrameStoreConfig measure_config;
        measure_config.path = measure_path;
        measure_config.max_bytes = 1024U * 1024U;
        measure_config.compression = FrameStoreCompression::kAutoFrsqInter;
        measure_config.max_inter_frames = 1U;
        {
            ExperimentFrameStore store(measure_config);
            for (const auto& frame : frames) {
                FOGRE_CHECK(store.store(frame).status == FrameStoreStoreStatus::kStored);
            }
        }
        FrameStoreReader measure_reader(measure_path);
        FOGRE_CHECK(measure_reader.record_count() == 5U);
        std::uint64_t first_four_bytes = 16U;
        for (std::size_t i = 0; i < 4U && i < measure_reader.records().size(); ++i) {
            first_four_bytes += 112U + measure_reader.records()[i].stored_bytes;
        }
        const std::uint64_t fifth_total = measure_reader.records().size() >= 5U
                                              ? 112U + measure_reader.records()[4].stored_bytes
                                              : 0U;
        const auto compact_path = temp_dir / "inter_compact.frames.bin";
        FrameStoreConfig compact_config;
        compact_config.path = compact_path;
        compact_config.max_bytes = first_four_bytes + fifth_total - 1U;
        compact_config.overflow = FrameStoreOverflow::kDropOldest;
        compact_config.compression = FrameStoreCompression::kAutoFrsqInter;
        compact_config.max_inter_frames = 1U;
        ExperimentFrameStore compact_store(compact_config);
        for (const auto& frame : frames) {
            FOGRE_CHECK(compact_store.store(frame).status == FrameStoreStoreStatus::kStored);
        }
        const auto compact_stats = compact_store.stats();
        FOGRE_CHECK(compact_stats.frames_stored == 5U);
        FOGRE_CHECK(compact_stats.frames_evicted >= 2U);
        FOGRE_CHECK(compact_stats.current_bytes <= compact_config.max_bytes);
        compact_store.close();
        FrameStoreReader compact_reader(compact_path);
        FOGRE_CHECK(compact_reader.record_count() >= 2U);
        FOGRE_CHECK(compact_reader.find_record(0) == nullptr);
        FOGRE_CHECK(compact_reader.find_record(1) == nullptr);
        FOGRE_CHECK(compact_reader.find_record(4) != nullptr);
        const auto& compact_records = compact_reader.records();
        if (!compact_records.empty()) {
            FOGRE_CHECK(compact_records.front().codec != FrameCodec::kFrsqInter);
        }
        for (const auto& info : compact_records) {
            const auto payload = compact_reader.read_payload(info);
            const auto index = static_cast<std::size_t>(info.frame_id - 400U);
            FOGRE_CHECK(index < frames.size());
            if (index < frames.size()) {
                FOGRE_CHECK(payload == std::vector<std::uint8_t>(
                                           frames[index].data(),
                                           frames[index].data() + frames[index].byte_size()));
            }
        }
    }

    // FRS-42: asynchronous bounded writer drains snapshots in order, preserves
    // inter-frame chains and exposes queued-acceptance/rejection counters.
    {
        const auto async_path = temp_dir / "async.frames.bin";
        std::vector<Frame> frames;
        for (int i = 0; i < 4; ++i) {
            frames.push_back(make_inter_frame(500U + static_cast<std::uint64_t>(i), 7U, i));
        }
        FrameStoreConfig config;
        config.path = async_path;
        config.max_bytes = 1024U * 1024U;
        config.compression = FrameStoreCompression::kAutoFrsqInter;
        config.max_inter_frames = 2U;
        config.async_writes = true;
        ExperimentFrameStore store(config);
        for (std::size_t i = 0; i < frames.size(); ++i) {
            const auto result = store.store(frames[i]);
            FOGRE_CHECK(result.status == FrameStoreStoreStatus::kQueued);
            FOGRE_CHECK(result.ref.record_index == i);
            FOGRE_CHECK(result.ref.payload_bytes == frames[i].byte_size());
            FOGRE_CHECK(result.ref.crc32 == 0U);  // computed asynchronously
        }
        FOGRE_CHECK(store.stats().frames_queued > 0U);
        const auto queued_receipt = store.receipt(0);
        FOGRE_CHECK(queued_receipt.has_value());
        FOGRE_CHECK(queued_receipt.has_value() &&
                    (queued_receipt->state == fogrescue::core::FrameStoreRecordState::kQueued ||
                     queued_receipt->state == fogrescue::core::FrameStoreRecordState::kCommitted));
        FOGRE_CHECK(store.flush());
        FOGRE_CHECK(store.flush());
        const auto stats = store.stats();
        FOGRE_CHECK(stats.frames_stored == frames.size());
        FOGRE_CHECK(stats.frames_queued == 0U);
        FOGRE_CHECK(stats.frames_compressed == frames.size());
        FOGRE_CHECK(stats.frames_inter > 0U);
        FOGRE_CHECK(stats.active_records == frames.size());
        FOGRE_CHECK(stats.stored_payload_bytes_written < stats.payload_bytes_written);
        for (std::size_t i = 0; i < frames.size(); ++i) {
            const auto receipt = store.receipt(i);
            FOGRE_CHECK(receipt.has_value());
            if (receipt.has_value()) {
                FOGRE_CHECK(receipt->state == fogrescue::core::FrameStoreRecordState::kCommitted);
                FOGRE_CHECK(receipt->ref.record_index == i);
                FOGRE_CHECK(receipt->ref.crc32 != 0U);
                FOGRE_CHECK(receipt->ref.stored_bytes > 0U);
            }
        }
        store.close();
        FrameStoreReader reader(async_path);
        FOGRE_CHECK(reader.record_count() == frames.size());
        for (std::size_t i = 0; i < frames.size(); ++i) {
            const auto* info = reader.find_record(i);
            FOGRE_CHECK(info != nullptr);
            if (info != nullptr) {
                const auto payload = reader.read_payload(*info);
                FOGRE_CHECK(payload ==
                            std::vector<std::uint8_t>(frames[i].data(),
                                                      frames[i].data() + frames[i].byte_size()));
            }
        }
    }
    {
        // drop_new precheck rejects the second frame immediately without writing it.
        const auto budget_path = temp_dir / "async_drop_new.frames.bin";
        const Frame frame = make_frame(600, 8, 4, 3, PixelFormat::kRgb8, 9);
        const std::uint64_t one_record = 112U + frame.byte_size();
        FrameStoreConfig config;
        config.path = budget_path;
        config.max_bytes = 16U + one_record;
        config.overflow = FrameStoreOverflow::kDropNew;
        config.compression = FrameStoreCompression::kRawOnly;
        config.async_writes = true;
        ExperimentFrameStore store(config);
        FOGRE_CHECK(store.store(frame).status == FrameStoreStoreStatus::kQueued);
        FOGRE_CHECK(store.store(frame).status == FrameStoreStoreStatus::kDroppedBudget);
        FOGRE_CHECK(store.stats().frames_dropped_budget == 1U);
        FOGRE_CHECK(store.flush());
        const auto stats = store.stats();
        FOGRE_CHECK(stats.frames_stored == 1U);
        FOGRE_CHECK(stats.frames_queued == 0U);
        FOGRE_CHECK(stats.frames_dropped_budget == 1U);
        const auto receipt = store.receipt(0);
        FOGRE_CHECK(receipt.has_value() &&
                    receipt->state == fogrescue::core::FrameStoreRecordState::kCommitted);
        store.close();
        FrameStoreReader reader(budget_path);
        FOGRE_CHECK(reader.record_count() == 1U);
    }
    {
        // Destructor drains queued snapshots even without explicit flush/close.
        const auto drain_path = temp_dir / "async_destructor_drain.frames.bin";
        const Frame frame = make_frame(700, 9, 4, 3, PixelFormat::kRgb8, 11);
        FrameStoreConfig config;
        config.path = drain_path;
        config.max_bytes = 4096U;
        config.compression = FrameStoreCompression::kRawOnly;
        config.async_writes = true;
        config.queue_capacity = 4U;
        {
            ExperimentFrameStore store(config);
            FOGRE_CHECK(store.store(frame).status == FrameStoreStoreStatus::kQueued);
            FOGRE_CHECK(store.store(frame).status == FrameStoreStoreStatus::kQueued);
        }
        FrameStoreReader reader(drain_path);
        FOGRE_CHECK(reader.record_count() == 2U);
        if (const auto* info = reader.find_record(0); info != nullptr) {
            FOGRE_CHECK(reader.read_payload(*info) ==
                        std::vector<std::uint8_t>(frame.data(), frame.data() + frame.byte_size()));
        }
    }

    // FRS-57: bounded drop_oldest eviction marks evicted receipts and keeps
    // the newest committed record queryable.
    {
        const auto evict_path = temp_dir / "async_evict.frames.bin";
        const Frame frame = make_frame(800, 10, 4, 3, PixelFormat::kRgb8, 12);
        const std::uint64_t one_record = 112U + frame.byte_size();
        FrameStoreConfig config;
        config.path = evict_path;
        config.max_bytes = 16U + 2U * one_record;
        config.overflow = FrameStoreOverflow::kDropOldest;
        config.compression = FrameStoreCompression::kRawOnly;
        config.async_writes = true;
        ExperimentFrameStore store(config);
        for (std::uint64_t i = 0; i < 3U; ++i) {
            FOGRE_CHECK(store.store(frame).status == FrameStoreStoreStatus::kQueued);
        }
        FOGRE_CHECK(store.flush());
        const auto stats = store.stats();
        FOGRE_CHECK(stats.frames_stored == 3U);
        FOGRE_CHECK(stats.frames_evicted >= 1U);
        FOGRE_CHECK(stats.active_records <= 2U);
        bool saw_evicted = false;
        bool saw_committed_latest = false;
        for (const auto& receipt : store.receipts()) {
            if (receipt.state == fogrescue::core::FrameStoreRecordState::kEvicted) {
                saw_evicted = true;
            }
            if (receipt.record_index == 2U &&
                receipt.state == fogrescue::core::FrameStoreRecordState::kCommitted) {
                saw_committed_latest = true;
            }
        }
        FOGRE_CHECK(saw_evicted);
        FOGRE_CHECK(saw_committed_latest);
        store.close();
    }

    // FRS-43: safe file replacement never deletes the original before a valid
    // replacement is ready and leaves the original intact on failure.
    {
        const auto target = temp_dir / "replace_target.bin";
        const auto temp_new = temp_dir / "replace_new.tmp";
        {
            std::ofstream out(target, std::ios::binary | std::ios::trunc);
            out << "ORIGINAL";
        }
        {
            std::ofstream out(temp_new, std::ios::binary | std::ios::trunc);
            out << "REPLACEMENT";
        }
        std::error_code error;
        FOGRE_CHECK(fogrescue::core::replace_file_safely(temp_new, target, error));
        {
            std::ifstream in(target, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
            FOGRE_CHECK(content == "REPLACEMENT");
        }
        const auto missing_temp = temp_dir / "replace_missing.tmp";
        FOGRE_CHECK(!fogrescue::core::replace_file_safely(missing_temp, target, error));
        {
            std::ifstream in(target, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
            FOGRE_CHECK(content == "REPLACEMENT");
        }
    }

    std::filesystem::remove_all(temp_dir, ignored);
    return fogrescue::test::summary("test_frame_store");
}
