#include "fogrescue/core/frame_codec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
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

    auto u16(std::uint16_t value) -> bool
    {
        return byte(static_cast<std::uint8_t>(value & 0xFFU)) &&
               byte(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    }

    auto append(std::span<const std::uint8_t> bytes) -> bool
    {
        if (bytes.size() > limit_ - out_.size()) {
            return false;
        }
        out_.insert(out_.end(), bytes.begin(), bytes.end());
        return true;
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
        const std::size_t run_length = static_cast<std::size_t>(op & 0x3FU) + 1U;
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
        const std::size_t run_length = static_cast<std::size_t>(op & 0x3FU) + 1U;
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

constexpr int kInterBlockSize = 16;
constexpr int kInterSearchRadius = 8;
constexpr std::uint8_t kInterCommandSkipBase = 0x80U;
constexpr std::uint8_t kInterCommandInterZero = 0x80U;
constexpr std::uint8_t kInterCommandInterMv = 0x81U;
constexpr std::uint8_t kInterCommandInterMvCopy = 0x82U;
constexpr std::uint8_t kInterCommandIntraRaw = 0x83U;

class EncodedReader
{
   public:
    explicit EncodedReader(std::span<const std::uint8_t> encoded) : encoded_(encoded) {}

    auto next() -> std::optional<std::uint8_t>
    {
        if (position_ >= encoded_.size()) {
            return std::nullopt;
        }
        return encoded_[position_++];
    }

    auto next_u16() -> std::optional<std::uint16_t>
    {
        if (encoded_.size() - position_ < 2U) {
            return std::nullopt;
        }
        const std::uint16_t value =
            static_cast<std::uint16_t>(encoded_[position_]) |
            static_cast<std::uint16_t>(static_cast<std::uint16_t>(encoded_[position_ + 1U]) << 8U);
        position_ += 2U;
        return value;
    }

    auto at_end() const noexcept -> bool
    {
        return position_ == encoded_.size();
    }

   private:
    std::span<const std::uint8_t> encoded_;
    std::size_t position_ = 0U;
};

auto abs_int(int value) noexcept -> int
{
    return value < 0 ? -value : value;
}

auto sad_is_better(std::uint32_t sad, int dx, int dy, std::uint32_t best_sad, int best_dx,
                   int best_dy) noexcept -> bool
{
    if (sad != best_sad) {
        return sad < best_sad;
    }
    const int pen = abs_int(dx) + abs_int(dy);
    const int best_pen = abs_int(best_dx) + abs_int(best_dy);
    if (pen != best_pen) {
        return pen < best_pen;
    }
    if (dx != best_dx) {
        return dx < best_dx;
    }
    if (dy != best_dy) {
        return dy < best_dy;
    }
    return false;
}

template <std::size_t Channels>
class InterEncoder
{
   public:
    using Color = std::array<std::uint8_t, Channels>;

    InterEncoder(std::span<const std::uint8_t> raw, std::span<const std::uint8_t> reference,
                 int width, int height)
        : raw_(raw), reference_(reference), width_(width), height_(height), writer_(raw.size() - 1U)
    {
        for (auto& entry : index_) {
            entry.fill(0U);
        }
    }

    auto run() -> std::optional<std::vector<std::uint8_t>>
    {
        const int block_cols = (width_ + kInterBlockSize - 1) / kInterBlockSize;
        const int block_rows = (height_ + kInterBlockSize - 1) / kInterBlockSize;
        std::size_t skip_run = 0U;
        for (int by = 0; by < block_rows; ++by) {
            const int y = by * kInterBlockSize;
            const int bh = std::min(kInterBlockSize, height_ - y);
            for (int bx = 0; bx < block_cols; ++bx) {
                const int x = bx * kInterBlockSize;
                const int bw = std::min(kInterBlockSize, width_ - x);
                if (block_equal(x, y, bw, bh, x, y)) {
                    ++skip_run;
                    continue;
                }
                if (!flush_skip(skip_run)) {
                    return std::nullopt;
                }
                int mv_dx = 0;
                int mv_dy = 0;
                search_motion(x, y, bw, bh, mv_dx, mv_dy);
                if (!encode_block(x, y, bw, bh, mv_dx, mv_dy)) {
                    return std::nullopt;
                }
            }
        }
        if (!flush_skip(skip_run)) {
            return std::nullopt;
        }
        return writer_.take();
    }

   private:
    auto pixel_ptr(std::span<const std::uint8_t> bytes, int x, int y) const noexcept
        -> const std::uint8_t*
    {
        return bytes.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                               static_cast<std::size_t>(x)) *
                                  Channels;
    }

    auto block_equal(int x, int y, int bw, int bh, int source_x, int source_y) const noexcept
        -> bool
    {
        const std::size_t row_bytes = static_cast<std::size_t>(bw) * Channels;
        for (int py = 0; py < bh; ++py) {
            if (std::memcmp(pixel_ptr(raw_, x, y + py),
                            pixel_ptr(reference_, source_x, source_y + py), row_bytes) != 0) {
                return false;
            }
        }
        return true;
    }

    auto sad_block(int x, int y, int bw, int bh, int source_x, int source_y,
                   int step) const noexcept -> std::uint32_t
    {
        std::uint32_t sad = 0U;
        for (int py = 0; py < bh; py += step) {
            for (int px = 0; px < bw; px += step) {
                const std::uint8_t* actual = pixel_ptr(raw_, x + px, y + py);
                const std::uint8_t* predicted = pixel_ptr(reference_, source_x + px, source_y + py);
                for (std::size_t c = 0; c < Channels; ++c) {
                    const int diff = static_cast<int>(actual[c]) - static_cast<int>(predicted[c]);
                    sad += static_cast<std::uint32_t>(abs_int(diff));
                }
            }
        }
        return sad;
    }

    auto motion_valid(int x, int y, int bw, int bh, int dx, int dy) const noexcept -> bool
    {
        const int sx = x + dx;
        const int sy = y + dy;
        return sx >= 0 && sy >= 0 && sx + bw <= width_ && sy + bh <= height_;
    }

    void search_motion(int x, int y, int bw, int bh, int& out_dx, int& out_dy) const noexcept
    {
        std::uint32_t best_sad = sad_block(x, y, bw, bh, x, y, 1);
        int best_dx = 0;
        int best_dy = 0;
        std::uint32_t coarse_sad = sad_block(x, y, bw, bh, x, y, 2);
        int coarse_dx = 0;
        int coarse_dy = 0;
        for (int dy = -kInterSearchRadius; dy <= kInterSearchRadius; dy += 2) {
            for (int dx = -kInterSearchRadius; dx <= kInterSearchRadius; dx += 2) {
                if (dx == 0 && dy == 0) {
                    continue;
                }
                if (!motion_valid(x, y, bw, bh, dx, dy)) {
                    continue;
                }
                const std::uint32_t sad = sad_block(x, y, bw, bh, x + dx, y + dy, 2);
                if (sad_is_better(sad, dx, dy, coarse_sad, coarse_dx, coarse_dy)) {
                    coarse_sad = sad;
                    coarse_dx = dx;
                    coarse_dy = dy;
                }
            }
        }
        for (int oy = -1; oy <= 1; ++oy) {
            for (int ox = -1; ox <= 1; ++ox) {
                const int dx = coarse_dx + ox;
                const int dy = coarse_dy + oy;
                if (dx == 0 && dy == 0) {
                    continue;
                }
                if (!motion_valid(x, y, bw, bh, dx, dy)) {
                    continue;
                }
                const std::uint32_t sad = sad_block(x, y, bw, bh, x + dx, y + dy, 1);
                if (sad_is_better(sad, dx, dy, best_sad, best_dx, best_dy)) {
                    best_sad = sad;
                    best_dx = dx;
                    best_dy = dy;
                }
            }
        }
        out_dx = best_dx;
        out_dy = best_dy;
    }

    auto flush_skip(std::size_t& skip_run) -> bool
    {
        while (skip_run > 0U) {
            const std::size_t chunk = std::min<std::size_t>(skip_run, 128U);
            if (!writer_.byte(static_cast<std::uint8_t>(chunk - 1U))) {
                return false;
            }
            skip_run -= chunk;
        }
        return true;
    }

    auto equal_pixel(const std::uint8_t* actual, const std::uint8_t* predicted) const noexcept
        -> bool
    {
        for (std::size_t c = 0; c < Channels; ++c) {
            if (actual[c] != predicted[c]) {
                return false;
            }
        }
        return true;
    }

    auto hash_color(Color const& color) const noexcept -> std::size_t
    {
        if constexpr (Channels == 1U) {
            return hash_gray(color[0]);
        } else {
            return hash_rgb(color);
        }
    }

    auto encode_residual(BoundedWriter& out, int x, int y, int bw, int bh, int source_x,
                         int source_y) -> bool
    {
        const std::size_t block_pixels =
            static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh);
        std::size_t produced = 0U;
        while (produced < block_pixels) {
            const int px = static_cast<int>(produced % static_cast<std::size_t>(bw));
            const int py = static_cast<int>(produced / static_cast<std::size_t>(bw));
            const std::uint8_t* actual = pixel_ptr(raw_, x + px, y + py);
            const std::uint8_t* predicted = pixel_ptr(reference_, source_x + px, source_y + py);
            if (equal_pixel(actual, predicted)) {
                std::size_t run = 1U;
                while (produced + run < block_pixels) {
                    const int rpx =
                        static_cast<int>((produced + run) % static_cast<std::size_t>(bw));
                    const int rpy =
                        static_cast<int>((produced + run) / static_cast<std::size_t>(bw));
                    if (!equal_pixel(pixel_ptr(raw_, x + rpx, y + rpy),
                                     pixel_ptr(reference_, source_x + rpx, source_y + rpy))) {
                        break;
                    }
                    ++run;
                }
                if (run <= 62U) {
                    if (!out.byte(static_cast<std::uint8_t>(run - 1U))) {
                        return false;
                    }
                } else if (run <= 124U) {
                    if (!out.byte(61U) || !out.byte(static_cast<std::uint8_t>(run - 63U))) {
                        return false;
                    }
                } else {
                    if (!out.byte(0x3EU) || !out.u16(static_cast<std::uint16_t>(run))) {
                        return false;
                    }
                }
                produced += run;
                continue;
            }
            Color color{};
            Color base{};
            for (std::size_t c = 0; c < Channels; ++c) {
                color[c] = actual[c];
                base[c] = predicted[c];
            }
            const std::size_t slot = hash_color(color);
            if (index_[slot] == color) {
                if (!out.byte(static_cast<std::uint8_t>(0x80U | slot))) {
                    return false;
                }
            } else if constexpr (Channels == 1U) {
                const int delta = shortest_signed_delta(color[0], base[0]);
                if (delta >= -32 && delta <= 31) {
                    if (!out.byte(static_cast<std::uint8_t>(
                            0x40U | (static_cast<std::uint8_t>(delta) & 0x3FU)))) {
                        return false;
                    }
                } else {
                    if (!out.bytes(0xFEU, color[0])) {
                        return false;
                    }
                }
                index_[slot] = color;
            } else {
                const int dr = shortest_signed_delta(color[0], base[0]);
                const int dg = shortest_signed_delta(color[1], base[1]);
                const int db = shortest_signed_delta(color[2], base[2]);
                if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) {
                    const auto op =
                        static_cast<std::uint8_t>(0x40U | static_cast<std::uint8_t>((dr + 2) << 4) |
                                                  static_cast<std::uint8_t>((dg + 2) << 2) |
                                                  static_cast<std::uint8_t>(db + 2));
                    if (!out.byte(op)) {
                        return false;
                    }
                } else if (dg >= -32 && dg <= 29 && (dr - dg) >= -8 && (dr - dg) <= 7 &&
                           (db - dg) >= -8 && (db - dg) <= 7) {
                    const auto first = static_cast<std::uint8_t>(0xC0U | (dg + 32));
                    const auto second =
                        static_cast<std::uint8_t>(((dr - dg + 8) << 4) | (db - dg + 8));
                    if (!out.bytes(first, second)) {
                        return false;
                    }
                } else {
                    if (!out.bytes(0xFEU, color[0], color[1]) || !out.byte(color[2])) {
                        return false;
                    }
                }
                index_[slot] = color;
            }
            ++produced;
        }
        return true;
    }

    auto encode_block(int x, int y, int bw, int bh, int dx, int dy) -> bool
    {
        const bool has_mv = dx != 0 || dy != 0;
        if (has_mv && block_equal(x, y, bw, bh, x + dx, y + dy)) {
            if (!writer_.bytes(kInterCommandInterMvCopy, static_cast<std::uint8_t>(dx),
                               static_cast<std::uint8_t>(dy))) {
                return false;
            }
            return true;
        }
        const std::size_t raw_block_bytes =
            static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh) * Channels;
        const std::array<Color, 64> saved_index = index_;
        BoundedWriter block_writer(raw_block_bytes);
        bool residual_ok = true;
        int source_x = x + dx;
        int source_y = y + dy;
        if (!has_mv) {
            source_x = x;
            source_y = y;
        }
        // Search uses signed offsets in [-8, 8]; decoder re-validates the source block.
        residual_ok = encode_residual(block_writer, x, y, bw, bh, source_x, source_y);
        std::vector<std::uint8_t> residual;
        if (residual_ok) {
            residual = block_writer.take();
        }
        const std::size_t residual_cost = 1U + (has_mv ? 2U : 0U) + residual.size();
        const std::size_t intra_cost = 1U + raw_block_bytes;
        if (residual_ok && residual_cost <= intra_cost) {
            if (has_mv) {
                if (!writer_.bytes(kInterCommandInterMv, static_cast<std::uint8_t>(dx),
                                   static_cast<std::uint8_t>(dy))) {
                    return false;
                }
            } else {
                if (!writer_.byte(kInterCommandInterZero)) {
                    return false;
                }
            }
            return writer_.append(residual);
        }
        index_ = saved_index;
        if (!writer_.byte(kInterCommandIntraRaw)) {
            return false;
        }
        for (int py = 0; py < bh; ++py) {
            for (int px = 0; px < bw; ++px) {
                const std::uint8_t* source = pixel_ptr(raw_, x + px, y + py);
                for (std::size_t c = 0; c < Channels; ++c) {
                    if (!writer_.byte(source[c])) {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    std::span<const std::uint8_t> raw_;
    std::span<const std::uint8_t> reference_;
    int width_ = 0;
    int height_ = 0;
    BoundedWriter writer_;
    std::array<Color, 64> index_{};
};

template <std::size_t Channels>
class InterDecoder
{
   public:
    using Color = std::array<std::uint8_t, Channels>;

    InterDecoder(std::span<const std::uint8_t> encoded, std::span<const std::uint8_t> reference,
                 std::size_t raw_bytes, int width, int height)
        : reader_(encoded),
          reference_(reference),
          output_(raw_bytes, 0U),
          width_(width),
          height_(height)
    {
        for (auto& entry : index_) {
            entry.fill(0U);
        }
    }

    auto decode() -> std::vector<std::uint8_t>
    {
        const std::size_t block_cols =
            static_cast<std::size_t>((width_ + kInterBlockSize - 1) / kInterBlockSize);
        const std::size_t block_rows =
            static_cast<std::size_t>((height_ + kInterBlockSize - 1) / kInterBlockSize);
        const std::size_t total_blocks = block_cols * block_rows;
        std::size_t done = 0U;
        while (done < total_blocks) {
            const auto command_opt = reader_.next();
            if (!command_opt.has_value()) {
                throw FrameCodecError("FRSQ inter stream is truncated in block commands");
            }
            const std::uint8_t command = *command_opt;
            if (command < kInterCommandSkipBase) {
                const std::size_t skip = static_cast<std::size_t>(command) + 1U;
                if (skip > total_blocks - done) {
                    throw FrameCodecError("FRSQ inter skip run exceeds block grid");
                }
                for (std::size_t k = 0U; k < skip; ++k) {
                    const std::size_t index = done + k;
                    const int bx = static_cast<int>(index % block_cols) * kInterBlockSize;
                    const int by = static_cast<int>(index / block_cols) * kInterBlockSize;
                    const int bw = std::min(kInterBlockSize, width_ - bx);
                    const int bh = std::min(kInterBlockSize, height_ - by);
                    copy_block_from_reference(bx, by, bw, bh, bx, by);
                }
                done += skip;
                continue;
            }
            if (command == kInterCommandInterZero || command == kInterCommandInterMv ||
                command == kInterCommandInterMvCopy) {
                int dx = 0;
                int dy = 0;
                if (command != kInterCommandInterZero) {
                    const auto sx_opt = reader_.next();
                    const auto sy_opt = reader_.next();
                    if (!sx_opt.has_value() || !sy_opt.has_value()) {
                        throw FrameCodecError("FRSQ inter motion vector is truncated");
                    }
                    dx = static_cast<int>(*sx_opt);
                    if (dx >= 128) {
                        dx -= 256;
                    }
                    dy = static_cast<int>(*sy_opt);
                    if (dy >= 128) {
                        dy -= 256;
                    }
                }
                const int bx = static_cast<int>(done % block_cols) * kInterBlockSize;
                const int by = static_cast<int>(done / block_cols) * kInterBlockSize;
                const int bw = std::min(kInterBlockSize, width_ - bx);
                const int bh = std::min(kInterBlockSize, height_ - by);
                const int source_x = bx + dx;
                const int source_y = by + dy;
                if (source_x < 0 || source_y < 0 || source_x + bw > width_ ||
                    source_y + bh > height_) {
                    throw FrameCodecError("FRSQ inter motion vector points outside frame");
                }
                if (command == kInterCommandInterMvCopy) {
                    copy_block_from_reference(bx, by, bw, bh, source_x, source_y);
                } else {
                    decode_residual_block(bx, by, bw, bh, source_x, source_y);
                }
                ++done;
                continue;
            }
            if (command == kInterCommandIntraRaw) {
                const int bx = static_cast<int>(done % block_cols) * kInterBlockSize;
                const int by = static_cast<int>(done / block_cols) * kInterBlockSize;
                const int bw = std::min(kInterBlockSize, width_ - bx);
                const int bh = std::min(kInterBlockSize, height_ - by);
                for (int py = 0; py < bh; ++py) {
                    for (int px = 0; px < bw; ++px) {
                        std::uint8_t* destination = pixel_ptr(bx + px, by + py);
                        for (std::size_t c = 0; c < Channels; ++c) {
                            const auto byte_opt = reader_.next();
                            if (!byte_opt.has_value()) {
                                throw FrameCodecError("FRSQ inter intra block is truncated");
                            }
                            destination[c] = *byte_opt;
                        }
                    }
                }
                ++done;
                continue;
            }
            throw FrameCodecError("FRSQ inter invalid block command");
        }
        if (!reader_.at_end()) {
            throw FrameCodecError("FRSQ inter compressed stream has trailing bytes");
        }
        return std::move(output_);
    }

   private:
    auto pixel_ptr(int x, int y) noexcept -> std::uint8_t*
    {
        return output_.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                 static_cast<std::size_t>(x)) *
                                    Channels;
    }

    auto reference_ptr(int x, int y) const noexcept -> const std::uint8_t*
    {
        return reference_.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                                    static_cast<std::size_t>(x)) *
                                       Channels;
    }

    auto hash_color(Color const& color) const noexcept -> std::size_t
    {
        if constexpr (Channels == 1U) {
            return hash_gray(color[0]);
        } else {
            return hash_rgb(color);
        }
    }

    void copy_block_from_reference(int x, int y, int bw, int bh, int source_x, int source_y)
    {
        const std::size_t row_bytes = static_cast<std::size_t>(bw) * Channels;
        for (int py = 0; py < bh; ++py) {
            std::memcpy(pixel_ptr(x, y + py), reference_ptr(source_x, source_y + py), row_bytes);
        }
    }

    void decode_residual_block(int x, int y, int bw, int bh, int source_x, int source_y)
    {
        const std::size_t block_pixels =
            static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh);
        std::size_t produced = 0U;
        while (produced < block_pixels) {
            const auto op_opt = reader_.next();
            if (!op_opt.has_value()) {
                throw FrameCodecError("FRSQ inter residual stream is truncated");
            }
            const std::uint8_t op = *op_opt;
            if (op <= 0x3DU) {
                const std::size_t count = static_cast<std::size_t>(op) + 1U;
                if (count > block_pixels - produced) {
                    throw FrameCodecError("FRSQ inter copy run exceeds block");
                }
                for (std::size_t t = 0U; t < count; ++t) {
                    const std::size_t index = produced + t;
                    const int px = static_cast<int>(index % static_cast<std::size_t>(bw));
                    const int py = static_cast<int>(index / static_cast<std::size_t>(bw));
                    std::memcpy(pixel_ptr(x + px, y + py),
                                reference_ptr(source_x + px, source_y + py), Channels);
                }
                produced += count;
                continue;
            }
            if (op == 0x3EU) {
                const auto length_opt = reader_.next_u16();
                if (!length_opt.has_value()) {
                    throw FrameCodecError("FRSQ inter long copy run is truncated");
                }
                const std::size_t count = *length_opt;
                if (count == 0U || count > block_pixels - produced) {
                    throw FrameCodecError("FRSQ inter long copy run exceeds block");
                }
                for (std::size_t t = 0U; t < count; ++t) {
                    const std::size_t index = produced + t;
                    const int px = static_cast<int>(index % static_cast<std::size_t>(bw));
                    const int py = static_cast<int>(index / static_cast<std::size_t>(bw));
                    std::memcpy(pixel_ptr(x + px, y + py),
                                reference_ptr(source_x + px, source_y + py), Channels);
                }
                produced += count;
                continue;
            }
            if (op == 0x3FU) {
                throw FrameCodecError("FRSQ inter reserved copy opcode encountered");
            }
            const int px = static_cast<int>(produced % static_cast<std::size_t>(bw));
            const int py = static_cast<int>(produced / static_cast<std::size_t>(bw));
            const std::uint8_t* predicted = reference_ptr(source_x + px, source_y + py);
            if (op <= 0x7FU) {
                Color actual{};
                if constexpr (Channels == 1U) {
                    int delta = static_cast<int>(op & 0x3FU);
                    if (delta >= 32) {
                        delta -= 64;
                    }
                    actual[0] = add_u8_wrap(predicted[0], delta);
                } else {
                    const int dr = static_cast<int>((op >> 4U) & 0x03U) - 2;
                    const int dg = static_cast<int>((op >> 2U) & 0x03U) - 2;
                    const int db = static_cast<int>(op & 0x03U) - 2;
                    actual[0] = add_u8_wrap(predicted[0], dr);
                    actual[1] = add_u8_wrap(predicted[1], dg);
                    actual[2] = add_u8_wrap(predicted[2], db);
                }
                std::uint8_t* destination = pixel_ptr(x + px, y + py);
                for (std::size_t c = 0; c < Channels; ++c) {
                    destination[c] = actual[c];
                }
                index_[hash_color(actual)] = actual;
                ++produced;
                continue;
            }
            if (op <= 0xBFU) {
                const Color color = index_[op & 0x3FU];
                std::uint8_t* destination = pixel_ptr(x + px, y + py);
                for (std::size_t c = 0; c < Channels; ++c) {
                    destination[c] = color[c];
                }
                ++produced;
                continue;
            }
            if (op <= 0xFDU) {
                if constexpr (Channels == 1U) {
                    throw FrameCodecError("FRSQ inter GRAY reserved opcode encountered");
                } else {
                    const auto second_opt = reader_.next();
                    if (!second_opt.has_value()) {
                        throw FrameCodecError("FRSQ inter LUMA opcode is truncated");
                    }
                    const int dg = static_cast<int>(op & 0x3FU) - 32;
                    const int dr_dg = static_cast<int>((*second_opt >> 4U) & 0x0FU) - 8;
                    const int db_dg = static_cast<int>(*second_opt & 0x0FU) - 8;
                    Color actual{};
                    actual[0] = add_u8_wrap(predicted[0], dg + dr_dg);
                    actual[1] = add_u8_wrap(predicted[1], dg);
                    actual[2] = add_u8_wrap(predicted[2], dg + db_dg);
                    std::uint8_t* destination = pixel_ptr(x + px, y + py);
                    for (std::size_t c = 0; c < Channels; ++c) {
                        destination[c] = actual[c];
                    }
                    index_[hash_color(actual)] = actual;
                    ++produced;
                    continue;
                }
            }
            if (op == 0xFEU) {
                Color color{};
                for (std::size_t c = 0; c < Channels; ++c) {
                    const auto byte_opt = reader_.next();
                    if (!byte_opt.has_value()) {
                        throw FrameCodecError("FRSQ inter raw pixel opcode is truncated");
                    }
                    color[c] = *byte_opt;
                }
                std::uint8_t* destination = pixel_ptr(x + px, y + py);
                for (std::size_t c = 0; c < Channels; ++c) {
                    destination[c] = color[c];
                }
                index_[hash_color(color)] = color;
                ++produced;
                continue;
            }
            throw FrameCodecError("FRSQ inter reserved pixel opcode encountered");
        }
    }

    EncodedReader reader_;
    std::span<const std::uint8_t> reference_;
    std::vector<std::uint8_t> output_;
    int width_ = 0;
    int height_ = 0;
    std::array<Color, 64> index_{};
};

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

auto frsq_compress_inter(std::span<const std::uint8_t> raw, std::span<const std::uint8_t> reference,
                         int width, int height, PixelFormat format)
    -> std::optional<std::vector<std::uint8_t>>
{
    const std::size_t expected = checked_raw_size(width, height, format);
    if (raw.size() != expected) {
        throw std::invalid_argument("FRSQ inter raw buffer size does not match dimensions/format");
    }
    if (reference.size() != expected) {
        throw std::invalid_argument(
            "FRSQ inter reference buffer size does not match dimensions/format");
    }
    if (format == PixelFormat::kGray8) {
        InterEncoder<1U> encoder(raw, reference, width, height);
        return encoder.run();
    }
    InterEncoder<3U> encoder(raw, reference, width, height);
    return encoder.run();
}

auto frsq_decompress_inter(std::span<const std::uint8_t> encoded,
                           std::span<const std::uint8_t> reference, std::size_t raw_bytes,
                           int width, int height, PixelFormat format) -> std::vector<std::uint8_t>
{
    const std::size_t expected = checked_raw_size(width, height, format);
    if (expected != raw_bytes) {
        throw std::invalid_argument("FRSQ inter raw_bytes does not match dimensions/format");
    }
    if (reference.size() != expected) {
        throw std::invalid_argument(
            "FRSQ inter reference buffer size does not match dimensions/format");
    }
    if (format == PixelFormat::kGray8) {
        InterDecoder<1U> decoder(encoded, reference, raw_bytes, width, height);
        return decoder.decode();
    }
    InterDecoder<3U> decoder(encoded, reference, raw_bytes, width, height);
    return decoder.decode();
}

}  // namespace fogrescue::core
