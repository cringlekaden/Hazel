#pragma once
#include "Hazel/Core/BuildIdentity.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/ImGui/ImGuiLayer.h"
#include "Hazel/Renderer/Resources/Texture.h"
#include <fstream>
#include "UI/PropertyUI.h"
#include <imgui.h>

namespace Hazel::EditorBrand {
    inline const std::string& BuildLabel() {
        static const auto label = [] {
            const auto& build = BuildIdentity::Current();
            std::string version, number;
            std::ifstream input(Resources::Resolve("Version.txt"));
            std::string prefix;
            if (input >> version >> number) prefix = version + " (" + number + ")  /  ";
            const char* system = build.System == "macos" ? "macOS" : build.System == "windows" ? "Windows" : "Linux";
            return prefix + build.Configuration + "  /  " + system + " " + build.Architecture;
        }();
        return label;
    }

    inline void Image(Ref<Texture2D>& texture, const char* file, float width) {
        if (!texture) texture = Texture2D::Create(Resources::Resolve(file).generic_u8string(),
                                                   TextureSpecification::ImGuiFile());
        ImGuiLayer::Image(texture->GetEditorTexture(), width, width*texture->GetHeight()/texture->GetWidth());
    }

    inline bool Action(const char* label, ImVec2 size = {}) {
        ImGui::PushStyleColor(ImGuiCol_Text, { .063f, .098f, .11f, 1 });
        ImGui::PushStyleColor(ImGuiCol_Button, PropertyUI::Emerald);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, { .608f, 1, .855f, 1 });
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, { .16f, .76f, .55f, 1 });
        const bool pressed = ImGui::Button(label, size);
        ImGui::PopStyleColor(4);
        return pressed;
    }
}
