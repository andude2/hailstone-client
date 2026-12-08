#pragma once

// Animated GIF (stb_image) and animated/static WebP (libwebp) decoding for the pre-game and loading screens'
// pictures (ui/screen_pictures.h, ui/ui_textures.h). Decoded to RGBA8 with the top row first.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hailstone::assets {

struct AnimatedFrame {
    std::vector<std::byte> rgba;
    std::uint32_t delay_ms = 100;
};

struct AnimatedImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t loop_count = 0; // 0: loop indefinitely
    std::vector<AnimatedFrame> frames;

    std::uint64_t total_duration_ms() const;
    std::size_t frame_at(std::uint64_t elapsed_ms) const;
};

bool is_gif(std::span<const std::byte> data);
bool is_webp(std::span<const std::byte> data);
bool is_animated_format(std::span<const std::byte> data);

std::optional<AnimatedImage> decode_gif(std::span<const std::byte> data, std::string* error = nullptr);
std::optional<AnimatedImage> decode_webp(std::span<const std::byte> data, std::string* error = nullptr);
std::optional<AnimatedImage> decode_animated_image(std::span<const std::byte> data, std::string* error = nullptr);

} // namespace hailstone::assets
