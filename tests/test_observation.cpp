// Acceptance A06/A07 support: immutable observation frames, session binding, debug isolation.
#include <limits>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "fogrescue/core/checked_math.hpp"
#include "fogrescue/core/observation.hpp"

using fogrescue::core::DebugDetection;
using fogrescue::core::DebugOutput;
using fogrescue::core::Frame;
using fogrescue::core::ObservationBundle;
using fogrescue::core::ObservationSource;
using fogrescue::core::pixel_format_channels;
using fogrescue::core::PixelFormat;
using fogrescue::core::TimeNs;

namespace {

template <typename Fn>
bool throws_overflow(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (std::overflow_error const&) {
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

Frame make_gray_frame(std::uint64_t frame_id, std::uint64_t generation, TimeNs capture,
                      TimeNs delivery, std::vector<std::uint8_t> pixels, int width = 4,
                      int height = 2)
{
    return Frame(1, frame_id, generation, capture, delivery, ObservationSource::kVirtualCamera,
                 width, height, PixelFormat::kGray8, std::move(pixels));
}

}  // namespace

int main()
{
    FOGRE_CHECK(pixel_format_channels(PixelFormat::kRgb8) == 3);
    FOGRE_CHECK(pixel_format_channels(PixelFormat::kBgr8) == 3);
    FOGRE_CHECK(pixel_format_channels(PixelFormat::kGray8) == 1);
    FOGRE_CHECK(
        throws_invalid_argument([] { (void)pixel_format_channels(static_cast<PixelFormat>(99)); }));

    std::vector<std::uint8_t> source_pixels{10, 20, 30, 40, 50, 60, 70, 80};
    Frame frame = make_gray_frame(7, 3, 1'000'000, 2'000'000, source_pixels);
    source_pixels[0] = 255;

    FOGRE_CHECK(frame.schema_version() == 1);
    FOGRE_CHECK(frame.frame_id() == 7);
    FOGRE_CHECK(frame.session_generation() == 3);
    FOGRE_CHECK(frame.capture_time_ns() == 1'000'000);
    FOGRE_CHECK(frame.delivery_time_ns() == 2'000'000);
    FOGRE_CHECK(frame.source() == ObservationSource::kVirtualCamera);
    FOGRE_CHECK(frame.width() == 4);
    FOGRE_CHECK(frame.height() == 2);
    FOGRE_CHECK(frame.pixel_format() == PixelFormat::kGray8);
    FOGRE_CHECK(frame.channels() == 1);
    FOGRE_CHECK(frame.stride() == 4);
    FOGRE_CHECK(frame.byte_size() == 8);
    FOGRE_CHECK(frame.data()[0] == 10);
    FOGRE_CHECK(frame.data()[7] == 80);
    FOGRE_CHECK(frame.is_current_for(3));
    FOGRE_CHECK(!frame.is_current_for(2));
    FOGRE_CHECK(!frame.is_current_for(4));

    // Frame copies keep their own immutable buffer.
    std::vector<std::uint8_t> rgb_pixels(2 * 2 * 3, 5);
    Frame rgb(1, 8, 3, 0, 1, ObservationSource::kScreenCapture, 2, 2, PixelFormat::kRgb8,
              rgb_pixels);
    rgb_pixels[0] = 99;
    FOGRE_CHECK(rgb.channels() == 3);
    FOGRE_CHECK(rgb.stride() == 6);
    FOGRE_CHECK(rgb.byte_size() == 12);
    FOGRE_CHECK(rgb.data()[0] == 5);
    FOGRE_CHECK(rgb.source() == ObservationSource::kScreenCapture);

    // Validation errors.
    FOGRE_CHECK(throws_invalid_argument([] {
        (void)Frame(1, 1, 1, 0, 0, ObservationSource::kVirtualCamera, 0, 2, PixelFormat::kGray8,
                    {});
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        (void)Frame(1, 1, 1, 0, 0, ObservationSource::kVirtualCamera, 4, 2, PixelFormat::kGray8,
                    std::vector<std::uint8_t>(7, 0));
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        (void)Frame(1, 1, 1, 5, 4, ObservationSource::kVirtualCamera, 2, 2, PixelFormat::kGray8,
                    std::vector<std::uint8_t>(4, 0));
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        (void)Frame(0, 1, 1, 0, 0, ObservationSource::kVirtualCamera, 2, 2, PixelFormat::kGray8,
                    std::vector<std::uint8_t>(4, 0));
    }));
    FOGRE_CHECK(throws_invalid_argument([] {
        (void)Frame(1, 1, 1, 0, 0, ObservationSource::kVirtualCamera, 2, 2,
                    static_cast<PixelFormat>(42), std::vector<std::uint8_t>(4, 0));
    }));
    FOGRE_CHECK(throws_overflow([] {
        (void)fogrescue::core::checked_pixel_bytes(
            std::numeric_limits<int>::max(), std::numeric_limits<int>::max(),
            std::numeric_limits<std::size_t>::max(), "test image");
    }));
    FOGRE_CHECK(throws_overflow([] {
        (void)fogrescue::core::checked_mul_size(std::numeric_limits<std::size_t>::max(), 2U,
                                                "test tensor");
    }));

    // Observation bundles only expose allowed observation data and are session-checked.
    ObservationBundle empty_bundle;
    empty_bundle.session_generation = 3;
    FOGRE_CHECK(!empty_bundle.has_frame());
    FOGRE_CHECK(empty_bundle.is_current_for(3));
    FOGRE_CHECK(!empty_bundle.is_current_for(2));

    ObservationBundle bundle;
    bundle.session_generation = 3;
    bundle.frame = frame;
    FOGRE_CHECK(bundle.has_frame());
    FOGRE_CHECK(bundle.is_current_for(3));
    FOGRE_CHECK(!bundle.is_current_for(4));

    ObservationBundle stale_bundle;
    stale_bundle.session_generation = 2;
    stale_bundle.frame = frame;  // frame belongs to generation 3
    FOGRE_CHECK(!stale_bundle.is_current_for(3));
    FOGRE_CHECK(!stale_bundle.is_current_for(2));

    // Debug output is separate from the raw observation frame.
    DebugOutput debug = make_debug_output(frame);
    FOGRE_CHECK(debug.source_frame_id == 7);
    FOGRE_CHECK(debug.session_generation == 3);
    FOGRE_CHECK(debug.matches_frame(frame));
    DebugOutput other = make_debug_output(rgb);
    FOGRE_CHECK(!other.matches_frame(frame));
    debug.detections.push_back(DebugDetection{"qr", 0.98, 1.0, 2.0, 3.0, 4.0});
    FOGRE_CHECK(debug.detections.size() == 1);
    FOGRE_CHECK(frame.data()[0] == 10);
    FOGRE_CHECK(frame.byte_size() == 8);
    FOGRE_CHECK(debug.texts.empty());

    return fogrescue::test::summary("test_observation");
}
