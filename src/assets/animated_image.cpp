#include "assets/animated_image.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <limits>
#include <memory>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_GIF
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include <stb_image.h>

#include <webp/demux.h>

#include "core/byte_io.h"

namespace hailstone::assets {

namespace {

constexpr int kMaxSide = 16384;
constexpr std::uint64_t kMaxPixels = 8192ULL * 8192ULL;
constexpr std::uint32_t kMaxAnimFrames = 600;
constexpr std::uint64_t kMaxTotalBytes = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint32_t kDefaultDelayMs = 100;
constexpr std::uint32_t kMaxDelayMs = 60000;

bool valid_canvas(std::uint32_t w, std::uint32_t h, std::uint32_t frames, const char* tag, std::string* error) {
    if (w == 0 || h == 0 || w > static_cast<std::uint32_t>(kMaxSide) ||
        h > static_cast<std::uint32_t>(kMaxSide)) {
        if (error) *error = std::string(tag) + ": image too large";
        return false;
    }
    const std::uint64_t pixels = static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h);
    if (pixels > kMaxPixels) {
        if (error) *error = std::string(tag) + ": image too large";
        return false;
    }
    if (frames == 0 || frames > kMaxAnimFrames) {
        if (error) *error = std::string(tag) + (frames == 0 ? ": no frames" : ": too many frames");
        return false;
    }
    const std::uint64_t frame_bytes = pixels * 4ULL;
    if (frame_bytes > kMaxTotalBytes / frames) {
        if (error) *error = std::string(tag) + ": animation too large";
        return false;
    }
    return true;
}

std::uint32_t normalize_delay(int raw_ms) {
    if (raw_ms < 20) return kDefaultDelayMs;
    return static_cast<std::uint32_t>(std::min<int>(raw_ms, static_cast<int>(kMaxDelayMs)));
}

void skip_gif_subblocks(ByteReader& r) {
    while (r.remaining() > 0) {
        const std::uint8_t n = r.le<std::uint8_t>();
        if (n == 0) break;
        r.skip(n);
    }
}

struct GifScan {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t frame_count = 0;
    std::uint32_t loop_count = 0;
};

bool prescan_gif(std::span<const std::byte> data, GifScan& out, std::string* error) {
    if (data.size() < 13) {
        if (error) *error = "GIF: truncated header";
        return false;
    }
    try {
        ByteReader r(data);
        r.skip(6); // GIF87a / GIF89a
        out.width = r.le<std::uint16_t>();
        out.height = r.le<std::uint16_t>();
        const std::uint8_t packed = r.le<std::uint8_t>();
        r.skip(2); // background color index, pixel aspect ratio
        if (packed & 0x80u) {
            const std::size_t gct_entries = std::size_t{1} << ((packed & 0x07u) + 1u);
            r.skip(gct_entries * 3u);
        }
        while (r.remaining() > 0) {
            const std::uint8_t intro = r.le<std::uint8_t>();
            if (intro == 0x3Bu) break; // trailer
            if (intro == 0x2Cu) {
                // Image descriptor: left, top, w, h (8 bytes) + packed (1 byte)
                r.skip(8);
                const std::uint8_t ipacked = r.le<std::uint8_t>();
                if (ipacked & 0x80u) {
                    const std::size_t lct_entries = std::size_t{1} << ((ipacked & 0x07u) + 1u);
                    r.skip(lct_entries * 3u);
                }
                r.skip(1); // LZW minimum code size
                skip_gif_subblocks(r);
                ++out.frame_count;
                if (out.frame_count > kMaxAnimFrames) {
                    if (error) *error = "GIF: too many frames";
                    return false;
                }
            } else if (intro == 0x21u) {
                const std::uint8_t label = r.le<std::uint8_t>();
                if (label == 0xFFu && r.remaining() > 0) {
                    const std::uint8_t app_len = r.le<std::uint8_t>();
                    if (app_len == 0) continue;
                    const auto app_id = r.bytes(app_len);
                    const bool is_netscape =
                        app_len == 11 &&
                        (std::memcmp(app_id.data(), "NETSCAPE2.0", 11) == 0 ||
                         std::memcmp(app_id.data(), "ANIMEXTS1.0", 11) == 0);
                    if (is_netscape && r.remaining() > 0) {
                        const std::uint8_t sub_len = r.le<std::uint8_t>();
                        if (sub_len > 0) {
                            const auto sub = r.bytes(sub_len);
                            if (sub_len >= 3 && sub[0] == std::byte{1}) {
                                out.loop_count = static_cast<std::uint32_t>(
                                    std::to_integer<std::uint16_t>(sub[1]) |
                                    (std::to_integer<std::uint16_t>(sub[2]) << 8));
                            }
                            skip_gif_subblocks(r);
                        }
                    } else {
                        skip_gif_subblocks(r);
                    }
                } else {
                    skip_gif_subblocks(r);
                }
            } else {
                break;
            }
        }
    } catch (const std::out_of_range&) {
        // Truncated trailing bytes after at least one valid frame are left to stb_image; zero frames stops here.
    }
    return valid_canvas(out.width, out.height, out.frame_count, "GIF", error);
}

struct WebPAnimDecoderDeleter {
    void operator()(WebPAnimDecoder* d) const noexcept { WebPAnimDecoderDelete(d); }
};
using WebPAnimDecoderPtr = std::unique_ptr<WebPAnimDecoder, WebPAnimDecoderDeleter>;

} // namespace

std::uint64_t AnimatedImage::total_duration_ms() const {
    std::uint64_t total = 0;
    for (const AnimatedFrame& f : frames) total += std::max<std::uint32_t>(f.delay_ms, 1u);
    return total;
}

std::size_t AnimatedImage::frame_at(std::uint64_t elapsed_ms) const {
    if (frames.size() <= 1) return 0;
    const std::uint64_t total = total_duration_ms();
    if (total == 0) return 0;
    std::uint64_t t = elapsed_ms;
    if (loop_count == 0) {
        t %= total;
    } else {
        const std::uint64_t limit =
            total <= std::numeric_limits<std::uint64_t>::max() / loop_count ? total * loop_count
                                                                             : std::numeric_limits<std::uint64_t>::max();
        if (t >= limit) return frames.size() - 1;
        t %= total;
    }
    std::uint64_t acc = 0;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        acc += std::max<std::uint32_t>(frames[i].delay_ms, 1u);
        if (t < acc) return i;
    }
    return frames.size() - 1;
}

bool is_gif(std::span<const std::byte> data) {
    if (data.size() < 6) return false;
    return std::memcmp(data.data(), "GIF87a", 6) == 0 || std::memcmp(data.data(), "GIF89a", 6) == 0;
}

bool is_webp(std::span<const std::byte> data) {
    if (data.size() < 12) return false;
    return std::memcmp(data.data(), "RIFF", 4) == 0 && std::memcmp(data.data() + 8, "WEBP", 4) == 0;
}

bool is_animated_format(std::span<const std::byte> data) { return is_gif(data) || is_webp(data); }

std::optional<AnimatedImage> decode_gif(std::span<const std::byte> data, std::string* error) {
    if (!is_gif(data) || data.size() > static_cast<std::size_t>(INT_MAX)) {
        if (error) *error = "not a GIF";
        return std::nullopt;
    }
    GifScan scan;
    if (!prescan_gif(data, scan, error)) return std::nullopt;

    int* raw_delays = nullptr;
    int w = 0, h = 0, z = 0, comp = 0;
    stbi_uc* raw_pixels = stbi_load_gif_from_memory(
        reinterpret_cast<const stbi_uc*>(data.data()), static_cast<int>(data.size()),
        &raw_delays, &w, &h, &z, &comp, 4);
    struct StbiFree {
        void operator()(void* p) const noexcept { stbi_image_free(p); }
    };
    std::unique_ptr<stbi_uc, StbiFree> pixels(raw_pixels);
    std::unique_ptr<int, StbiFree> delays(raw_delays);
    if (!pixels) {
        if (error) *error = std::string("GIF: ") + (stbi_failure_reason() ? stbi_failure_reason() : "decode failed");
        return std::nullopt;
    }
    if (w <= 0 || h <= 0 || z <= 0 ||
        !valid_canvas(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(z), "GIF",
                      error)) {
        return std::nullopt;
    }

    AnimatedImage out;
    out.width = static_cast<std::uint32_t>(w);
    out.height = static_cast<std::uint32_t>(h);
    out.loop_count = scan.loop_count;
    out.frames.resize(static_cast<std::size_t>(z));
    const std::size_t frame_bytes = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u;
    for (int i = 0; i < z; ++i) {
        AnimatedFrame& f = out.frames[static_cast<std::size_t>(i)];
        f.rgba.resize(frame_bytes);
        std::memcpy(f.rgba.data(), pixels.get() + static_cast<std::size_t>(i) * frame_bytes, frame_bytes);
        f.delay_ms = delays ? normalize_delay(delays.get()[i]) : kDefaultDelayMs;
    }
    return out;
}

std::optional<AnimatedImage> decode_webp(std::span<const std::byte> data, std::string* error) {
    if (!is_webp(data)) {
        if (error) *error = "not a WebP";
        return std::nullopt;
    }
    WebPData webp_data{reinterpret_cast<const uint8_t*>(data.data()), data.size()};
    WebPAnimDecoderOptions opts;
    if (!WebPAnimDecoderOptionsInit(&opts)) {
        if (error) *error = "WebP: init options failed";
        return std::nullopt;
    }
    opts.color_mode = MODE_RGBA;
    opts.use_threads = 0;
    WebPAnimDecoderPtr dec(WebPAnimDecoderNew(&webp_data, &opts));
    if (!dec) {
        if (error) *error = "WebP: invalid or unsupported file";
        return std::nullopt;
    }
    WebPAnimInfo info{};
    if (!WebPAnimDecoderGetInfo(dec.get(), &info)) {
        if (error) *error = "WebP: cannot read animation info";
        return std::nullopt;
    }
    if (!valid_canvas(info.canvas_width, info.canvas_height, info.frame_count, "WebP", error)) return std::nullopt;

    AnimatedImage out;
    out.width = info.canvas_width;
    out.height = info.canvas_height;
    out.loop_count = info.loop_count;
    out.frames.reserve(info.frame_count);

    const std::size_t frame_bytes =
        static_cast<std::size_t>(info.canvas_width) * static_cast<std::size_t>(info.canvas_height) * 4u;
    int prev_ts = 0;
    while (WebPAnimDecoderHasMoreFrames(dec.get())) {
        if (out.frames.size() >= kMaxAnimFrames) {
            if (error) *error = "WebP: too many frames";
            return std::nullopt;
        }
        uint8_t* buf = nullptr;
        int ts = 0;
        if (!WebPAnimDecoderGetNext(dec.get(), &buf, &ts) || !buf) {
            if (error) *error = "WebP: frame decode failed";
            return std::nullopt;
        }
        AnimatedFrame frame;
        frame.rgba.resize(frame_bytes);
        std::memcpy(frame.rgba.data(), buf, frame_bytes);
        const int delta = ts - prev_ts;
        prev_ts = ts;
        frame.delay_ms = delta > 0 ? static_cast<std::uint32_t>(std::min<int>(delta, static_cast<int>(kMaxDelayMs)))
                                   : kDefaultDelayMs;
        out.frames.push_back(std::move(frame));
    }
    if (out.frames.empty()) {
        if (error) *error = "WebP: no frames";
        return std::nullopt;
    }
    return out;
}

std::optional<AnimatedImage> decode_animated_image(std::span<const std::byte> data, std::string* error) {
    if (is_gif(data)) return decode_gif(data, error);
    if (is_webp(data)) return decode_webp(data, error);
    if (error) *error = "not an animated image";
    return std::nullopt;
}

} // namespace hailstone::assets
