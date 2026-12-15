// FRSQ lossless frame codec benchmark over real recorded FGFS sidecar frames.
// Usage: fogrescue_frame_codec_bench <experiment.frames.bin> [--gop <N>]
//        [--rewrite <out.frames.bin>]
// Reads raw logical pixels through FrameStoreReader (supports FGFS v1/v2/v3),
// mirrors the FGFS v3 writer's intra/inter selection (max_inter_frames = gop),
// verifies bit-exact decode for every chosen stream, and reports size ratio +
// wall-clock timings. Optional --rewrite re-records the frames into a fresh
// FGFS v3 sidecar to measure the real stored file size.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <optional>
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
                 "usage: fogrescue_frame_codec_bench <frames.bin> [--gop <N>] "
                 "[--rewrite <out.frames.bin>]\n");
}

auto elapsed_ms(Clock::time_point start, Clock::time_point end) -> double
{
    return std::chrono::duration<double, std::milli>(end - start).count();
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
    std::uint32_t gop = 30U;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--rewrite") == 0 && i + 1 < argc) {
            rewrite_path = argv[++i];
        } else if (std::strcmp(argv[i], "--gop") == 0 && i + 1 < argc) {
            const long parsed = std::strtol(argv[++i], nullptr, 10);
            if (parsed < 0 || parsed > 100000) {
                print_usage();
                return 2;
            }
            gop = static_cast<std::uint32_t>(parsed);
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
        std::uint64_t total_intra_encoded = 0;
        std::uint64_t compressed_frames = 0;
        std::uint64_t inter_frames = 0;
        std::uint64_t raw_fallback_frames = 0;
        std::uint64_t decode_failures = 0;
        std::uint64_t roundtrip_failures = 0;
        double compress_ms = 0.0;
        double decompress_ms = 0.0;
        double intra_compress_ms = 0.0;
        double inter_compress_ms = 0.0;
        double intra_decompress_ms = 0.0;
        double inter_decompress_ms = 0.0;
        std::uint64_t max_raw = 0;
        std::uint64_t max_encoded = 0;

        std::optional<std::vector<std::uint8_t>> previous_raw;
        int previous_width = 0;
        int previous_height = 0;
        fogrescue::core::PixelFormat previous_format = fogrescue::core::PixelFormat::kRgb8;
        std::uint32_t inter_chain = 0U;
        for (const auto& record : records) {
            const std::vector<std::uint8_t> raw = reader.read_payload(record);
            total_raw += raw.size();
            total_v1_size += 88U + raw.size();
            max_raw = std::max<std::uint64_t>(max_raw, raw.size());

            const auto intra_start = Clock::now();
            const auto intra = fogrescue::core::frsq_compress(raw, record.width, record.height,
                                                              record.pixel_format);
            const auto intra_end = Clock::now();
            const double intra_ms = elapsed_ms(intra_start, intra_end);
            intra_compress_ms += intra_ms;
            compress_ms += intra_ms;
            total_intra_encoded += intra.has_value() ? intra->size() : raw.size();

            std::optional<std::vector<std::uint8_t>> inter;
            const bool can_inter =
                gop > 0U && inter_chain < gop && previous_raw.has_value() &&
                previous_raw->size() == raw.size() && previous_width == record.width &&
                previous_height == record.height && previous_format == record.pixel_format;
            if (can_inter) {
                const auto inter_start = Clock::now();
                inter = fogrescue::core::frsq_compress_inter(raw, *previous_raw, record.width,
                                                             record.height, record.pixel_format);
                const auto inter_end = Clock::now();
                const double inter_ms = elapsed_ms(inter_start, inter_end);
                inter_compress_ms += inter_ms;
                compress_ms += inter_ms;
            }
            const bool choose_inter =
                inter.has_value() && (!intra.has_value() || inter->size() < intra->size());
            if (choose_inter) {
                inter_frames++;
                compressed_frames++;
                inter_chain++;
                total_encoded += inter->size();
                max_encoded = std::max<std::uint64_t>(max_encoded, inter->size());
                const auto decode_start = Clock::now();
                try {
                    const auto decoded = fogrescue::core::frsq_decompress_inter(
                        *inter, *previous_raw, raw.size(), record.width, record.height,
                        record.pixel_format);
                    const auto decode_end = Clock::now();
                    const double decode_ms = elapsed_ms(decode_start, decode_end);
                    decompress_ms += decode_ms;
                    inter_decompress_ms += decode_ms;
                    if (decoded != raw) {
                        roundtrip_failures++;
                    }
                } catch (const std::exception& error) {
                    decode_failures++;
                    std::fprintf(stderr, "record %llu inter decode failed: %s\n",
                                 static_cast<unsigned long long>(record.record_index),
                                 error.what());
                }
            } else if (intra.has_value()) {
                compressed_frames++;
                inter_chain = 0U;
                total_encoded += intra->size();
                max_encoded = std::max<std::uint64_t>(max_encoded, intra->size());
                const auto decode_start = Clock::now();
                try {
                    const auto decoded = fogrescue::core::frsq_decompress(
                        *intra, raw.size(), record.width, record.height, record.pixel_format);
                    const auto decode_end = Clock::now();
                    const double decode_ms = elapsed_ms(decode_start, decode_end);
                    decompress_ms += decode_ms;
                    intra_decompress_ms += decode_ms;
                    if (decoded != raw) {
                        roundtrip_failures++;
                    }
                } catch (const std::exception& error) {
                    decode_failures++;
                    std::fprintf(stderr, "record %llu intra decode failed: %s\n",
                                 static_cast<unsigned long long>(record.record_index),
                                 error.what());
                }
            } else {
                raw_fallback_frames++;
                inter_chain = 0U;
                total_encoded += raw.size();
                max_encoded = std::max<std::uint64_t>(max_encoded, raw.size());
            }
            previous_raw = raw;
            previous_width = record.width;
            previous_height = record.height;
            previous_format = record.pixel_format;
        }

        std::uint64_t rewrite_size = 0;
        if (!rewrite_path.empty()) {
            std::error_code ignored;
            std::filesystem::remove(rewrite_path, ignored);
            fogrescue::core::FrameStoreConfig config;
            config.path = rewrite_path;
            config.max_bytes = 1ULL << 30;
            config.overflow = fogrescue::core::FrameStoreOverflow::kDropNew;
            config.compression = fogrescue::core::FrameStoreCompression::kAutoFrsqInter;
            config.max_inter_frames = gop;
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
        const double intra_ratio = total_raw > 0 ? static_cast<double>(total_raw) /
                                                       static_cast<double>(total_intra_encoded)
                                                 : 0.0;
        std::printf("frames=%zu format=%s size=%dx%d gop=%u\n", records.size(),
                    pixel_format_name(records.front().pixel_format), records.front().width,
                    records.front().height, static_cast<unsigned>(gop));
        std::printf("raw_bytes=%llu encoded_bytes=%llu ratio=%.3fx saved=%.2f%%\n",
                    static_cast<unsigned long long>(total_raw),
                    static_cast<unsigned long long>(total_encoded), ratio,
                    total_raw > 0 ? 100.0 * (1.0 - static_cast<double>(total_encoded) /
                                                       static_cast<double>(total_raw))
                                  : 0.0);
        std::printf("intra_only_encoded_bytes=%llu intra_ratio=%.3fx size_vs_intra=%.3fx\n",
                    static_cast<unsigned long long>(total_intra_encoded), intra_ratio,
                    total_encoded > 0 ? static_cast<double>(total_intra_encoded) /
                                            static_cast<double>(total_encoded)
                                      : 0.0);
        std::printf(
            "compressed_frames=%llu inter_frames=%llu raw_fallback_frames=%llu/%zu "
            "max_raw=%llu max_encoded=%llu\n",
            static_cast<unsigned long long>(compressed_frames),
            static_cast<unsigned long long>(inter_frames),
            static_cast<unsigned long long>(raw_fallback_frames), records.size(),
            static_cast<unsigned long long>(max_raw), static_cast<unsigned long long>(max_encoded));
        std::printf("legacy_v1_file_bytes=%llu estimated_v3_file_bytes=%llu",
                    static_cast<unsigned long long>(total_v1_size + 16U),
                    static_cast<unsigned long long>(total_encoded + 16U + 112U * records.size()));
        if (rewrite_size > 0) {
            std::printf(" rewrite_v3_file_bytes=%llu",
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
        std::printf(
            "intra_compress_ms=%.2f inter_compress_ms=%.2f "
            "intra_decompress_ms=%.2f inter_decompress_ms=%.2f\n",
            intra_compress_ms, inter_compress_ms, intra_decompress_ms, inter_decompress_ms);
        std::printf("decode_failures=%llu roundtrip_failures=%llu\n",
                    static_cast<unsigned long long>(decode_failures),
                    static_cast<unsigned long long>(roundtrip_failures));
        return decode_failures == 0 && roundtrip_failures == 0 ? 0 : 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "error: %s\n", error.what());
        return 1;
    }
}
