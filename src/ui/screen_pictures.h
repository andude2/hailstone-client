#pragma once

// The pictures behind the pre-game screens (login, server and character select without its scene) and the loading
// screens: any PNG, JPEG, BMP, TGA or DDS file of a loadingbackgrounds folder. A server's own,
// servers/<id>/assets/loadingbackgrounds, replaces the player's, ui/loadingbackgrounds, whenever it holds any; with
// neither, the pictures Hailstone ships (pictures/ beside the binary) are shown.

#include <filesystem>
#include <optional>
#include <vector>

struct ImDrawList;

namespace hailstone::ui {

// The name of both folders.
inline constexpr const char* kPictureFolder = "loadingbackgrounds";

// The picture files directly in `dir` (by extension, any case), sorted by name; none when it is missing.
std::vector<std::filesystem::path> list_pictures(const std::filesystem::path& dir);

// The server's pictures when its folder has any, else the player's, else the shipped ones.
std::vector<std::filesystem::path> screen_pictures(const std::filesystem::path& client_dir,
                                                   const std::filesystem::path& server_dir,
                                                   const std::filesystem::path& shipped_dir = {});

// The shipped splash's animation (shaders/splash.frag, app/splash_layer.h): the app binds its pipeline around
// the picture's image through these two calls, so this file stays free of Vulkan. `begin` is handed the loop's
// phase and the picture's texel size; `end` hands the draw list back to ImGui's own pipeline.
struct SplashFx {
    void* user = nullptr;
    void (*begin)(void* user, ImDrawList* list, float phase, float texel_u, float texel_v) = nullptr;
    void (*end)(void* user, ImDrawList* list) = nullptr;
};

// A picture to draw: an ImTextureID and its size in pixels.
struct ScreenPicture {
    void* id = nullptr;
    int width = 0, height = 0;
    const SplashFx* splash = nullptr; // set: drawn through the splash shader (its own pixels move; nothing over it)
};

// The splash loop's length and where a time (seconds, ImGui's clock) falls in it, 0..1; negative times wrap.
inline constexpr double kSplashLoopSeconds = 16.0;
float splash_phase(double time);

// Whether `file` is a splash the animation was made for: a hailstone.jpg (any case), the shipped one's name. A
// folder that ships its own hailstone.jpg with sidecars of its own (below) gets the same treatment with its data.
bool splash_picture_is_animated(const std::filesystem::path& file);

// A splash's animation data beside it (tools/gen_splash_flow.py): PNG bytes under .tex names, so list_pictures
// never takes them for pictures. None for a picture that is not a splash; the files' being there is the app's
// to find out (a splash without them is drawn as it is).
struct SplashSidecars {
    std::filesystem::path flow;
    std::filesystem::path masks;
};
std::optional<SplashSidecars> splash_sidecars(const std::filesystem::path& picture);

// Draws it over the whole main viewport, scaled to cover it: centred across and held to the top, so a wide screen
// cuts the overhang off the bottom (a title at the top stays whole) and a tall one off the sides.
void draw_screen_picture(ImDrawList* list, const ScreenPicture& picture);

} // namespace hailstone::ui
