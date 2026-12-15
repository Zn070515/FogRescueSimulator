// FRSQ lossless frame codec benchmark over real recorded FGFS sidecar frames.
// Usage: fogrescue_frame_codec_bench <experiment.frames.bin> [--rewrite <out.frames.bin>]
// Reads raw logical pixels through FrameStoreReader (supports FGFS v1/v2),
// compresses every frame with frsq_compress, verifies bit-exact decode, and
// reports size ratio + wall-clock timings. Optional --rewrite re-records the
// frames into a fresh FGFS v2 sidecar to measure the real stored file size.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "fogrescue/core/frame_codec.hpp"
#include "fogrescue/core/frame_store.hpp"
#include "fogrescue/core/observation.hpp"

namespace {

using Clock = std::chrono::steady_clock;

auto pixel_format_name(fogrescue::core::PixelFormat format) -> char const*
{
    switch (format) {
        case fogrescue::core::PixelFormat::kRgb8:
            return "rgb8";
        case fogrescue::core::PixelFormat::kBgr8:
            return "bgr8";
        case fogrescue::core::PixelFormat::kGray8:
            return "gray8";
    }
    return "unknown";
}

void print_usage()
{
    std::fprintf(stderr,
                 "usage: fogrescue_frame_codec_bench <frames.bin> [--rewrite <out.frames.bin>]\n");
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        print_usage();
        return 2;
    }
    const std::filesystem::path input_path = argv[1];
    std::filesystem::path rewrite_path;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--rewrite") == 0 && i + 1 < argc) {
            rewrite_path = argv[++i];
        } else {
            print_usage();
            return 2;
        }
    }
    try {
        fogrescue::core::FrameStoreReader reader(input_path);
        const auto& records = reader.records();
        if (records.empty()) {
            std::fprintf(stderr, "no records in %s\n", input_path.string().c_str());
            return 1;
        }
        std::uint64_t total_raw = 0;
        std::uint64_t total_encoded = 0;
        std::uint64_t total_v1_size = 0;
        std::uint64_t compressed_frames = 0;
        std::uint64_t decode_failures = 0;
        std::uint64_t roundtrip_failures = 0;
        double compress_ms = 0.0;
        double decompress_ms = 0.0;
        std::uint64_t max_raw = 0;
        std::uint64_t max_encoded = 0;

        for (const auto& record : records) {
            const auto raw = reader.read_payload(record);
            total_raw += raw.size();
            total_v1_size += 88U + raw.size();
            max_raw = std::max<std::uint64_t>(max_raw, raw.size());
            const auto start_compress = Clock::now();
            const auto encoded = fogrescue::core::frsq_compress(raw, record.width, record.height,
                                                                record.pixel_format);
            const auto end_compress = Clock::now();
            compress_ms +=
                std::chrono::duration<double, std::milli>(end_compress - start_compress).count();
            if (encoded.has_value()) {
                compressed_frames++;
                total_encoded += encoded->size();
                max_encoded = std::max<std::uint64_t>(max_encoded, encoded->size());
                const auto start_decode = Clock::now();
                try {
                    const auto decoded = fogrescue::core::frsq_decompress(
                        *encoded, raw.size(), record.width, record.height, record.pixel_format);
                    const auto end_decode = Clock::now();
                    decompress_ms +=
                        std::chrono::duration<double, std::milli>(end_decode - start_decode)
                            .count();
                    if (decoded != raw) {
                        roundtrip_failures++;
                    }
                } catch (const std::exception& error) {
                    decode_failures++;
                    std::fprintf(stderr, "record %llu decode failed: %s\n",
                                 static_cast<unsigned long long>(record.record_index),
                                 error.what());
                }
            } else {
                total_encoded += raw.size();
                max_encoded = std::max<std::uint64_t>(max_encoded, raw.size());
            }
        }

        std::uint64_t rewrite_size = 0;
        if (!rewrite_path.empty()) {
            std::error_code ignored;
            std::filesystem::remove(rewrite_path, ignored);
            fogrescue::core::FrameStoreConfig config;
            config.path = rewrite_path;
            config.max_bytes = 1ULL << 30;
            config.overflow = fogrescue::core::FrameStoreOverflow::kDropNew;
            config.compression = fogrescue::core::FrameStoreCompression::kAutoFrsq;
            fogrescue::core::ExperimentFrameStore store(config);
            for (const auto& record : records) {
                const auto raw = reader.read_payload(record);
                fogrescue::core::Frame frame(1U, record.frame_id, record.session_generation,
                                             record.capture_time_ns, record.delivery_time_ns,
                                             fogrescue::core::ObservationSource::kScreenCapture,
                                             record.width, record.height, record.pixel_format, raw);
                const auto result = store.store(frame);
                if (result.status != fogrescue::core::FrameStoreStoreStatus::kStored) {
                    std::fprintf(stderr, "rewrite store failed at record %llu\n",
                                 static_cast<unsigned long long>(record.record_index));
                    return 1;
                }
            }
            store.close();
            rewrite_size = std::filesystem::file_size(rewrite_path);
        }

        const double ratio =
            total_raw > 0 ? static_cast<double>(total_raw) / static_cast<double>(total_encoded)
                          : 0.0;
        std::printf("frames=%zu format=%s size=%dx%d\n", records.size(),
                    pixel_format_name(records.front().pixel_format), records.front().width,
                    records.front().height);
        std::printf("raw_bytes=%llu encoded_bytes=%llu ratio=%.3fx saved=%.2f%%\n",
                    static_cast<unsigned long long>(total_raw),
                    static_cast<unsigned long long>(total_encoded), ratio,
                    total_raw > 0 ? 100.0 * (1.0 - static_cast<double>(total_encoded) /
                                                       static_cast<double>(total_raw))
                                  : 0.0);
        std::printf("compressed_frames=%llu/%zu max_raw=%llu max_encoded=%llu\n",
                    static_cast<unsigned long long>(compressed_frames), records.size(),
                    static_cast<unsigned long long>(max_raw),
                    static_cast<unsigned long long>(max_encoded));
        std::printf("legacy_v1_file_bytes=%llu estimated_v2_file_bytes=%llu",
                    static_cast<unsigned long long>(total_v1_size + 16U),
                    static_cast<unsigned long long>(total_encoded + 16U + 112U * records.size()));
        if (rewrite_size > 0) {
            std::printf(" rewrite_v2_file_bytes=%llu",
                        static_cast<unsigned long long>(rewrite_size));
        }
        std::printf(
            "\ncompress_ms=%.2f decompress_ms=%.2f compress_mb_s=%.1f decompress_mb_s=%.1f\n",
            compress_ms, decompress_ms,
            compress_ms > 0.0
                ? (static_cast<double>(total_raw) / (1024.0 * 1024.0)) / (compress_ms / 1000.0)
                : 0.0,
            decompress_ms > 0.0
                ? (static_cast<double>(total_raw) / (1024.0 * 1024.0)) / (decompress_ms / 1000.0)
                : 0.0);
        std::printf("decode_failures=%llu roundtrip_failures=%llu\n",
                    static_cast<unsigned long long>(decode_failures),
                    static_cast<unsigned long long>(roundtrip_failures));
        return decode_failures == 0 && roundtrip_failures == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "error: %s\n", error.what());
        return 1;
    }
}
