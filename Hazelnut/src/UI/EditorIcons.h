#pragma once
#include "Hazel/Scene/Entity.h"
#include <algorithm>
#include <cmath>
#include "PropertyUI.h"

namespace Hazel::Icons {
// Row order and provenance in Resources/Icons/Lucide-LICENSE.txt.
enum Icon {
    Select,
    Move,
    Rotate,
    Scale,
    Globe,
    Axes,
    Play,
    Simulate,
    Pause,
    Step,
    Stop,
    Camera,
    Quality,
    Layers,
    Eye,
    Sun,
    Bulb,
    Spot,
    Box,
    Audio,
    Image,
    Diamond,
    Text,
    Application,
    Monitor,
    Settings,
    Input,
    Physics,
    Code,
    Folder,
    Palette,
    Reset
};
inline thread_local ImTextureID Atlas = nullptr; // Borrowed for this ImGui frame.
inline Icon ForEntity(Entity e) {
    if (e.HasComponent<CameraComponent>())
        return Camera;
    if (e.HasComponent<DirectionalLightComponent>())
        return Sun;
    if (e.HasComponent<PointLightComponent>())
        return Bulb;
    if (e.HasComponent<SpotLightComponent>())
        return Spot;
    if (e.HasComponent<RectLightComponent>())
        return Monitor;
    if (e.HasComponent<ReflectionProbeComponent>())
        return Globe;
    if (e.HasComponent<AudioSourceComponent>())
        return Audio;
    if (e.HasComponent<MeshRendererComponent>())
        return Box;
    if (e.HasComponent<SpriteRendererComponent>())
        return Image;
    if (e.HasComponent<TextComponent>())
        return Text;
    if (e.HasComponent<ScriptComponent>())
        return Code;
    return Diamond;
}
inline ImU32 Tint(Icon icon) {
    if (icon == Sun || icon == Bulb || icon == Spot)
        return IM_COL32(255, 210, 129, 255);
    if (icon == Globe)
        return IM_COL32(127, 228, 191, 255);
    if (icon == Camera)
        return IM_COL32(187, 221, 235, 255);
    if (icon == Audio)
        return IM_COL32(206, 170, 245, 255);
    return ImGui::GetColorU32(ImGuiCol_Text);
}
inline void Draw(Icon icon, ImVec2 center, float size, ImU32 color) {
    if (!Atlas)
        return;
    const float u = float(icon % 8) / 8, v = float(icon / 8) / 4;
    const float x = std::floor(center.x - size * .5f), y = std::floor(center.y - size * .5f);
    ImGui::GetWindowDrawList()->AddImage(Atlas, {x, y}, {x + size, y + size}, {u, v}, {u + .125f, v + .25f},
                                         color);
}
inline float ButtonSize() { return std::round(ImGui::GetFontSize() * 1.7f); }
inline bool Button(const char* id, Icon icon, const char* tip, bool active = false, bool enabled = true,
                   bool primary = false) {
    const float side = ButtonSize();
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, active ? PropertyUI::Selected : ImVec4(0, 0, 0, 0));
    const bool click = ImGui::Button(id, {side, side});
    ImGui::PopStyleColor();
    const auto tint = active || primary ? PropertyUI::Emerald : ImGui::GetStyleColorVec4(ImGuiCol_Text);
    Draw(icon, {pos.x + side * .5f, pos.y + side * .5f}, std::round(side * .60f),
         active ? ImGui::ColorConvertFloat4ToU32(tint) : ImGui::GetColorU32(tint));
    ImGui::EndDisabled();
    PropertyUI::Help(tip);
    return click;
}
struct Category {
    Icon Glyph;
    const char* Name;
};
// Pair with EndChild. Compact windows use the same categories in a combo.
template <size_t N> void Categories(const Category (&items)[N], int& current, const char* body, float footer) {
    const float unit = ImGui::GetFontSize();
    const bool wide = ImGui::GetContentRegionAvail().x >= unit * 31;
    if (wide) {
        ImGui::BeginChild("Categories", {unit * 9.6f, -footer});
        for (size_t i = 0; i < N; ++i) {
            auto at = ImGui::GetCursorScreenPos();
            const bool selected = current == int(i);
            float height = std::round(unit * 1.95f);
            ImGui::PushID(int(i));
            ImGui::PushStyleColor(ImGuiCol_Button, selected ? PropertyUI::Selected : ImVec4(0, 0, 0, 0));
            if (ImGui::Button("##page", {-1, height}))
                current = int(i);
            ImGui::PopStyleColor();
            auto color =
                ImGui::GetColorU32(selected ? PropertyUI::Emerald : ImGui::GetStyleColorVec4(ImGuiCol_Text));
            Draw(items[i].Glyph, {at.x + unit, at.y + height * .5f}, unit, color);
            ImGui::GetWindowDrawList()->AddText({at.x + unit * 2, at.y + (height - unit) * .5f}, color,
                                                items[i].Name);
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::SameLine(0, unit);
    } else {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##page", items[current].Name)) {
            for (size_t i = 0; i < N; ++i)
                if (ImGui::Selectable(items[i].Name, current == int(i)))
                    current = int(i);
            ImGui::EndCombo();
        }
    }
    ImGui::BeginChild(body, {0, -footer});
    ImGui::SeparatorText(items[current].Name);
}
inline void SettingsWindow() {
    auto* vp = ImGui::GetMainViewport();
    const float size = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(vp->GetWorkCenter(), ImGuiCond_FirstUseEver, {.5f, .5f});
    ImGui::SetNextWindowSize({std::min(size * 44, vp->WorkSize.x), std::min(size * 30, vp->WorkSize.y)},
                             ImGuiCond_FirstUseEver);
}
} // namespace Hazel::Icons
