#include "meteor_widgets.h"
#include "translation.h"

#include <charconv>
#include <fmt/format.h>

namespace meteor::widgets {

bool colorEditor(std::array<float, 4>& value, bool& rainbow, ImVec4 preview) {
    using notebot::ui::translate;
    const auto pos = ImGui::GetCursorScreenPos();
    const float size = theme::px(32);
    const ImVec2 end(pos.x + size, pos.y + size);
    ImGui::InvisibleButton("##color", ImVec2(size, size),
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool swatchClicked = clicked();
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, end, theme::color(theme::UiColor::BackgroundNormal));
    draw->AddRectFilled(pos, end, ImGui::ColorConvertFloat4ToU32(preview));
    ImGui::SameLine(0, gap());
    if (button(translate("preview.Edit").c_str(), theme::px(46)) || swatchClicked) ImGui::OpenPopup("##picker");

    bool changed = false;
    if (ImGui::BeginPopup("##picker", ImGuiWindowFlags_NoScrollbar)) {
        ImGui::SetNextItemWidth(theme::px(220));
        changed = ImGui::ColorPicker4("##rgba", value.data(),
            ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaNoBg);
        const bool previousRainbow = rainbow;
        checkbox("##rainbow", rainbow);
        changed |= rainbow != previousRainbow;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(translate("notebot.ui.rainbow").c_str());

        if (iconButton("##copy", 0, 1, translate("notebot.ui.copy_color").c_str())) {
            const auto packed = ImGui::ColorConvertFloat4ToU32(ImVec4(value[0], value[1], value[2], value[3]));
            const auto hex = fmt::format("#{:02X}{:02X}{:02X}{:02X}",
                (packed >> IM_COL32_R_SHIFT) & 255, (packed >> IM_COL32_G_SHIFT) & 255,
                (packed >> IM_COL32_B_SHIFT) & 255, (packed >> IM_COL32_A_SHIFT) & 255);
            ImGui::SetClipboardText(hex.c_str());
        }
        ImGui::SameLine(0, gap());
        if (iconButton("##paste", 0, 2, translate("notebot.ui.paste_color").c_str())) {
            const char* clipboard = ImGui::GetClipboardText();
            const std::string_view hex = clipboard ? clipboard : "";
            if (hex.size() == 9 && hex.front() == '#') {
                unsigned rgba = 0;
                const auto result = std::from_chars(hex.data() + 1, hex.data() + hex.size(), rgba, 16);
                if (result.ec == std::errc{} && result.ptr == hex.data() + hex.size()) {
                    value = {((rgba >> 24) & 255) / 255.f, ((rgba >> 16) & 255) / 255.f,
                             ((rgba >> 8) & 255) / 255.f, (rgba & 255) / 255.f};
                    changed = true;
                }
            }
        }
        ImGui::EndPopup();
    }
    return changed;
}

} // namespace meteor::widgets
