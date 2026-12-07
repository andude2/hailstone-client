// assets/jpeg_read.h and ui/screen_pictures.h: the pictures behind the pre-game and loading screens.

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "assets/jpeg_read.h"
#include "assets/png_read.h"
#include "ui/screen_pictures.h"

namespace {
// A 16 x 8 JPEG of one colour, RGB (200, 40, 10), as PIL writes it at quality 95.
const std::uint8_t kJpeg[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x02,
    0x01, 0x01, 0x01, 0x02, 0x02, 0x02, 0x02, 0x02, 0x04, 0x03, 0x02, 0x02, 0x02, 0x02, 0x05, 0x04,
    0x04, 0x03, 0x04, 0x06, 0x05, 0x06, 0x06, 0x06, 0x05, 0x06, 0x06, 0x06, 0x07, 0x09, 0x08, 0x06,
    0x07, 0x09, 0x07, 0x06, 0x06, 0x08, 0x0b, 0x08, 0x09, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x06, 0x08,
    0x0b, 0x0c, 0x0b, 0x0a, 0x0c, 0x09, 0x0a, 0x0a, 0x0a, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x02, 0x02,
    0x02, 0x02, 0x02, 0x02, 0x05, 0x03, 0x03, 0x05, 0x0a, 0x07, 0x06, 0x07, 0x0a, 0x0a, 0x0a, 0x0a,
    0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
    0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
    0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0xff, 0xc0,
    0x00, 0x11, 0x08, 0x00, 0x08, 0x00, 0x10, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11,
    0x01, 0xff, 0xc4, 0x00, 0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
    0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05,
    0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
    0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23,
    0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17,
    0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
    0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a,
    0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
    0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7,
    0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5,
    0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1,
    0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00, 0x1f, 0x01, 0x00, 0x03,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
    0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x11, 0x00,
    0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00,
    0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13,
    0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15,
    0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27,
    0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88,
    0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6,
    0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4,
    0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9,
    0xfa, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xf9,
    0x3e, 0x8a, 0x28, 0xaf, 0xe5, 0x73, 0xfd, 0x48, 0x3f, 0xff, 0xd9,
};

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("hailstone_pictures_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void touch(const std::filesystem::path& p) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << "x";
}
} // namespace

TEST_CASE("JPEG pictures decode to RGBA8") {
    using namespace hailstone::assets;
    auto bytes = std::as_bytes(std::span(kJpeg));
    REQUIRE(is_jpeg(bytes));
    std::string error;
    auto image = decode_jpeg(bytes, &error);
    REQUIRE_MESSAGE(image, error);
    CHECK(image->width == 16);
    CHECK(image->height == 8);
    CHECK(image->format == PixelFormat::RGBA8);
    REQUIRE(image->mips.size() == 1);
    REQUIRE(image->mips[0].size() == 16 * 8 * 4);
    auto px = [&](int i) { return std::to_integer<int>(image->mips[0][static_cast<std::size_t>(i)]); };
    CHECK(px(0) >= 195);
    CHECK(px(0) <= 205);
    CHECK(px(1) >= 35);
    CHECK(px(1) <= 45);
    CHECK(px(2) <= 16);
    CHECK(px(3) == 255);
    const std::byte png[] = {std::byte{0x89}, std::byte{'P'}, std::byte{'N'}, std::byte{'G'}};
    CHECK_FALSE(is_jpeg(png));
    CHECK_FALSE(decode_jpeg(png, &error));
    // A JPEG cut short is refused, not read past its end.
    CHECK_FALSE(decode_jpeg(bytes.first(40), &error));

    // A frame header declaring a side past the other decoders' 16384 is refused before stb allocates it.
    std::vector<std::byte> wide(bytes.begin(), bytes.end());
    for (std::size_t i = 0; i + 8 < wide.size(); ++i)
        if (wide[i] == std::byte{0xff} && wide[i + 1] == std::byte{0xc0}) {
            wide[i + 7] = std::byte{20000 >> 8}; // width, big-endian
            wide[i + 8] = std::byte{20000 & 0xff};
            break;
        }
    error.clear();
    CHECK_FALSE(decode_jpeg(wide, &error));
    CHECK(error == "JPEG: image too large");
}

TEST_CASE("Screen pictures: a server's own folder replaces the client's") {
    using namespace hailstone::ui;
    TempDir t;
    const auto client = t.path / "ui" / kPictureFolder;
    const auto server = t.path / "servers" / "x" / "assets" / kPictureFolder;
    CHECK(screen_pictures(client, server).empty()); // neither folder is there
    touch(client / "b.JPG");
    touch(client / "a.png");
    touch(client / "notes.txt");
    touch(client / "sub" / "c.png"); // only the folder itself
    auto list = screen_pictures(client, server);
    REQUIRE(list.size() == 2);
    CHECK(list[0].filename() == "a.png");
    CHECK(list[1].filename() == "b.JPG");
    CHECK(screen_pictures(client, {}).size() == 2);
    // The server's folder, once it has any picture, is used alone.
    std::filesystem::create_directories(server);
    CHECK(screen_pictures(client, server).size() == 2); // empty: the client's
    touch(server / "readme.txt");
    CHECK(screen_pictures(client, server).size() == 2);
    touch(server / "splash.jpeg");
    list = screen_pictures(client, server);
    REQUIRE(list.size() == 1);
    CHECK(list[0].filename() == "splash.jpeg");
}

TEST_CASE("Screen pictures: the shipped ones show only when neither the server nor the player has any") {
    using namespace hailstone::ui;
    TempDir t;
    const auto shipped = t.path / "pictures";
    const auto client = t.path / "ui" / kPictureFolder;
    const auto server = t.path / "servers" / "x" / "assets" / kPictureFolder;
    touch(shipped / "hailstone.jpg");
    auto list = screen_pictures(client, server, shipped);
    REQUIRE(list.size() == 1);
    CHECK(list[0].filename() == "hailstone.jpg");
    touch(client / "mine.png");
    list = screen_pictures(client, server, shipped);
    REQUIRE(list.size() == 1);
    CHECK(list[0].filename() == "mine.png");
    touch(server / "splash.jpeg");
    list = screen_pictures(client, server, shipped);
    REQUIRE(list.size() == 1);
    CHECK(list[0].filename() == "splash.jpeg");
}

TEST_CASE("Screen pictures: the shipped picture decodes") {
    const auto file =
        std::filesystem::path(HAILSTONE_TEST_DATA_DIR).parent_path().parent_path() / "pictures" / "hailstone.jpg";
    std::ifstream in(file, std::ios::binary);
    REQUIRE(in);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> data(raw.size());
    std::memcpy(data.data(), raw.data(), raw.size());
    std::string why;
    auto img = hailstone::assets::decode_jpeg(data, &why);
    REQUIRE_MESSAGE(img, why);
    CHECK(img->width == 1024);
    CHECK(img->height == 559);
}

TEST_CASE("Splash: only a hailstone.jpg is animated, and its data files are never listed as pictures") {
    using namespace hailstone::ui;
    CHECK(splash_picture_is_animated("hailstone.jpg"));
    CHECK(splash_picture_is_animated(std::filesystem::path("pictures") / "HAILSTONE.JPG"));
    CHECK_FALSE(splash_picture_is_animated("hailstone.png"));
    CHECK_FALSE(splash_picture_is_animated("mine.jpg"));
    CHECK_FALSE(splash_picture_is_animated(""));
    CHECK_FALSE(ScreenPicture{}.splash); // drawn as it is unless the app hands it the shader's hooks

    const auto side = splash_sidecars(std::filesystem::path("pictures") / "hailstone.jpg");
    REQUIRE(side);
    CHECK(side->flow == std::filesystem::path("pictures") / "hailstone_flow.tex");
    CHECK(side->masks == std::filesystem::path("pictures") / "hailstone_masks.tex");
    CHECK_FALSE(splash_sidecars("mine.jpg"));

    TempDir t;
    const auto shipped = t.path / "pictures";
    touch(shipped / "hailstone.jpg");
    touch(shipped / "hailstone_flow.tex"); // the animation data, beside the picture it belongs to
    touch(shipped / "hailstone_masks.tex");
    const auto list = screen_pictures({}, {}, shipped);
    REQUIRE(list.size() == 1); // only the picture, never its data
    CHECK(list[0].filename() == "hailstone.jpg");
}

TEST_CASE("Splash: the phase loops and wraps") {
    using namespace hailstone::ui;
    CHECK(splash_phase(0.0) == doctest::Approx(0.0f));
    CHECK(splash_phase(kSplashLoopSeconds) == doctest::Approx(0.0f));
    CHECK(splash_phase(kSplashLoopSeconds * 0.5) == doctest::Approx(0.5f));
    CHECK(splash_phase(kSplashLoopSeconds * 2.25) == doctest::Approx(0.25f));
    CHECK(splash_phase(-kSplashLoopSeconds * 0.25) == doctest::Approx(0.75f));
    for (const double t : {-100.0, -0.5, 0.0, 3.7, 1000.0}) {
        CHECK(splash_phase(t) >= 0.0f);
        CHECK(splash_phase(t) < 1.0f);
        CHECK(splash_phase(t + kSplashLoopSeconds) == doctest::Approx(splash_phase(t)));
    }
}

TEST_CASE("Splash: the shipped animation data decodes and lines up with the picture") {
    using namespace hailstone::ui;
    const auto dir = std::filesystem::path(HAILSTONE_TEST_DATA_DIR).parent_path().parent_path() / "pictures";
    const auto side = splash_sidecars(dir / "hailstone.jpg");
    REQUIRE(side);
    auto load = [&](const std::filesystem::path& file) {
        std::ifstream in(file, std::ios::binary);
        REQUIRE_MESSAGE(in, file.string());
        std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::string why;
        auto image = hailstone::assets::decode_png(std::as_bytes(std::span(raw)), &why);
        REQUIRE_MESSAGE(image, why);
        return image;
    };
    const auto flow = load(side->flow);
    const auto masks = load(side->masks);
    for (const auto& image : {flow, masks}) {
        REQUIRE(image);
        CHECK(image->width == 1024); // the picture's own size: the shader samples both at the same uv
        CHECK(image->height == 559);
        REQUIRE(image->mips.size() == 1);
        REQUIRE(image->mips[0].size() == 1024u * 559u * 4u);
    }
    auto channel = [](const hailstone::assets::Image& image, double u, double v, int c) {
        const auto x = static_cast<std::size_t>(u * static_cast<double>(image.width));
        const auto y = static_cast<std::size_t>(v * static_cast<double>(image.height));
        return std::to_integer<int>(image.mips[0][(y * image.width + x) * 4 + static_cast<std::size_t>(c)]);
    };
    // Static landmarks never move: exact neutral flow (128, 128) and no water at the logo, right snow peak,
    // large moon, or upper-center mountainside above the castle.
    CHECK(channel(*flow, 0.51, 0.08, 0) == 128);
    CHECK(channel(*flow, 0.51, 0.08, 1) == 128);
    CHECK(channel(*flow, 0.51, 0.08, 2) == 0);
    CHECK(channel(*flow, 0.75, 0.08, 0) == 128);
    CHECK(channel(*flow, 0.75, 0.08, 1) == 128);
    CHECK(channel(*flow, 0.33, 0.165, 0) == 128);
    CHECK(channel(*flow, 0.33, 0.165, 1) == 128);
    CHECK(channel(*flow, 0.612, 0.280, 0) == 128);
    CHECK(channel(*flow, 0.612, 0.280, 1) == 128);
    CHECK(channel(*flow, 0.612, 0.280, 2) == 0);

    // The main waterfall flows down while the splitting boulder inside it stays masked out.
    CHECK(channel(*flow, 0.41, 0.85, 1) > 140);
    CHECK(channel(*flow, 0.41, 0.85, 2) > 200);
    CHECK(channel(*flow, 0.406, 0.778, 2) < 80);

    // The background castle waterfall flows down and the right waterfall flows diagonally down-left.
    CHECK(channel(*flow, 0.562, 0.420, 1) > 136);
    CHECK(channel(*flow, 0.562, 0.420, 2) > 120);
    CHECK(channel(*flow, 0.800, 0.630, 0) < 126);
    CHECK(channel(*flow, 0.800, 0.630, 1) > 134);
    CHECK(channel(*flow, 0.800, 0.630, 2) > 120);

    // All three chimney smoke plumes flow north-east (x > 128, y < 128) with smoke mask active.
    for (const auto& [su, sv] : std::array<std::pair<double, double>, 3>{
             {{0.265, 0.330}, {0.845, 0.180}, {0.915, 0.345}}}) {
        CHECK(channel(*flow, su, sv, 0) > 130);
        CHECK(channel(*flow, su, sv, 1) < 126);
        CHECK(channel(*flow, su, sv, 3) > 100);
    }

    // Castle windows get a calm cluster phase in [12, 145], propagated into their surrounding glow;
    // lower-right open torches get a lively torch phase (> 155).
    const int arch_phase = channel(*masks, 0.640, 0.451, 3);
    CHECK(channel(*masks, 0.640, 0.451, 0) > 200);
    CHECK(arch_phase >= 12);
    CHECK(arch_phase <= 145);
    CHECK(channel(*masks, 0.618, 0.451, 0) == 0);
    CHECK(channel(*masks, 0.618, 0.451, 1) > 20);
    CHECK(channel(*masks, 0.618, 0.451, 3) == arch_phase);
    for (const auto& [wu, wv] : std::array<std::pair<double, double>, 3>{
             {{0.712, 0.515}, {0.814, 0.350}, {0.722, 0.185}}}) {
        CHECK(channel(*masks, wu, wv, 0) > 150);
        CHECK(channel(*masks, wu, wv, 3) >= 12);
        CHECK(channel(*masks, wu, wv, 3) <= 145);
    }
    CHECK(channel(*masks, 0.788, 0.822, 0) > 120);
    CHECK(channel(*masks, 0.788, 0.822, 3) > 155);
}
