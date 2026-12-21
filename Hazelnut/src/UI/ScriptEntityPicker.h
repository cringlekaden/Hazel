#pragma once
#include "Hazel/Scene/Entity.h"
#include "UI/PropertyUI.h"
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <cctype>
#include <string>

namespace Hazel::ScriptEntityPicker
{
inline const char* Kind(Entity entity)
{
    if (entity.HasComponent<UICanvasComponent>()) return "Canvas";
    if (entity.HasComponent<TextComponent>()) return "Text";
    if (entity.HasComponent<CharacterControllerComponent>()) return "Controller";
    if (entity.HasComponent<CameraComponent>()) return "Camera";
    if (entity.HasComponent<MeshRendererComponent>()) return "Mesh";
    if (entity.HasComponent<UIButtonComponent>()) return "Button";
    if (entity.HasComponent<SpriteRendererComponent>()) return "Sprite";
    if (entity.HasComponent<ScriptComponent>()) return "Script";
    return "Entity";
}

inline std::string Path(Scene& scene, Entity entity)
{
    std::string result = entity.GetName();
    auto parent = scene.GetRelationship(entity).Parent;
    for (size_t i = 0; parent && i < Scene::MaxDepth; ++i)
    {
        auto ancestor = scene.GetEntityByUUID(parent);
        if (!ancestor) break;
        result = ancestor.GetName() + " / " + result;
        parent = scene.GetRelationship(ancestor).Parent;
    }
    return result;
}

inline std::string Identity(Entity entity)
{
    return std::string(Kind(entity)) + " · #" + std::to_string(uint64_t(entity.GetUUID()));
}

inline bool Matches(const std::string& text, const std::string& query)
{
    return query.empty() || std::search(text.begin(), text.end(), query.begin(), query.end(),
        [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }) != text.end();
}

// Use the ID for interaction. Draw unformatted paths so names containing ##
// retain all their text. A long path wraps inside its own hit area.
inline bool Choice(Scene& scene, Entity choice, uint64_t current, const std::string& query)
{
    const auto id = uint64_t(choice.GetUUID());
    const auto path = Path(scene, choice);
    const auto identity = Identity(choice);
    if (!Matches(path, query) && !Matches(identity, query)) return false;
    const float width = std::max(ImGui::GetContentRegionAvail().x, 1.f);
    const float lineHeight = ImGui::CalcTextSize(path.c_str(), nullptr, false, width).y;
    const float height = lineHeight + ImGui::CalcTextSize(identity.c_str(), nullptr, false, width).y;
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::PushID(std::to_string(id).c_str());
    const bool choose = ImGui::Selectable("##pick", id == current, 0, {width, height});
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
    {
        const auto position = choice.GetComponent<TransformComponent>().Translation;
        ImGui::SetTooltip("Local position (scene units)  %.2f, %.2f, %.2f", position.x, position.y, position.z);
    }
    if (ImGui::IsItemVisible())
    {
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddText(nullptr, 0, pos, ImGui::GetColorU32(ImGuiCol_Text), path.c_str(), nullptr, width);
        draw->AddText(nullptr, 0, {pos.x, pos.y + lineHeight}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                      identity.c_str(), nullptr, width);
    }
    ImGui::PopID();
    return choose;
}

inline bool Draw(Scene& scene, const char* field, uint64_t& current, std::string& query)
{
    const auto before = current;
    auto target = scene.GetEntityByUUID(current);
    auto caption = target ? target.GetName() : current ? std::string("Missing") : std::string("None");
    {
        PropertyUI::Options options;
        options.MinimumFieldWidth = ImGui::GetFontSize() * 8;
        PropertyUI::Row row("value", field, options);
        const float font = ImGui::GetFontSize();
        ImGui::SetNextWindowSizeConstraints({font*18, 0}, {font*32, font*18});
        if (ImGui::BeginCombo("##value", caption.c_str()))
        {
            if (ImGui::IsWindowAppearing())
            {
                query.clear();
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##search", "Name, path, type or ID", &query);
            if (ImGui::Selectable("None · explicit null", !current)) current = 0;
            for (auto handle : scene.GetAllEntitiesWith<IDComponent>())
            {
                Entity candidate(handle, &scene);
                if (scene.IsEntityValid(candidate.GetUUID()) && Choice(scene, candidate, current, query))
                    current = candidate.GetUUID();
            }
            ImGui::EndCombo();
        }
        row.Result(current != before, true);
    }
    auto resolved = scene.GetEntityByUUID(current);
    if (resolved) ImGui::TextWrapped("%s · %s", Path(scene, resolved).c_str(), Identity(resolved).c_str());
    else if (current) ImGui::TextWrapped("Missing entity #%llu", static_cast<unsigned long long>(current));
    else ImGui::TextWrapped("Explicit null");
    return current != before;
}
}
