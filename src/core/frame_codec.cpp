#include "fogrescue/core/frame_codec.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <vector>

namespace fogrescue::core {
namespace {

constexpr std::uint8_t kTagIndex = 0x00U;   // 00xxxxxx
constexpr std::uint8_t kTagDiff = 0x40U;    // 01xxxxxx
constexpr std::uint8_t kTagLuma = 0x80U;    // 10xxxxxx
constexpr std::uint8_t kTagRun = 0xC0U;     // 11xxxxxx (0x00..0x3D run 1..62)
constexpr std::uint8_t kOpRgb = 0xFEU;      // 11111110
constexpr std::uint8_t kOpRunLong = 0xFFU;  // 11111111 + u32 little-endian run length

auto shortest_signed_delta(std::uint8_t current, std::uint8_t previous) noexcept -> int
{
    int delta = static_cast<int>(current) - static_cast<int>(previous);
    if (delta > 127) {
        delta -= 256;
    } else if (delta < -128) {
        delta += 256;
    }
    return delta;
}

auto add_u8_wrap(std::uint8_t base, int delta) noexcept -> std::uint8_t
{
    return static_cast<std::uint8_t>((static_cast<int>(base) + delta) & 0xFF);
}

auto hash_rgb(std::array<std::uint8_t, 3> const& color) noexcept -> std::size_t
{
    return (static_cast<std::size_t>(color[0]) * 3U + static_cast<std::size_t>(color[1]) * 5U +
            static_cast<std::size_t>(color[2]) * 7U) &
           63U;
}

auto hash_gray(std::uint8_t value) noexcept -> std::size_t
{
    return (static_cast<std::size_t>(value) * 17U) & 63U;
}

auto checked_raw_size(int width, int height, PixelFormat format) -> std::size_t
{
    if (width <= 0 || height <= 0) {
        throw std::invalid_argument("FRSQ dimensions must be positive");
    }
    std::size_t channels = 0;
    if (format == PixelFormat::kGray8) {
        channels = 1;
    } else if (format == PixelFormat::kRgb8 || format == PixelFormat::kBgr8) {
        channels = 3;
    } else {
        throw std::invalid_argument("FRSQ unsupported pixel format");
    }
    const std::size_t w = static_cast<std::size_t>(width);
    const std::size_t h = static_cast<std::size_t>(height);
    if (w > std::numeric_limits<std::size_t>::max() / h / channels) {
        throw std::invalid_argument("FRSQ raw pixel size overflows");
    }
    return w * h * channels;
}

class BoundedWriter
{
   public:
    explicit BoundedWriter(std::size_t limit) : limit_(limit)
    {
        out_.reserve(std::min<std::size_t>(limit, 4096U));
    }

    auto byte(std::uint8_t value) -> bool
    {
        if (out_.size() >= limit_) {
            return false;
        }
        out_.push_back(value);
        return true;
    }

    auto bytes(std::uint8_t a, std::uint8_t b) -> bool
    {
        return byte(a) && byte(b);
    }

    auto bytes(std::uint8_t a, std::uint8_t b, std::uint8_t c) -> bool
    {
        return byte(a) && byte(b) && byte(c);
    }

    auto u32(std::uint32_t value) -> bool
    {
        for (int i = 0; i < 4; ++i) {
            if (!byte(static_cast<std::uint8_t>((value >> (8U * static_cast<unsigned>(i))) &
                                                0xFFU))) {
                return false;
            }
        }
        return true;
    }

    auto take() -> std::vector<std::uint8_t>
    {
        return std::move(out_);
    }

   private:
    std::size_t limit_;
    std::vector<std::uint8_t> out_;
};

template <std::size_t Channels>
class Encoder
{
   public:
    using Color = std::array<std::uint8_t, Channels>;

    Encoder(std::span<const std::uint8_t> raw, std::size_t pixel_count)
        : raw_(raw), pixel_count_(pixel_count), writer_(raw.size() - 1U)
    {
        for (auto& entry : index_) {
            entry.fill(0U);
        }
        previous_.fill(0U);
    }

    auto run() -> std::optional<std::vector<std::uint8_t>>
    {
        const std::size_t total_pixels = pixel_count_;
        std::size_t i = 0;
        while (i < total_pixels) {
            Color current{};
            for (std::size_t c = 0; c < Channels; ++c) {
                current[c] = raw_[i * Channels + c];
            }
            if (current == previous_) {
                std::uint64_t run_length = 1;
                ++i;
                while (i < total_pixels) {
                    bool same = true;
                    for (std::size_t c = 0; c < Channels; ++c) {
                        if (raw_[i * Channels + c] != previous_[c]) {
                            same = false;
                            break;
                        }
                    }
                    if (!same) {
                        break;
                    }
                    ++run_length;
                    ++i;
                }
                if (!emit_run(run_length)) {
                    return std::nullopt;
                }
                continue;
            }
            if (!emit_pixel(current)) {
                return std::nullopt;
            }
            previous_ = current;
            ++i;
        }
        return writer_.take();
    }

   private:
    auto hash(Color const& color) const noexcept -> std::size_t
    {
        if constexpr (Channels == 1U) {
            return hash_gray(color[0]);
        } else {
            return hash_rgb(color);
        }
    }

    auto emit_run(std::uint64_t length) -> bool
    {
        while (length > 0U) {
            if (length <= 62U) {
                if (!writer_.byte(static_cast<std::uint8_t>(kTagRun | (length - 1U)))) {
                    return false;
                }
                length = 0U;
            } else if (length >= 311U) {
                const std::uint64_t chunk = std::min<std::uint64_t>(
                    length, static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()));
                if (!writer_.byte(kOpRunLong) || !writer_.u32(static_cast<std::uint32_t>(chunk))) {
                    return false;
                }
                length -= chunk;
            } else {
                if (!writer_.byte(kTagRun | 61U)) {
                    return false;
                }
                length -= 62U;
            }
        }
        return true;
    }

    auto emit_pixel(Color const& current) -> bool
    {
        const std::size_t slot = hash(current);
        if (index_[slot] == current) {
            return writer_.byte(static_cast<std::uint8_t>(kTagIndex | slot));
        }
        if constexpr (Channels == 1U) {
            const int delta = shortest_signed_delta(current[0], previous_[0]);
            bool ok = false;
            if (delta >= -32 && delta <= 31) {
                ok = writer_.byte(static_cast<std::uint8_t>(kTagDiff | (delta & 0x3F)));
            } else {
                ok = writer_.bytes(kOpRgb, current[0]);
            }
            if (!ok) {
                return false;
            }
            index_[slot] = current;
            return true;
        } else {
            const int dr = shortest_signed_delta(current[0], previous_[0]);
            const int dg = shortest_signed_delta(current[1], previous_[1]);
            const int db = shortest_signed_delta(current[2], previous_[2]);
            if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) {
                const auto op = static_cast<std::uint8_t>(
                    kTagDiff | static_cast<std::uint8_t>((dr + 2) << 4) |
                    static_cast<std::uint8_t>((dg + 2) << 2) | static_cast<std::uint8_t>(db + 2));
                if (!writer_.byte(op)) {
                    return false;
                }
            } else if (dg >= -32 && dg <= 31 && (dr - dg) >= -8 && (dr - dg) <= 7 &&
                       (db - dg) >= -8 && (db - dg) <= 7) {
                const auto first = static_cast<std::uint8_t>(kTagLuma | (dg + 32));
                const auto second = static_cast<std::uint8_t>(((dr - dg + 8) << 4) | (db - dg + 8));
                if (!writer_.bytes(first, second)) {
                    return false;
                }
            } else {
                if (!writer_.bytes(kOpRgb, current[0], current[1]) || !writer_.byte(current[2])) {
                    return false;
                }
            }
            index_[slot] = current;
            return true;
        }
    }

    std::span<const std::uint8_t> raw_;
    std::size_t pixel_count_;
    BoundedWriter writer_;
    std::array<Color, 64> index_{};
    Color previous_{};
};

class Reader
{
   public:
    Reader(std::span<const std::uint8_t> encoded, std::size_t raw_bytes)
        : encoded_(encoded), raw_bytes_(raw_bytes)
    {
    }

    auto next() -> std::optional<std::uint8_t>
    {
        if (position_ >= encoded_.size()) {
            return std::nullopt;
        }
        return encoded_[position_++];
    }

    auto next_u32() -> std::optional<std::uint32_t>
    {
        if (encoded_.size() - position_ < 4U) {
            return std::nullopt;
        }
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            value |= static_cast<std::uint32_t>(encoded_[position_++])
                     << (8U * static_cast<unsigned>(i));
        }
        return value;
    }

    auto at_end() const noexcept -> bool
    {
        return position_ == encoded_.size();
    }

    auto remaining_output() const noexcept -> std::size_t
    {
        return raw_bytes_ - output_.size();
    }

    auto append_run(std::size_t pixels, std::size_t channels, std::uint8_t const* color) -> bool
    {
        if (pixels == 0U || channels == 0U) {
            return false;
        }
        if (pixels > remaining_output() / channels) {
            return false;
        }
        const std::size_t count = pixels * channels;
        output_.insert(output_.end(), count, 0U);
        for (std::size_t i = 0; i < pixels; ++i) {
            for (std::size_t c = 0; c < channels; ++c) {
                output_[(output_.size() - count) + i * channels + c] = color[c];
            }
        }
        return true;
    }

    auto append_color(std::size_t channels, std::uint8_t const* color) -> bool
    {
        if (channels > remaining_output()) {
            return false;
        }
        output_.insert(output_.end(), color, color + channels);
        return true;
    }

    auto take() -> std::vector<std::uint8_t>
    {
        return std::move(output_);
    }

   private:
    std::span<const std::uint8_t> encoded_;
    std::size_t raw_bytes_;
    std::size_t position_ = 0;
    std::vector<std::uint8_t> output_;
};

auto decode_rgb(std::span<const std::uint8_t> encoded, std::size_t raw_bytes)
    -> std::vector<std::uint8_t>
{
    if (raw_bytes == 0U || raw_bytes % 3U != 0U) {
        throw FrameCodecError("FRSQ RGB raw size is invalid");
    }
    Reader reader(encoded, raw_bytes);
    std::array<std::array<std::uint8_t, 3>, 64> index{};
    for (auto& entry : index) {
        entry.fill(0U);
    }
    std::array<std::uint8_t, 3> previous{0U, 0U, 0U};
    auto append_single = [&](std::array<std::uint8_t, 3> const& color) {
        if (!reader.append_color(3U, color.data())) {
            throw FrameCodecError("FRSQ decoded frame exceeds expected size");
        }
    };
    while (reader.remaining_output() > 0U) {
        const auto op_opt = reader.next();
        if (!op_opt.has_value()) {
            throw FrameCodecError("FRSQ compressed stream is truncated");
        }
        const std::uint8_t op = *op_opt;
        if (op == kOpRgb) {
            const auto r = reader.next();
            const auto g = reader.next();
            const auto b = reader.next();
            if (!r.has_value() || !g.has_value() || !b.has_value()) {
                throw FrameCodecError("FRSQ RGB opcode is truncated");
            }
            const std::array<std::uint8_t, 3> color{*r, *g, *b};
            append_single(color);
            previous = color;
            index[hash_rgb(previous)] = previous;
            continue;
        }
        if (op == kOpRunLong) {
            const auto length = reader.next_u32();
            if (!length.has_value() || *length == 0U) {
                throw FrameCodecError("FRSQ long run length is invalid");
            }
            if (static_cast<std::size_t>(*length) > reader.remaining_output() / 3U) {
                throw FrameCodecError("FRSQ long run overflows expected output");
            }
            if (!reader.append_run(static_cast<std::size_t>(*length), 3U, previous.data())) {
                throw FrameCodecError("FRSQ long run failed");
            }
            continue;
        }
        const std::uint8_t tag = op & 0xC0U;
        if (tag == kTagIndex) {
            const auto color = index[op & 0x3FU];
            append_single(color);
            previous = color;
            continue;
        }
        if (tag == kTagDiff) {
            const int dr = static_cast<int>((op >> 4U) & 0x3U) - 2;
            const int dg = static_cast<int>((op >> 2U) & 0x3U) - 2;
            const int db = static_cast<int>(op & 0x3U) - 2;
            previous[0] = add_u8_wrap(previous[0], dr);
            previous[1] = add_u8_wrap(previous[1], dg);
            previous[2] = add_u8_wrap(previous[2], db);
            append_single(previous);
            index[hash_rgb(previous)] = previous;
            continue;
        }
        if (tag == kTagLuma) {
            const auto second = reader.next();
            if (!second.has_value()) {
                throw FrameCodecError("FRSQ LUMA opcode is truncated");
            }
            const int dg = static_cast<int>(op & 0x3FU) - 32;
            const int dr_dg = static_cast<int>((*second >> 4U) & 0x0FU) - 8;
            const int db_dg = static_cast<int>(*second & 0x0FU) - 8;
            previous[1] = add_u8_wrap(previous[1], dg);
            previous[0] = add_u8_wrap(previous[0], dg + dr_dg);
            previous[2] = add_u8_wrap(previous[2], dg + db_dg);
            append_single(previous);
            index[hash_rgb(previous)] = previous;
            continue;
        }
        // tag == kTagRun: 0xC0..0xFD; 0xFE/0xFF handled above.
        const std::size_t run_length = static_cast<std::size_t>((op & 0x3FU) + 1U);
        if (run_length > 62U || run_length > reader.remaining_output() / 3U) {
            throw FrameCodecError("FRSQ run exceeds expected output");
        }
        if (!reader.append_run(run_length, 3U, previous.data())) {
            throw FrameCodecError("FRSQ run failed");
        }
    }
    if (!reader.at_end()) {
        throw FrameCodecError("FRSQ compressed stream has trailing bytes");
    }
    return reader.take();
}

auto decode_gray(std::span<const std::uint8_t> encoded, std::size_t raw_bytes)
    -> std::vector<std::uint8_t>
{
    if (raw_bytes == 0U) {
        throw FrameCodecError("FRSQ GRAY raw size is invalid");
    }
    Reader reader(encoded, raw_bytes);
    std::array<std::uint8_t, 64> index{};
    index.fill(0U);
    std::uint8_t previous = 0U;
    auto append_single = [&](std::uint8_t value) {
        if (!reader.append_color(1U, &value)) {
            throw FrameCodecError("FRSQ decoded frame exceeds expected size");
        }
    };
    while (reader.remaining_output() > 0U) {
        const auto op_opt = reader.next();
        if (!op_opt.has_value()) {
            throw FrameCodecError("FRSQ compressed stream is truncated");
        }
        const std::uint8_t op = *op_opt;
        if (op == kOpRgb) {
            const auto value = reader.next();
            if (!value.has_value()) {
                throw FrameCodecError("FRSQ GRAY raw opcode is truncated");
            }
            previous = *value;
            append_single(previous);
            index[hash_gray(previous)] = previous;
            continue;
        }
        if (op == kOpRunLong) {
            const auto length = reader.next_u32();
            if (!length.has_value() || *length == 0U) {
                throw FrameCodecError("FRSQ long run length is invalid");
            }
            if (static_cast<std::size_t>(*length) > reader.remaining_output()) {
                throw FrameCodecError("FRSQ long run overflows expected output");
            }
            if (!reader.append_run(static_cast<std::size_t>(*length), 1U, &previous)) {
                throw FrameCodecError("FRSQ long run failed");
            }
            continue;
        }
        const std::uint8_t tag = op & 0xC0U;
        if (tag == kTagIndex) {
            previous = index[op & 0x3FU];
            append_single(previous);
            continue;
        }
        if (tag == kTagDiff) {
            int delta = static_cast<int>(op & 0x3FU);
            if (delta >= 32) {
                delta -= 64;
            }
            previous = add_u8_wrap(previous, delta);
            append_single(previous);
            index[hash_gray(previous)] = previous;
            continue;
        }
        if (tag == kTagLuma) {
            throw FrameCodecError("FRSQ GRAY reserved opcode encountered");
        }
        const std::size_t run_length = static_cast<std::size_t>((op & 0x3FU) + 1U);
        if (run_length > 62U || run_length > reader.remaining_output()) {
            throw FrameCodecError("FRSQ run exceeds expected output");
        }
        if (!reader.append_run(run_length, 1U, &previous)) {
            throw FrameCodecError("FRSQ run failed");
        }
    }
    if (!reader.at_end()) {
        throw FrameCodecError("FRSQ compressed stream has trailing bytes");
    }
    return reader.take();
}

}  // namespace

auto frsq_compress(std::span<const std::uint8_t> raw, int width, int height, PixelFormat format)
    -> std::optional<std::vector<std::uint8_t>>
{
    const std::size_t expected = checked_raw_size(width, height, format);
    if (raw.size() != expected) {
        throw std::invalid_argument("FRSQ raw buffer size does not match dimensions/format");
    }
    const std::size_t pixel_count =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (format == PixelFormat::kGray8) {
        Encoder<1U> encoder(raw, pixel_count);
        return encoder.run();
    }
    Encoder<3U> encoder(raw, pixel_count);
    return encoder.run();
}

auto frsq_decompress(std::span<const std::uint8_t> encoded, std::size_t raw_bytes, int width,
                     int height, PixelFormat format) -> std::vector<std::uint8_t>
{
    const std::size_t expected = checked_raw_size(width, height, format);
    if (expected != raw_bytes) {
        throw std::invalid_argument("FRSQ raw_bytes does not match dimensions/format");
    }
    if (format == PixelFormat::kGray8) {
        return decode_gray(encoded, raw_bytes);
    }
    return decode_rgb(encoded, raw_bytes);
}

}  // namespace fogrescue::core
