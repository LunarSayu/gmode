#pragma once

#include <imgui.h>

// ImGui dressed like Geometry Dash popups: brown panels, gold titles, outlined button labels.
namespace gd_style {
    enum class Tint { Green, Red };

    // The height of the big buttons in the bot tab; other buttons match text fields.
    inline constexpr float BIG_HEIGHT = 36;

    void load();
    void title(char const* text);
    bool button(char const* label, ImVec2 size = {0, 0}, Tint tint = Tint::Green);
    // A full-width bar with outlined text in the middle; `fraction` is 0 to 1.
    void progress(float fraction, char const* text);
}
