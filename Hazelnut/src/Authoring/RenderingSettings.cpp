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
            Notify(reason.empty() ? "Rendering requests saved; current GPU policy already meets "
                                    "them. Runtime VSync applies on Play/Simulate."
                                  : "Rendering requests saved. " + reason);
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
            Notify("New-scene defaults saved. Existing scenes and workspaces retain their authored values.");return true;
        }catch(const std::exception& error){return m_Editor.ActionFailed(error.what());}
    }
    void AuthoringPanel::DrawSceneReconstruction(ScenePresentation& settings) {
        int choice = settings.Reconstruction == ReconstructionMode::MetalFXTemporal ? 3 :
            settings.Reconstruction == ReconstructionMode::MetalFX ? 2 : settings.TemporalAA ? 1 : 0;
        if (PropertyUI::Combo("scene-reconstruction", "World reconstruction", choice,
                              "Native (no AA)\0Native TAA\0MetalFX spatial\0MetalFX temporal\0")) {
            settings.Reconstruction = choice == 3 ? ReconstructionMode::MetalFXTemporal :
                choice == 2 ? ReconstructionMode::MetalFX : ReconstructionMode::Basic;
            settings.TemporalAA = choice == 1 || choice == 3;
        }
        int scale = int(settings.RenderScalePercent);
        if (PropertyUI::SliderInt("world-render-scale","World render scale (%)",scale,50,100))
            settings.RenderScalePercent=unsigned(scale);
        int quality = settings.OpaqueSamples == 4 ? 2 : settings.OpaqueSamples == 2 ? 1 : 0;
        if (PropertyUI::Combo("opaque-msaa", "Opaque geometry MSAA", quality, "Off\0" "2 samples\0" "4 samples\0"))
            settings.OpaqueSamples = 1u << quality;
        if (choice == 2 || choice == 3)
            PropertyUI::Checkbox("native-aa-fallback", choice == 3 ? "Use native TAA on MetalFX fallback" :
                                 "Native TAA before spatial scaling", settings.TemporalAA);
    }
    void AuthoringPanel::SceneSettings() {
        if(!m_ShowSceneSettings || !m_Editor.m_EditorScene)return;
        ImGui::SetNextWindowSize({540,340},ImGuiCond_FirstUseEver);
        ImGui::Begin("Scene Settings",&m_ShowSceneSettings);
        ImGui::TextDisabled("Applies to this scene");
        ImGui::TextWrapped("Apply previews the changes. Save the scene to keep them for Play and export.");
        auto& scene=*m_Editor.m_EditorScene;
        if(m_PresentationScene!=scene.GetIdentity()){m_PresentationScene=scene.GetIdentity();m_ScenePresentationDraft=scene.Presentation();}
        // Keep Apply/Revert visible as the renderer form grows; only fields scroll.
        ImGui::BeginChild("Scene settings fields",{0,-ImGui::GetFrameHeightWithSpacing()*4});
        int mode = m_ScenePresentationDraft.SceneReferred ? 1 : 0;
        if (PropertyUI::Combo("presentation-mode", "World presentation", mode,
                              "Display-referred\0Scene-referred (Neutral)\0"))
        {
            m_ScenePresentationDraft.SceneReferred = mode == 1;
            m_ScenePresentationDraft.Exposure = {};
            if (mode) m_ScenePresentationDraft.Exposure.Mode = ExposureMode::Automatic;
            if(!mode) {
                m_ScenePresentationDraft.TemporalAA=false;
                m_ScenePresentationDraft.Reconstruction=ReconstructionMode::Basic;
                m_ScenePresentationDraft.OpaqueSamples=1;
                m_ScenePresentationDraft.ScreenReflections.Enabled=false;
                m_ScenePresentationDraft.Bloom.Enabled = false;
            }
        }
        if (mode) DrawCameraExposure(m_ScenePresentationDraft.Exposure);
        ImGui::SeparatorText("HDR presentation");
        ImGui::BeginDisabled(!mode);
        auto& bloom = m_ScenePresentationDraft.Bloom;
        PropertyUI::Checkbox("bloom-enable", "HDR bloom", bloom.Enabled);
        if (bloom.Enabled) {
            PropertyUI::SliderFloat("bloom-intensity", "Bloom intensity", bloom.Intensity, 0, .25f);
            PropertyUI::SliderFloat("bloom-radius", "Bloom radius", bloom.Radius, 0, 1);
        }
        ImGui::SeparatorText("Antialiasing and reconstruction");
        DrawSceneReconstruction(m_ScenePresentationDraft);
        ImGui::EndDisabled();
        if (m_Editor.m_Framebuffer && !m_Editor.m_Framebuffer->ReconstructionStatus().empty()) {
            auto layout=m_Editor.m_Framebuffer->PresentationResolution();
            ImGui::Text("World %u x %u   Output %u x %u",layout.Scene.Extent.x,layout.Scene.Extent.y,layout.Output.Extent.x,layout.Output.Extent.y);
            ImGui::TextDisabled("%s",m_Editor.m_Framebuffer->ReconstructionStatus().c_str());
        }
        ImGui::TextWrapped("MetalFX temporal provides its own antialiasing. Native TAA requires scene-referred HDR. World 2D and screen UI stay unjittered. History rejects cuts and newly exposed geometry.");
        if(Renderer::GetAPI()!=RendererAPI::API::Metal)ImGui::TextWrapped("OpenGL uses its native single-sample path for these settings.");
        ImGui::SeparatorText("Screen-space reflections");
        auto& ssr=m_ScenePresentationDraft.ScreenReflections;
        ImGui::BeginDisabled(!mode);
        PropertyUI::Checkbox("ssr-enable","Screen-space reflections",ssr.Enabled);
        ImGui::BeginDisabled(!ssr.Enabled);
        int reflectionQuality=int(ssr.Quality), reflectionSteps=int(ssr.Steps);
        if (PropertyUI::Combo("ssr-quality","Trace quality",reflectionQuality,"Low\0Medium\0High\0"))
            ssr.Quality=unsigned(reflectionQuality);
        if (PropertyUI::SliderInt("ssr-steps","Maximum trace steps",reflectionSteps,8,96))
            ssr.Steps=unsigned(reflectionSteps);
        PropertyUI::DragFloat("ssr-distance","Ray distance (world units)",ssr.Distance,.1f,.1f,100);
        PropertyUI::DragFloat("ssr-thickness","Depth thickness (world units)",ssr.Thickness,.005f,.005f,1);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::SeparatorText("Directional shadows");
        auto& shadows=m_ScenePresentationDraft.Shadows;
        PropertyUI::Checkbox("shadows-enable","Cascaded shadows",shadows.Enabled);
        int shadowResolution=shadows.Resolution==256?0:shadows.Resolution==512?1:shadows.Resolution==1024?2:3;
        if(PropertyUI::Combo("shadow-resolution","Cascade resolution",shadowResolution,"256\0 512\0 1024\0 2048 (Ultra)\0"))shadows.Resolution=256u<<shadowResolution;
        PropertyUI::DragFloat("shadow-distance","Shadow distance",shadows.Distance,.1f,.1f,10000);
        PropertyUI::SliderFloat("shadow-split","Split distribution",shadows.SplitLambda,0,1);
        PropertyUI::SliderFloat("shadow-normal","Normal bias (texels)",shadows.NormalBias,0,2);
        PropertyUI::SliderFloat("shadow-depth","Depth bias (texels)",shadows.DepthBias,0,1);
        ImGui::TextWrapped("Ultra uses four 2048 maps in a 64 MiB depth atlas. Bias values use each cascade's world texel size.");
        PropertyUI::SliderFloat("shadow-blend","Cascade blend / fade",shadows.Blend,.01f,.25f);
        ImGui::TextWrapped("Four cascades with fixed PCF for the directional key. Static opaque and masked meshes cast and receive shadows on Metal and OpenGL.");
        ImGui::SeparatorText("Screen-space ambient occlusion");
        auto& ao=m_ScenePresentationDraft.AmbientOcclusion;
        PropertyUI::Checkbox("ao-enable","XeGTAO (Metal 4)",ao.Enabled);
        int quality=int(ao.Quality);
        if(PropertyUI::Combo("ao-quality","Quality",quality,"Low\0Medium\0High\0Ultra\0"))ao.Quality=unsigned(quality);
        PropertyUI::DragFloat("ao-radius","Radius (world units)",ao.Radius,.01f,.001f,100);
        PropertyUI::SliderFloat("ao-strength","Strength",ao.Strength,0,1);
        PropertyUI::SliderFloat("ao-falloff","Falloff fraction",ao.Falloff,.05f,1);
        if(Renderer::GetAPI()!=RendererAPI::API::Metal)ImGui::TextWrapped("XeGTAO is unavailable on OpenGL; the saved request is inactive.");
        PropertyUI::ReadOnly("presentation-source","Source","Authored scene; applies on Apply / Save");
        ImGui::TextWrapped(
            "Scene-referred world surfaces use exposure and fixed Neutral tone mapping. Screen UI "
            "stays display-linear and independent of exposure. Both camera projections are "
            "supported. Prepared image lighting is separate from the directional key.");
        PropertyUI::Color("scene-background","Background",&m_ScenePresentationDraft.Background.x,{},false);
        if(mode && Project::GetActive()) {
            ImGui::SeparatorText("Environment instance");
            auto &environment=m_ScenePresentationDraft.Environment;
            auto previous=environment.Asset;
            AssetPicker("environment","Environment asset",environment.Asset,".henv",Project::GetActive()->GetAssets(),m_EnvironmentPicker,[this](const auto &path){SelectAsset(path);});
            if(environment.Asset.empty() && !previous.empty())environment=SceneEnvironment{};
            if(!environment.Asset.empty()) {
                float degrees=glm::degrees(environment.Yaw);
                if(PropertyUI::SliderFloat("environment-yaw","Yaw (degrees)",degrees,-360,360))environment.Yaw=glm::radians(degrees);
                PropertyUI::DragFloat("environment-gain","Radiance gain",environment.Gain,.01f,0,1000);
                int contribution = (environment.Lighting ? 1 : 0) | (environment.Background ? 2 : 0);
                if (PropertyUI::Combo("environment-contribution", "Environment contribution", contribution,
                        "Disabled\0Lighting only (hidden sky)\0Background only\0Lighting and visible sky\0"))
                {
                    environment.Lighting = (contribution & 1) != 0;
                    environment.Background = (contribution & 2) != 0;
                }
                if (contribution == 1)
                    ImGui::TextWrapped("The hidden image still lights the scene and appears in reflections.");
                auto status=Project::GetActive()->GetAssets()->Environment(environment.Asset);
                PropertyUI::ReadOnly("environment-effective","Effective generation",status.Accepted?(AssetKey(status.Accepted->Generation)+" / "+status.Accepted->Identity).c_str():"None; prepare the environment asset");
                PropertyUI::Validation(status.Error.c_str());
            }
            if(ImGui::Button("New environment..."))m_Environments.BeginCreate("Environments");
            ImGui::TextWrapped("The image uses the same orientation and gain for lighting and the visible sky. Yaw and gain take effect without preparing the environment again.");
        }
        if(!mode&&!m_ScenePresentationDraft.Environment.Asset.empty()&&ImGui::Button("Clear scene environment"))m_ScenePresentationDraft.Environment={};
        ImGui::EndChild();
        bool valid=true;try{m_ScenePresentationDraft.Validate();}catch(const std::exception &e){PropertyUI::Validation(e.what());valid=false;}
        const auto can=Availability(EditorAction::EditScene);ImGui::BeginDisabled(!can||!valid);
        if(PropertyUI::PrimaryButton("Apply scene settings")) {
            PrepareSave();m_ActiveDocument=EditorDocument::Scene;
            if(!m_SceneHistory.Execute(scene,CreateScope<ScenePresentationCommand>(scene,m_ScenePresentationDraft)))m_Editor.ActionFailed(m_SceneHistory.TakeDiagnostic());
            else if(m_Editor.m_Framebuffer) m_Editor.m_Framebuffer->ConfigureSceneReconstruction();
        }
        ImGui::EndDisabled();ImGui::SameLine();
        if(ImGui::Button("Revert form"))m_ScenePresentationDraft=scene.Presentation();
        ImGui::TextWrapped("Picker displays sRGB; scene stores linear RGB. Apply participates in Undo/Redo; Save writes the scene.");
        ImGui::End();
    }
    void AuthoringPanel::ProjectRendering() {
        if (!ImGui::CollapsingHeader("Runtime performance / advanced renderer requests", ImGuiTreeNodeFlags_DefaultOpen))
            return;
        ImGui::PushID("runtime-rendering");
        ImGui::TextWrapped("Portable requests for Play/Simulate and Nutella. GPU policies apply at "
                           "launch; no live renderer recreation.");
        PropertyUI::ReadOnly("request-source","Request source",Project::GetActive()->GetConfig().Rendering?"Authored project .hproj":"Built-in runtime defaults");
        PropertyUI::ReadOnly("effective-source","Effective source","Launch policy + detected context; batching/shaders require restart");
        const auto saved = Project::GetActive()->GetRendererRequests();
        const bool dirty = saved.Backend != m_RenderingDraft.Backend || saved.VSync != m_RenderingDraft.VSync ||
                           saved.TextureSlots != m_RenderingDraft.TextureSlots ||
                           saved.ShaderLoading != m_RenderingDraft.ShaderLoading;
        ImGui::TextDisabled(dirty ? "Unsaved rendering draft"
                                  : "Saved project requests (or engine defaults)");
        const auto can = Availability(EditorAction::EditAsset);
        int backend = int(m_RenderingDraft.Backend);
        if (PropertyUI::Combo("backend", "Backend request", backend, "Automatic\0OpenGL\0Metal 4\0",
                              {"CLI override > saved project > Automatic platform policy. Applies after restart.", nullptr, can.Reason})) {
            m_RenderingDraft.Backend = RendererBackend(backend);
            m_RenderingAuthored = true;
        }
        const auto& launch = Application::Get().GetSpecification();
        PropertyUI::ReadOnly("backend-requested", "Launch request", RendererPolicy::BackendName(launch.RequestedBackend));
        PropertyUI::ReadOnly("backend-active", "Active backend", Renderer::GetAPI()==RendererAPI::API::Metal ? "Metal 4" : "OpenGL");
        ImGui::TextWrapped("%s", launch.BackendCLIOverride ? "CLI override active; remove it to honor the saved project request." : "Launch uses saved project request or Automatic platform policy.");
        // Availability is probed once, without opening an inactive context/queue.
        static const auto availability = RendererAPI::GetBackendAvailability();
        ImGui::TextWrapped("Metal 4 availability: %s", availability.Metal ? "Native device family checked; Apple Silicon / macOS 27+" : availability.MetalReason.c_str());
        ImGui::TextWrapped("OpenGL availability: %s. Inactive backend limits are not queried.", availability.OpenGLReason.c_str());
        if (m_RenderingDraft.Backend == RendererBackend::Metal && !availability.Metal)
            ImGui::TextWrapped("Explicit Metal request is unsupported here: %s. It can be saved for another machine; launch here with --opengl.", availability.MetalReason.c_str());
        const auto& device = Renderer::GetCapabilities();
        ImGui::SeparatorText("Active renderer capabilities");
        PropertyUI::ReadOnly("active-device", "GPU", device.Device.c_str());
        PropertyUI::ReadOnly("active-vendor", "Vendor", device.Vendor.c_str());
        PropertyUI::ReadOnly("active-driver", "API / driver", device.Driver.c_str());
        ImGui::TextWrapped("Limits source: %s", device.LimitsSource.c_str());
        ImGui::TextWrapped("Texture slots / bindings / 2D / cube: %u / %u / %u / %u", device.MaxTextureSlots, device.MaxTextureBindings, device.MaxTextureSize, device.MaxCubeSize);
        ImGui::TextWrapped("Uniform bindings / bytes / attributes: %u / %u / %u; color attachments / draw buffers: %u / %u", device.MaxUniformBindings, device.MaxUniformBlockBytes, device.MaxVertexAttributes, device.MaxColorAttachments, device.MaxDrawBuffers);
        ImGui::TextWrapped("Device sample ceiling: %u; engine targets: 1 sample. Compute: %s", device.MaxSamples, device.Compute ? "Available" : "Unavailable in Hazel OpenGL 4.1 backend");
        ImGui::TextWrapped("Targets: %s", device.TargetFormats.c_str());
        ImGui::TextWrapped("Features: %s. HDR attachments and tone mapping; SDR display output.", device.Features.c_str());
        ImGui::TextWrapped("Shader loading: %s", device.ShaderLoading.c_str());
        const bool resetVSync = true;
        if (PropertyUI::Checkbox(
                "vsync", "Runtime VSync", m_RenderingDraft.VSync, &resetVSync,
                {"Requests swap interval 1 or 0. Driver/compositor timing is not measured.",
                 nullptr, can.Reason}))
            m_RenderingAuthored = true;
        PropertyUI::ReadOnly("interval", "Current window interval",
                             Application::Get().GetWindow().IsVSync() ? "1 submitted"
                                                                      : "0 submitted");
        ImGui::TextWrapped(
            "Edit uses editor preference; Play/Simulate uses saved project request.");
        int shader = int(m_RenderingDraft.ShaderLoading),
            slots = int(m_RenderingDraft.TextureSlots);
        const int resetSlots = 32;
        if (PropertyUI::Combo(
                "shader", "Shader loading", shader, "Automatic\0GLSL compatibility\0",
                {"Auto chooses SPIR-V when available, otherwise shaderc/Cross to GLSL 410.",
                 nullptr, can.Reason})) {
            m_RenderingDraft.ShaderLoading = ShaderLoadingRequest(shader);
            m_RenderingAuthored = true;
        }
        const auto &caps = Renderer::GetCapabilities();
        const auto &current = Renderer::GetResolution();
        PropertyUI::ReadOnly("shader-available", "Available paths",
                             caps.ShaderLoading.c_str());
        const auto loaded = Renderer2D::GetQuadShaderLoadingPath();
        PropertyUI::ReadOnly("shader-effective", "Effective 2D program",
                             caps.Metal ? "Offline Metal library" : loaded == Shader::ProgramLoadingPath::SPIRV ? "SPIR-V specialization"
                             : loaded == Shader::ProgramLoadingPath::GeneratedGLSL
                                 ? "Generated GLSL 410"
                                 : "Legacy GLSL");
        if (ImGui::CollapsingHeader("Advanced batching")) {
            if (PropertyUI::DragInt(
                    "slots", "Texture batch slots", slots, 1, 2, 32, &resetSlots,
                    {"Includes white. A smaller limit can increase draw calls; no quality change.",
                     nullptr, can.Reason})) {
                m_RenderingDraft.TextureSlots = uint32_t(slots);
                m_RenderingAuthored = true;
            }
            PropertyUI::ReadOnly(
                "slot-available", "Available limit",
                ("Device " + std::to_string(caps.MaxTextureSlots) + "; engine 32").c_str());
            PropertyUI::ReadOnly("slot-effective", "Effective now",
                                 std::to_string(current.Effective.TextureSlots).c_str());
        }
        bool valid = true;
        try {
            const auto desired =
                RendererPolicy::Resolve(RendererPolicy::Settings(m_RenderingDraft), caps);
            if (!desired.TextureReason.empty())
                ImGui::TextWrapped("%s; launch limit %u. Authored request retained.",
                                   desired.TextureReason.c_str(), desired.Effective.TextureSlots);
            ImGui::TextWrapped("%s", desired.ShaderReason.c_str());
            const auto pending = RendererPolicy::RestartReason(m_RenderingDraft, current, caps, launch.ProjectBackend);
            if (!pending.empty())
                ImGui::TextWrapped("%s. Save requests, save wanted documents, close normally, and "
                                   "launch this project again.",
                                   pending.c_str());
        } catch (const std::exception &e) {
            valid = false;
            PropertyUI::Validation(e.what());
        }
        ImGui::BeginDisabled(!valid || !can);
        if (ImGui::Button("Save rendering requests"))
            SaveRenderingRequests(m_RenderingDraft);
        ImGui::EndDisabled();
        PropertyUI::Help(can.Reason);
        ImGui::TextWrapped("This save preserves scene/asset drafts and other configuration. "
                           "General Project Settings still stages reopening when saved below.");
        if (ImGui::SmallButton("Detected device / editor graphics")) {
            m_ShowPreferences = true;
            m_PreferenceCategory = 2;
            m_PreferenceSearch.clear();
            m_Draft = m_Preferences;
        }
        ImGui::PopID();
    }
    void AuthoringPanel::EditorRendering() {
        PropertyUI::Checkbox("editor-vsync", "Editor VSync", m_Draft.VSync);
        PropertyUI::Help(
            "Live for the main editor window in Edit; restored after Stop. Detached windows follow "
            "their existing ImGui swap behavior. Timing is not measured.");
        PropertyUI::ReadOnly("swap-current", "Current submitted interval",
                             Application::Get().GetWindow().IsVSync() ? "1" : "0");
        if (m_Editor.m_SceneState != EditorLayer::SceneState::Edit)
            ImGui::TextWrapped("The current runtime uses the project's VSync request; editor "
                               "preference applies after Stop.");
        if (Project::GetActive() && ImGui::SmallButton("Project runtime rendering"))
            m_ShowProject = true;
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
