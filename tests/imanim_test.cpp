// third_party/imanim (ImAnim 1.0.0, MIT; src/ui/imgui_layer.cpp and src/app/headless_app.cpp call its frame): the
// animation library a script's require('ImAnim') will sit on. Two properties the client depends on: its tweens need
// no ImGui context (a headless client has none), and its default context is never the null one MacroQuest's own
// ImAnim dies on a frame after.
#include <doctest/doctest.h>

#include <imgui.h>
#include <imgui_internal.h> // ImHashStr

#include "im_anim.h"

TEST_CASE("ImAnim: the default context is the current one, and a tween needs no ImGui context") {
    // MacroQuest nulls the current context around a plugin's draw and restores it; an exception escaping past that
    // restore leaves it null and the next frame crashes in im_anim.cpp. Nothing here ever sets it.
    CHECK(iam_context_get_current() != nullptr);
    CHECK(iam_context_get_current() == iam_context_get_default_context());

    const iam_ease_desc out_cubic = iam_ease_preset(iam_ease_out_cubic);
    // The preset evaluator takes the ease type itself, not a descriptor.
    CHECK(iam_eval_preset(iam_ease_out_cubic, 0.0f) == doctest::Approx(0.0f));
    CHECK(iam_eval_preset(iam_ease_out_cubic, 1.0f) == doctest::Approx(1.0f));
    CHECK(iam_eval_preset(iam_ease_out_cubic, 0.5f) > 0.5f); // out: ahead of the straight line

    // No ImGui context: the channel is made at its initial value, and global time never advances without a frame, so
    // it stays there however often it is asked. A script calling this from a headless client gets its start value.
    const ImGuiID id = ImHashStr("imanim-test-a"), channel = ImHashStr("v");
    for (int i = 0; i < 3; ++i)
        CHECK(iam_tween_float(id, channel, 1.0f, 0.25f, out_cubic, iam_policy_crossfade, 0.0f, 0.0f) ==
              doctest::Approx(0.0f));
}

TEST_CASE("ImAnim: a frame advances a tween to its target") {
    const iam_ease_desc out_cubic = iam_ease_preset(iam_ease_out_cubic);
    const ImGuiID id = ImHashStr("imanim-test-b"), channel = ImHashStr("v");
    CHECK(iam_tween_float(id, channel, 1.0f, 0.25f, out_cubic, iam_policy_crossfade, 0.0f, 0.0f) ==
          doctest::Approx(0.0f));

    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures; // (1.92: the atlas is built by NewFrame)
    io.DisplaySize = ImVec2(640, 480);
    for (int i = 0; i < 30; ++i) { // half a second at 60 Hz, past the 0.25 s tween
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        iam_update_begin_frame();
        iam_clip_update(io.DeltaTime);
        ImGui::Render();
    }
    ImGui::DestroyContext(ctx);

    CHECK(iam_tween_float(id, channel, 1.0f, 0.25f, out_cubic, iam_policy_crossfade, 0.0f, 0.0f) ==
          doctest::Approx(1.0f));
}
