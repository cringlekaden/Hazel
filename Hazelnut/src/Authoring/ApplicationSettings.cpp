#include "AuthoringPanel.h"
#include "EditorBrand.h"
#include "EditorLayer.h"
#include "Hazel/Project/ApplicationImage.h"
#include "UI/PropertyUI.h"
#include <algorithm>
#include <misc/cpp/imgui_stdlib.h>

namespace Hazel {
void AuthoringPanel::OpenProjectSettings()
{
    const auto& config = Project::GetActive()->GetConfig();
    m_RenderingDraft = Project::GetActive()->GetRendererRequests();
    m_RenderingAuthored = config.Rendering.has_value();
    m_ProjectName = config.Name;
    m_ApplicationDraft = config.Application;
    m_SceneDefaultsDraft = config.SceneDefaults;
    m_ScriptProject = config.ScriptProject;
    m_SaveNamespace = config.SaveNamespace;
    m_CollisionLayers = config.CollisionLayers;
    m_Startup = config.StartScene.generic_u8string();
    m_AssetDirectory = config.AssetDirectory.generic_u8string();
    m_Module = config.ScriptModulePath.generic_u8string();
    m_UIBindings.Values = Project::GetActive()->GetUIBindings();
    m_UIBindings.CancelCapture();
    m_ShowProject = true;
    m_ProjectChoicesLoaded = false;
}

void AuthoringPanel::ApplicationPreview::Load(const std::filesystem::path& root,
    const std::filesystem::path& reference, bool icon, uint64_t epoch)
{
    if (Epoch == epoch && Reference == reference && Root == root) return;
    Root = root;
    Reference = reference;
    Epoch = epoch;
    Image.reset();
    Error.clear();
    try {
        auto pixels = ReadApplicationImage(root, reference, icon);
        const float scale = (icon ? 192.f : 900.f) / std::max(pixels.Width, pixels.Height);
        if (scale < 1)
            pixels = ResizeApplicationImage(pixels, std::max(1u, uint32_t(scale*pixels.Width)),
                                            std::max(1u, uint32_t(scale*pixels.Height)));
        TextureSpecification spec;
        spec.Width = pixels.Width;
        spec.Height = pixels.Height;
        spec.WrapS = spec.WrapT = TextureWrap::ClampToEdge;
        spec.MagFilter = TextureFilter::Linear;
        auto image = Texture2D::Create(spec);
        image->SetData(pixels.Pixels.data(), uint32_t(pixels.Pixels.size()));
        Image = std::move(image);
    } catch (const std::exception& e) {
        Error = e.what();
    }
}

void AuthoringPanel::ApplicationPreview::Draw(float width, float height, bool icon) const
{
    const auto at = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, {at.x+width, at.y+height},
                        icon ? IM_COL32(37,45,50,255) : IM_COL32(16,25,28,255), 6);
    if (Image) {
        float pad = icon ? height*.12f : 0;
        const float scale = std::min((width-2*pad)/Image->GetWidth(), (height-2*pad)/Image->GetHeight());
        const float x = scale*Image->GetWidth()/2, y = scale*Image->GetHeight()/2;
        const ImVec2 center(at.x+width/2, at.y+height/2);
        auto texture = Image->GetEditorTexture();
        draw->AddImage(ImGuiLayer::Texture(texture), {center.x-x,center.y-y}, {center.x+x,center.y+y},
                       {0,texture.FlipY ? 1.f : 0.f}, {1,texture.FlipY ? 0.f : 1.f});
    }
    ImGui::Dummy({width,height});
    PropertyUI::Help(Reference.generic_u8string().c_str());
}

bool AuthoringPanel::ApplicationValid() const
{
    const auto& app = m_ApplicationDraft;
    return (app.DisplayName.empty() || app.DisplayName.find_first_not_of(' ') != std::string::npos) &&
        m_IconPreview.Error.empty() && (app.Splash == SplashMode::Disabled ||
        (m_SplashPreview.Error.empty() && (app.Splash != SplashMode::Custom || !app.SplashImage.empty())));
}

void AuthoringPanel::ApplicationSettings()
{
    auto& app = m_ApplicationDraft;
    const auto assets = Project::GetActive()->GetAssets();
    const auto& defaults = Resources::Get().Root;
    ImGui::Spacing();
    {
        PropertyUI::Row row("app-name", "Display name");
        row.Width(!app.DisplayName.empty());
        ImGui::InputTextWithHint("##name", m_ProjectName.c_str(), &app.DisplayName);
        if (row.Reset(!app.DisplayName.empty())) app.DisplayName.clear();
    }
    if (AssetPicker("app-icon", "Application icon", app.Icon, "ApplicationIcon", assets, m_IconPicker))
        m_IconPreview.Epoch = 0;
    int mode = int(app.Splash);
    if (PropertyUI::Combo("app-splash", "Startup splash", mode, "Hazel default\0Custom\0Disabled\0"))
        app.Splash = SplashMode(mode);
    if (app.Splash == SplashMode::Custom &&
        AssetPicker("splash-image", "Splash image", app.SplashImage, "SplashImage", assets, m_SplashPicker))
        m_SplashPreview.Epoch = 0;

    if (app.Icon.empty()) m_IconPreview.Load(defaults, "Brand/icon.png", true, 1);
    else m_IconPreview.Load(assets->Root(), app.Icon, true, assets->Epoch());
    if (app.Splash == SplashMode::Hazel) m_SplashPreview.Load(defaults, "Brand/hero.png", false, 1);
    else if (app.Splash == SplashMode::Custom && !app.SplashImage.empty())
        m_SplashPreview.Load(assets->Root(), app.SplashImage, false, assets->Epoch());
    else m_SplashPreview = {};

    ImGui::Spacing();
    ImGui::SeparatorText("Preview");
    float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    float side = std::min(width*.21f, 112.f);
    m_IconPreview.Draw(side, side, true);
    if (app.Splash != SplashMode::Disabled && width > 100) {
        ImGui::SameLine();
        m_SplashPreview.Draw(ImGui::GetContentRegionAvail().x, side, false);
    }
    ImGui::Spacing();
    if (app.Splash == SplashMode::Custom && app.SplashImage.empty())
        PropertyUI::Validation("Choose a PNG or JPEG from Assets.");
    if (!app.DisplayName.empty() && app.DisplayName.find_first_not_of(' ') == std::string::npos)
        PropertyUI::Validation("Enter a name or clear it to use the project name.");
    PropertyUI::Validation(m_IconPreview.Error.c_str());
    PropertyUI::Validation(m_SplashPreview.Error.c_str());
    if (ImGui::Button("Restore defaults")) app = {};
    PropertyUI::Help("Use the project name, Hazel icon and default splash.");
}

void AuthoringPanel::About()
{
    if (!m_ShowAbout) return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {.5f,.5f});
    if (ImGui::Begin("About Hazelnut", &m_ShowAbout, ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings)) {
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(at, {at.x+384,at.y+116}, IM_COL32_WHITE, 5);
        ImGui::Dummy({384,116});
        ImGui::SetCursorScreenPos({at.x+68, at.y+28});
        EditorBrand::Image(m_Wordmark, "Brand/wordmark.png", 248);
        ImGui::SetCursorScreenPos({at.x,at.y+132});
        ImGui::TextUnformatted("Hazelnut");
        ImGui::SameLine();
        ImGui::TextDisabled("  /  %s", Renderer::GetAPI() == RendererAPI::API::Metal ? "Metal 4" : "Unavailable");
        ImGui::TextDisabled("%s", EditorBrand::BuildLabel().c_str());
        if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape)) m_ShowAbout = false;
    }
    ImGui::End();
}
}
