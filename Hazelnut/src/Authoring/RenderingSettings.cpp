#include "UI/EditorIcons.h"
#include "UI/CameraExposureUI.h"
#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "Hazel/Project/ProjectSerializer.h"
#include "Hazel/Renderer/Renderer.h"
#include "Hazel/Renderer/Drawing/Renderer2D.h"
#include "UI/PropertyUI.h"
#include <imgui.h>
#include <sstream>
#include "ScenePresentationCommand.h"
namespace Hazel {
    const std::string &AuthoringPanel::RenderingRestartReason() const {
        m_RenderingRestart.clear();
        if (auto project = Project::GetActive()) {
            try {
                m_RenderingRestart = RendererPolicy::RestartReason(project->GetRendererRequests(),
                                                                   Renderer::GetResolution(),
                                                                   Renderer::GetCapabilities(), Application::Get().GetSpecification().ProjectBackend);
            } catch (const std::exception &e) {
                m_RenderingRestart = e.what();
            }
        }
        return m_RenderingRestart;
    }
    void AuthoringPanel::ApplyRuntimeVSync() {
        if (auto project = Project::GetActive())
            Application::Get().GetWindow().SetVSync(project->GetRendererRequests().VSync);
    }
    void AuthoringPanel::RestoreEditorVSync() {
        Application::Get().GetWindow().SetVSync(m_Preferences.VSync);
    }
    bool AuthoringPanel::SaveRenderingRequests(const RuntimeRendererRequests &requests) {
        if (!Require(EditorAction::EditAsset))
            return false;
        try {
            RendererPolicy::Validate(requests);
            const auto project = Project::GetActive();
            auto candidate = CreateRef<Project>();
            candidate->GetConfig() = project->GetConfig();
            candidate->GetConfig().Rendering = requests;
            auto file = m_Editor.m_ProjectFile; // Staged ownership; failure never publishes config.
            file.Save(ProjectSerializer(candidate).SerializeText(),
                      Resources::Get().UserData / "recovery");
            project->GetConfig().Rendering = requests;
            m_Editor.m_ProjectFile = std::move(file);
            m_Editor.m_ProjectLoad.Saved();
            m_RenderingDraft = requests;
            m_RenderingAuthored = true;
            m_Editor.m_ActionError.clear();
            const auto reason = RenderingRestartReason();
            Notify(reason.empty() ? "Rendering settings saved."
                                  : "Rendering settings saved. " + reason);
            return true;
        } catch (const std::exception &e) {
            return m_Editor.ActionFailed(e.what());
        }
    }
    bool AuthoringPanel::SaveNewSceneDefaults() {
        if(!Require(EditorAction::EditAsset))return false;
        try {
            const auto canonical=SceneDefaults::Read(SceneDefaults::Encode(m_SceneDefaultsDraft));
            auto project=Project::GetActive();auto candidate=CreateRef<Project>();candidate->GetConfig()=project->GetConfig();candidate->GetConfig().SceneDefaults=canonical;
            auto file=m_Editor.m_ProjectFile;file.Save(ProjectSerializer(candidate).SerializeText(),Resources::Get().UserData/"recovery");
            project->GetConfig().SceneDefaults=canonical;m_Editor.m_ProjectFile=std::move(file);m_Editor.m_ProjectLoad.Saved();
            Notify("New scene defaults saved.");return true;
        }catch(const std::exception& error){return m_Editor.ActionFailed(error.what());}
    }
    void AuthoringPanel::DrawSceneReconstruction(ScenePresentation& settings) {
        int choice = settings.Reconstruction == ReconstructionMode::MetalFXTemporal ? 3
                     : settings.Reconstruction == ReconstructionMode::MetalFX       ? 2
                     : settings.TemporalAA                                          ? 1
                                                                                    : 0;
        if (PropertyUI::Combo("scene-reconstruction", "Reconstruction", choice,
                              "Native (no AA)\0Native TAA\0MetalFX Spatial\0MetalFX Temporal\0")) {
            settings.Reconstruction = choice == 3   ? ReconstructionMode::MetalFXTemporal
                                      : choice == 2 ? ReconstructionMode::MetalFX
                                                    : ReconstructionMode::Basic;
            settings.TemporalAA = choice == 1 || choice == 3;
        }
        int scale = int(settings.RenderScalePercent);
        {
            PropertyUI::Row row("world-render-scale", "Render scale");
            row.Width(false);
            if (row.Result(ImGui::SliderInt("##value", &scale, 50, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)))
                settings.RenderScalePercent = unsigned(scale);
        }
        int quality = settings.OpaqueSamples == 4 ? 2 : settings.OpaqueSamples == 2 ? 1 : 0;
        if (PropertyUI::Combo("opaque-msaa", "MSAA", quality,
                              "Off\0"
                              "2 samples\0"
                              "4 samples\0"))
            settings.OpaqueSamples = 1u << quality;
        if (choice == 2 || choice == 3)
            PropertyUI::Checkbox("native-aa-fallback", choice == 3 ? "TAA fallback" : "Native TAA",
                                 settings.TemporalAA);
    }
    const char* AuthoringPanel::EffectiveReconstruction() const {
        if (!m_Editor.m_Framebuffer)
            return "Unavailable";
        const auto& status = m_Editor.m_Framebuffer->ReconstructionStatus();
        if (status.find("active=metalfx-temporal") != std::string::npos)
            return "MetalFX Temporal";
        if (status.find("active=metalfx") != std::string::npos)
            return "MetalFX Spatial";
        if (m_Editor.m_RenderView.Temporal.Submitted)
            return "Native TAA";
        if (status.find("active=basic") != std::string::npos)
            return "Basic scaling";
        return "Native";
    }
    void AuthoringPanel::PublishPresentation(const ScenePresentation& settings, bool continuous) {
        if (!Require(EditorAction::EditScene))
            return;
        auto& scene = *m_Editor.m_EditorScene;
        try {
            settings.Validate();
            auto* edit = dynamic_cast<ScenePresentationCommand*>(m_SceneHistory.Transaction());
            if (!edit) {
                PrepareSave();
                if (!m_SceneHistory.Begin(scene, CreateScope<ScenePresentationCommand>(scene, settings)))
                    throw std::runtime_error(m_SceneHistory.TakeDiagnostic());
                edit = static_cast<ScenePresentationCommand*>(m_SceneHistory.Transaction());
            }
            const bool reconstruction = scene.Presentation().Reconstruction != settings.Reconstruction;
            edit->Update(scene, settings);
            m_ActiveDocument = EditorDocument::Scene;
            if (reconstruction && m_Editor.m_Framebuffer)
                m_Editor.m_Framebuffer->ConfigureSceneReconstruction();
            if (!continuous && !m_SceneHistory.Commit(scene))
                throw std::runtime_error(m_SceneHistory.TakeDiagnostic());
        } catch (const std::exception& e) {
            m_Editor.ActionFailed(e.what());
        }
    }
    void AuthoringPanel::SceneSettings() {
        if (!m_ShowSceneSettings || !m_Editor.m_EditorScene)
            return;
        Icons::SettingsWindow();
        if (ImGui::Begin("Scene Settings", &m_ShowSceneSettings)) {
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
                m_ActiveDocument = EditorDocument::Scene;
                if (!ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
                    ImGui::IsKeyPressed(ImGuiKey_Escape))
                    m_ShowSceneSettings = false;
            }
            static constexpr Icons::Category pages[] = {{Icons::Quality, "Rendering"},
                                                        {Icons::Sun, "Environment"},
                                                        {Icons::Camera, "Exposure"},
                                                        {Icons::Layers, "Effects"},
                                                        {Icons::Bulb, "Shadows"}};
            Icons::Categories(pages, m_SceneCategory, "Scene settings fields",
                              ImGui::GetFrameHeightWithSpacing() + 8);
            ImGui::BeginDisabled(!Availability(EditorAction::EditScene));
            EditPresentation(false);
            ImGui::EndDisabled();
            ImGui::EndChild();
            ImGui::Separator();
            ImGui::BeginDisabled(!Availability(EditorAction::SaveScene));
            if (PropertyUI::PrimaryButton("Save Scene")) {
                m_ActiveDocument = EditorDocument::Scene;
                SaveActive();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextDisabled("%s", m_SceneHistory.Dirty(SceneText()) ? "Unsaved changes" : "Saved");
        }
        ImGui::End();
    }
    void AuthoringPanel::ViewportRendering() {
        if (!m_Editor.m_EditorScene)
            return;
        ImGui::SeparatorText("Scene quality");
        ImGui::BeginDisabled(!Availability(EditorAction::EditScene));
        EditPresentation(true);
        ImGui::EndDisabled();
        if (ImGui::Button("Scene Settings...")) {
            m_ShowSceneSettings = true;
            m_SceneCategory = 0;
            ImGui::SetWindowFocus("Scene Settings");
            ImGui::CloseCurrentPopup();
        }
    }
    void AuthoringPanel::EditPresentation(bool quick) {
        const auto& current = m_Editor.m_EditorScene->Presentation();
        auto settings = current;
        PropertyUI::EditActivity activity;
        PropertyUI::ActivityScope scope(activity);
        const int page = quick ? 0 : m_SceneCategory;
        if (page == 0) {
            if (!quick) {
                int mode = settings.SceneReferred ? 1 : 0;
                if (PropertyUI::Combo("presentation-mode", "Presentation", mode,
                                      "Display-referred\0Scene-referred (Neutral)\0")) {
                    settings.SceneReferred = mode == 1;
                    settings.Exposure = {};
                    if (mode)
                        settings.Exposure.Mode = ExposureMode::Automatic;
                    if (!mode) {
                        if (!settings.Environment.Asset.empty()) {
                            m_Editor.ActionFailed(
                                "Clear the environment before switching to display-referred rendering.");
                            return;
                        }
                        settings.TemporalAA = false;
                        settings.Reconstruction = ReconstructionMode::Basic;
                        settings.OpaqueSamples = 1;
                        settings.ScreenReflections.Enabled = false;
                        settings.Bloom.Enabled = false;
                    }
                }
            }
            if (settings.SceneReferred) {
                // Presets are ordinary edits to visible fields, never a second stored policy.
                int preset = 0;
                if (PropertyUI::Combo("preset", "Preset", preset,
                                      "Choose preset...\0Performance\0Balanced\0Quality\0",
                                      {"Sets render scale, MSAA, bloom, shadows, occlusion and reflections. "
                                       "Keeps reconstruction."}) &&
                    preset) {
                    settings.RenderScalePercent = preset == 1 ? 60 : preset == 2 ? 80 : 100;
                    settings.OpaqueSamples = 1;
                    settings.Shadows.Enabled = settings.Bloom.Enabled = settings.AmbientOcclusion.Enabled =
                        preset >= 2;
                    settings.ScreenReflections.Enabled = preset == 3;
                }
                DrawSceneReconstruction(settings);
                PropertyUI::ReadOnly("effective", "Active", EffectiveReconstruction());
                if (m_Editor.m_Framebuffer)
                    PropertyUI::Help(m_Editor.m_Framebuffer->ReconstructionStatus().c_str());
                if (Renderer::GetAPI() != RendererAPI::API::Metal)
                    ImGui::TextWrapped("MetalFX, TAA and MSAA require Metal. Your choices are saved.");
            } else
                ImGui::TextDisabled("Display-referred rendering");
        }
        const bool mode = settings.SceneReferred;
        if (page == 1) {
            PropertyUI::Color("scene-background", "Background", &settings.Background.x, {}, false);
            if (mode && Project::GetActive()) {
                ImGui::SeparatorText("Environment lighting");
                auto& environment = settings.Environment;
                auto previous = environment.Asset;
                AssetPicker("environment", "Environment asset", environment.Asset, ".henv",
                            Project::GetActive()->GetAssets(), m_EnvironmentPicker,
                            [this](const auto& path) { SelectAsset(path); });
                if (environment.Asset.empty() && !previous.empty())
                    environment = SceneEnvironment{};
                if (!environment.Asset.empty()) {
                    float degrees = glm::degrees(environment.Yaw);
                    if (PropertyUI::SliderFloat("environment-yaw", "Yaw (degrees)", degrees, -360, 360))
                        environment.Yaw = glm::radians(degrees);
                    PropertyUI::DragFloat("environment-gain", "Radiance gain", environment.Gain, .01f, 0, 1000);
                    int contribution = (environment.Lighting ? 1 : 0) | (environment.Background ? 2 : 0);
                    if (PropertyUI::Combo("environment-contribution", "Contribution", contribution,
                                          "Disabled\0Lighting only (hidden sky)\0Background only\0Lighting and "
                                          "visible sky\0")) {
                        environment.Lighting = (contribution & 1) != 0;
                        environment.Background = (contribution & 2) != 0;
                    }
                    auto status = Project::GetActive()->GetAssets()->Environment(environment.Asset);
                    if (!status.Accepted)
                        ImGui::TextDisabled("Prepare the environment to preview it.");
                    PropertyUI::Validation(status.Error.c_str());
                }
                if (ImGui::Button("New environment..."))
                    m_Environments.BeginCreate("Environments");
            }
            if (!mode)
                ImGui::TextDisabled("Use scene-referred presentation for image lighting.");
        }
        if (page == 2 && mode)
            DrawCameraExposure(settings.Exposure);
        if (!mode && (page == 2 || page == 3))
            ImGui::TextWrapped("Choose scene-referred presentation in Rendering to edit these settings.");
        if ((quick || page == 3) && mode) {
            auto& bloom = settings.Bloom;
            PropertyUI::Checkbox("bloom-enable", "Bloom", bloom.Enabled);
            if (!quick && bloom.Enabled) {
                PropertyUI::SliderFloat("bloom-intensity", "Intensity", bloom.Intensity, 0, .25f);
                PropertyUI::SliderFloat("bloom-radius", "Radius", bloom.Radius, 0, 1);
            }
            auto& ssr = settings.ScreenReflections;
            PropertyUI::Checkbox("ssr-enable", "Screen reflections", ssr.Enabled);
            if (!quick && ssr.Enabled) {
                int reflectionQuality = int(ssr.Quality), reflectionSteps = int(ssr.Steps);
                if (PropertyUI::Combo("ssr-quality", "Trace quality", reflectionQuality, "Low\0Medium\0High\0"))
                    ssr.Quality = unsigned(reflectionQuality);
                if (PropertyUI::SliderInt("ssr-steps", "Maximum trace steps", reflectionSteps, 8, 96))
                    ssr.Steps = unsigned(reflectionSteps);
                PropertyUI::DragFloat("ssr-distance", "Ray distance", ssr.Distance, .1f, .1f, 100);
                PropertyUI::DragFloat("ssr-thickness", "Thickness", ssr.Thickness, .005f, .005f, 1);
            }
        }
        if (quick || page == 4) {
            auto& shadows = settings.Shadows;
            PropertyUI::Checkbox("shadows-enable", "Cascaded shadows", shadows.Enabled);
            if (!quick && shadows.Enabled) {
                int shadowResolution = shadows.Resolution == 256    ? 0
                                       : shadows.Resolution == 512  ? 1
                                       : shadows.Resolution == 1024 ? 2
                                                                    : 3;
                if (PropertyUI::Combo("shadow-resolution", "Cascade resolution", shadowResolution,
                                      "256\0 512\0 1024\0 2048 (Ultra)\0"))
                    shadows.Resolution = 256u << shadowResolution;
                PropertyUI::DragFloat("shadow-distance", "Shadow distance", shadows.Distance, .1f, .1f, 10000);
                PropertyUI::SliderFloat("shadow-split", "Split distribution", shadows.SplitLambda, 0, 1);
                PropertyUI::SliderFloat("shadow-normal", "Normal bias (texels)", shadows.NormalBias, 0, 2);
                PropertyUI::SliderFloat("shadow-depth", "Depth bias (texels)", shadows.DepthBias, 0, 1);
                PropertyUI::SliderFloat("shadow-blend", "Cascade blend / fade", shadows.Blend, .01f, .25f);
            }
        }
        if (quick || page == 3) {
            auto& ao = settings.AmbientOcclusion;
            PropertyUI::Checkbox("ao-enable", "Ambient occlusion", ao.Enabled);
            if (!quick && ao.Enabled) {
                int quality = int(ao.Quality);
                if (PropertyUI::Combo("ao-quality", "Quality", quality, "Low\0Medium\0High\0Ultra\0"))
                    ao.Quality = unsigned(quality);
                PropertyUI::DragFloat("ao-radius", "Radius", ao.Radius, .01f, .001f, 100);
                PropertyUI::SliderFloat("ao-strength", "Strength", ao.Strength, 0, 1);
                PropertyUI::SliderFloat("ao-falloff", "Falloff fraction", ao.Falloff, .05f, 1);
            }
            if (ao.Enabled && Renderer::GetAPI() != RendererAPI::API::Metal)
                ImGui::TextDisabled("Ambient occlusion requires Metal 4.");
        }
        if (settings != current)
            PublishPresentation(settings, activity.Changed && !activity.Committed);
    }
    void AuthoringPanel::ProjectRendering() {
        ImGui::PushID("runtime-rendering");
        const auto can = Availability(EditorAction::EditAsset);
        int backend = int(m_RenderingDraft.Backend);
        if (PropertyUI::Combo("backend", "Backend request", backend, "Automatic\0OpenGL\0Metal 4\0",
                              {"CLI override > saved project > Automatic platform policy. Applies after restart.",
                               nullptr, can.Reason})) {
            m_RenderingDraft.Backend = RendererBackend(backend);
            m_RenderingAuthored = true;
        }
        const auto& launch = Application::Get().GetSpecification();
        PropertyUI::ReadOnly("backend-requested", "Launch request",
                             RendererPolicy::BackendName(launch.RequestedBackend));
        PropertyUI::ReadOnly("backend-active", "Active backend",
                             Renderer::GetAPI() == RendererAPI::API::Metal ? "Metal 4" : "OpenGL");
        if (launch.BackendCLIOverride)
            ImGui::TextDisabled("Command line overrides the saved backend.");
        // Availability is probed once, without opening an inactive context/queue.
        static const auto availability = RendererAPI::GetBackendAvailability();
        if (m_RenderingDraft.Backend == RendererBackend::Metal && !availability.Metal)
            ImGui::TextWrapped("Explicit Metal request is unsupported here: %s. It can be saved for another "
                               "machine; launch here with --opengl.",
                               availability.MetalReason.c_str());
        PropertyUI::ReadOnly("active-device", "GPU", Renderer::GetCapabilities().Device.c_str());
        const bool resetVSync = true;
        if (PropertyUI::Checkbox("vsync", "Runtime VSync", m_RenderingDraft.VSync, &resetVSync,
                                 {"Requests swap interval 1 or 0. Driver/compositor timing is not measured.",
                                  nullptr, can.Reason}))
            m_RenderingAuthored = true;
        const auto& caps = Renderer::GetCapabilities();
        const auto& current = Renderer::GetResolution();
        if (ImGui::CollapsingHeader("Shaders and batching")) {
            int shader = int(m_RenderingDraft.ShaderLoading), slots = int(m_RenderingDraft.TextureSlots);
            const int resetSlots = 32;
            if (PropertyUI::Combo("shader", "Shader loading", shader, "Automatic\0GLSL compatibility\0",
                                  {"Auto chooses SPIR-V when available, otherwise shaderc/Cross to GLSL 410.",
                                   nullptr, can.Reason})) {
                m_RenderingDraft.ShaderLoading = ShaderLoadingRequest(shader);
                m_RenderingAuthored = true;
            }
            PropertyUI::ReadOnly("shader-available", "Available paths", caps.ShaderLoading.c_str());
            const auto loaded = Renderer2D::GetQuadShaderLoadingPath();
            PropertyUI::ReadOnly("shader-effective", "Effective 2D program",
                                 caps.Metal                                            ? "Offline Metal library"
                                 : loaded == Shader::ProgramLoadingPath::SPIRV         ? "SPIR-V specialization"
                                 : loaded == Shader::ProgramLoadingPath::GeneratedGLSL ? "Generated GLSL 410"
                                                                                       : "Legacy GLSL");

            if (PropertyUI::DragInt(
                    "slots", "Texture batch slots", slots, 1, 2, 32, &resetSlots,
                    {"Includes white. A smaller limit can increase draw calls; no quality change.", nullptr,
                     can.Reason})) {
                m_RenderingDraft.TextureSlots = uint32_t(slots);
                m_RenderingAuthored = true;
            }
            PropertyUI::ReadOnly("slot-available", "Available limit",
                                 ("Device " + std::to_string(caps.MaxTextureSlots) + "; engine 32").c_str());
            PropertyUI::ReadOnly("slot-effective", "Effective now",
                                 std::to_string(current.Effective.TextureSlots).c_str());
        }
        try {
            const auto desired = RendererPolicy::Resolve(RendererPolicy::Settings(m_RenderingDraft), caps);
            if (m_RenderingDraft.ShaderLoading != ShaderLoadingRequest{} && !desired.ShaderReason.empty())
                ImGui::TextWrapped("%s", desired.ShaderReason.c_str());
            if (!desired.TextureReason.empty())
                ImGui::TextWrapped("%s; launch limit %u. Authored request retained.",
                                   desired.TextureReason.c_str(), desired.Effective.TextureSlots);
            const auto pending =
                RendererPolicy::RestartReason(m_RenderingDraft, current, caps, launch.ProjectBackend);
            if (!pending.empty())
                ImGui::TextWrapped("Restart required. %s", pending.c_str());
        } catch (const std::exception& e) {
            PropertyUI::Validation(e.what());
        }
        ImGui::PopID();
    }
    void AuthoringPanel::EditorRendering() {
        PropertyUI::Checkbox("editor-vsync", "Editor VSync", m_Draft.VSync);
        PropertyUI::Help(
            "Live for the main editor window in Edit; restored after Stop. Detached windows follow "
            "their existing ImGui swap behavior. Timing is not measured.");
        if (m_Editor.m_SceneState != EditorLayer::SceneState::Edit)
            ImGui::TextWrapped("Editor VSync takes effect after Stop.");
        if (ImGui::CollapsingHeader("Advanced editor diagnostics")) {
            int debug = int(m_Draft.DebugOutput);
            if (PropertyUI::Combo(
                    "debug-request", "GL debug output", debug, "Automatic\0Off\0On\0",
                    {"Auto enables debug output in Debug builds, disables it in Release/Dist. "
                     "Captures driver messages; not the Console's capture threshold."}))
                m_Draft.DebugOutput = DebugOutputRequest(debug);
            const auto &current = Renderer::GetResolution();
            const auto &caps = Renderer::GetCapabilities();
            PropertyUI::ReadOnly("debug-available", "Available",
                                 caps.DebugOutput ? "Core debug functions supported"
                                                  : "Unavailable on this context");
            PropertyUI::ReadOnly("debug-effective", "Effective now",
                                 current.Effective.EnableDebugOutput ? "On" : "Off");
            const auto desired =
                RendererPolicy::Resolve(RendererPolicy::Settings({}, m_Draft.DebugOutput), caps);
            if (!desired.DebugReason.empty())
                ImGui::TextWrapped("%s", desired.DebugReason.c_str());
            if (desired.Effective.EnableDebugOutput != current.Effective.EnableDebugOutput)
                ImGui::TextWrapped("Save preferences and restart Hazelnut to change driver "
                                   "capture. Current callback remains unchanged.");
        }
    }
    void AuthoringPanel::CopyDeviceReport() {
        const auto &c = Renderer::GetCapabilities();
        std::ostringstream out;
        out << (c.Metal ? "Metal 4 | " : "OpenGL | ") << c.Vendor << " | " << c.Device << " | " << c.Driver
            << "\nLimits source: " << c.LimitsSource << "\nTargets: " << c.TargetFormats << "\nShaders: " << c.ShaderLoading
            << "\nCompute: " << c.Compute << "\nFeatures: " << c.Features
            << "\nTexture slots/bindings/size: " << c.MaxTextureSlots << '/' << c.MaxTextureBindings
            << '/' << c.MaxTextureSize
            << "\nColor attachments/draw buffers: " << c.MaxColorAttachments << '/'
            << c.MaxDrawBuffers << "\nSample limits all/color/integer/depth: " << c.MaxSamples
            << '/' << c.MaxColorSamples << '/' << c.MaxIntegerSamples << '/' << c.MaxDepthSamples
            << "\nLine widths: " << c.MinLineWidth << "–" << c.MaxLineWidth
            << "\nGL SPIR-V/debug functions: " << c.ShaderBinaries << '/' << c.DebugOutput
            << '\n'
            << RendererPolicy::Describe(Renderer::GetResolution())
            << "\nMain-window submitted swap interval: " << Application::Get().GetWindow().IsVSync()
            << " (timing not measured)";
        ImGui::SetClipboardText(out.str().c_str());
        Notify(out.str());
    }
} // namespace Hazel
