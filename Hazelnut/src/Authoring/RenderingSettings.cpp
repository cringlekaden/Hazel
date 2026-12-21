#include "UI/EditorIcons.h"
#include "UI/CameraExposureUI.h"
#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "Hazel/Project/ProjectSerializer.h"
#include "Hazel/Renderer/Renderer.h"
#include "UI/PropertyUI.h"
#include <imgui.h>
#include <algorithm>
#include <sstream>
#include <cstdio>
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
            auto recovery = Resources::Get().UserData / "recovery";
            if (project->GetRendererRequests().Version == 1 && requests.Version == 2) {
                if (requests.Backend != RendererBackend::Automatic)
                    throw std::runtime_error("Migrate to Automatic before saving an explicit backend request");
                file.Open(m_Editor.m_ProjectFile.Path(), true);
                if (file.Original() != m_Editor.m_ProjectFile.Original())
                    throw std::runtime_error("Project descriptor changed before rendering migration");
                recovery /= "rendering-v1";
            }
            file.Save(ProjectSerializer(candidate).SerializeText(), recovery);
            if (requests.Version == 2)
                m_Editor.m_ProjectLoad.Problems.erase(
                    std::remove_if(m_Editor.m_ProjectLoad.Problems.begin(), m_Editor.m_ProjectLoad.Problems.end(),
                                   [](const auto& problem) { return problem.Property == "Runtime rendering"; }),
                    m_Editor.m_ProjectLoad.Problems.end());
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
        if (m_ArrangeDaylight) {
            const auto* viewport=ImGui::GetMainViewport();
            const auto origin=viewport->WorkPos, size=viewport->WorkSize;
            const float width=std::min(size.x,std::clamp(size.x*.32f,380.f,490.f));
            ImGui::SetNextWindowSize({width,std::min(650.f,std::max(300.f,size.y-60.f))});
            ImGui::SetNextWindowPos({origin.x+std::max(0.f,size.x-width-12),origin.y+44});
            m_ArrangeDaylight=false;
        }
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
        if (m_Editor.m_RayRequest.Any() || m_Editor.m_RayPreview)
            ImGui::TextWrapped("Saved with the scene. Viewport overrides are temporary.");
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
    bool AuthoringPanel::CreateSun()
    {
        auto& panel=m_Editor.m_SceneHierarchyPanel;
        if (panel.AuthoringScene()!=m_Editor.m_EditorScene) return false;
        return panel.Structural("Create and link sun",[&] {
            auto scene=panel.AuthoringScene();
            for (auto h:scene->GetAllEntitiesWith<DirectionalLightComponent>())
                if (Entity(h,scene.get()).GetComponent<DirectionalLightComponent>().Enabled)
                    throw std::runtime_error("Link the existing directional light or disable it first");
            if (!panel.AddEntity("Sun")) return false;
            auto lamp=panel.GetSelectedEntity();
            lamp.AddComponent<DirectionalLightComponent>();
            auto& presentation=scene->Presentation();
            presentation.SceneReferred=true;
            presentation.Daylight.Linked=true;
            presentation.Daylight.Sun=lamp.GetUUID();
            return true;
        });
    }
    static void SolarTimeline(Scene& scene, DaylightSettings& day)
    {
        const float unit = ImGui::GetFontSize();
        const auto width = ImGui::GetContentRegionAvail().x;
        const float hour = float(SolarHour(scene.SolarTime()));
        const int minutes = int(hour * 60 + .5f) % 1440;
        const auto sun = EvaluateSun(day, hour);
        ImGui::TextColored(PropertyUI::Emerald, "%02d:%02d", minutes / 60, minutes % 60);
        PropertyUI::WrapButton("Elevation +90.0°");
        ImGui::TextDisabled("Elevation %+.1f°", sun.Elevation);

        // This slider edits the transient clock only. Use the same evaluator
        // as the sky, including polar days and dates without a crossing.
        if (width >= 5.f * unit) {
            const auto start = ImGui::GetCursorScreenPos();
            const float height = unit * 5.4f, left = start.x + unit, span = width - 2 * unit;
            const float middle = start.y + unit * 2.15f;
            auto position = [&](float h) {
                const float elevation = EvaluateSun(day, h).Elevation;
                return ImVec2(left + span * (h / 24.f), middle - unit * 1.78f * elevation / 90.f);
            };
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(start, {start.x + width, start.y + height}, IM_COL32(19, 29, 39, 255), .4f * unit);
            draw->AddLine({left, middle}, {left + span, middle}, IM_COL32(104, 132, 138, 180));
            auto previous = position(0);
            for (int i = 1; i <= 96; ++i) {
                const auto current = position(i * .25f);
                const bool daylit = current.y < middle;
                if (daylit)
                    draw->AddQuadFilled({previous.x, middle}, {previous.x, std::min(previous.y, middle)},
                                        current, {current.x, middle}, IM_COL32(249, 180, 85, 26));
                draw->AddLine(previous, current,
                              daylit ? IM_COL32(255, 195, 104, 255) : IM_COL32(112, 148, 181, 230), 2.f);
                previous = current;
            }
            for (int h = 0; h <= 24; h += width > 11 * unit ? 6 : 12) {
                const auto text = fmt::format("{:02}", h);
                const float x = left + span * (h / 24.f);
                draw->AddLine({x, middle - 3}, {x, middle + 3}, IM_COL32(173, 202, 214, 230));
                draw->AddText({x - .5f * ImGui::CalcTextSize(text.c_str()).x, start.y + 4.1f * unit},
                              IM_COL32(187, 202, 214, 255), text.c_str());
            }
            const auto cursor = position(hour);
            draw->AddLine({cursor.x, start.y + .3f * unit}, {cursor.x, start.y + 3.9f * unit},
                          ImGui::GetColorU32(PropertyUI::Emerald));
            draw->AddCircleFilled(cursor, .46f * unit, IM_COL32(14, 24, 28, 255));
            draw->AddCircleFilled(cursor, .33f * unit, ImGui::GetColorU32(PropertyUI::Emerald));

            float preview = hour;
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{0, (height - unit) * .5f});
            ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, std::max(1.f, unit * 2.f - 4.f));
            for (auto style : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive,
                               ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive})
                ImGui::PushStyleColor(style, IM_COL32(0, 0, 0, 0));
            ImGui::SetNextItemWidth(width);
            if (ImGui::SliderFloat("##Solar preview", &preview, 0.f, 24.f, "",
                                   ImGuiSliderFlags_NoInput | ImGuiSliderFlags_NoRoundToFormat)) {
                scene.SetDaylightPlaying(false);
                scene.SetSolarTime(preview);
            }
            ImGui::PopStyleColor(5);
            ImGui::PopStyleVar(2);
            PropertyUI::Help("Drag to preview local solar time. Use preview sets the saved start time.");
        }
        if (ImGui::SmallButton(scene.DaylightPlaying() ? "Pause" : "Preview"))
            scene.SetDaylightPlaying(!scene.DaylightPlaying());
        PropertyUI::WrapButton("Reset");
        if (ImGui::SmallButton("Reset")) scene.ResetDaylight();
        PropertyUI::WrapButton("Use preview");
        ImGui::BeginDisabled(std::abs(SolarHour(scene.SolarTime()) - SolarHour(day.Time)) < .00001);
        if (ImGui::SmallButton("Use preview")) {
            day.Time = float(scene.SolarTime());
            scene.ResetDaylight();
        }
        ImGui::EndDisabled();
        const int seconds = int(SolarHour(day.Time) * 3600 + .5) % 86400;
        char stamp[16];
        std::snprintf(stamp, sizeof(stamp), "%02d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
        PropertyUI::Row row("start-time", "Start time",
                            {"Enter HH:MM or HH:MM:SS and press Return. Changing the start resets preview.",
                             nullptr, nullptr, unit * 6.f});
        if (ImGui::InputText("##time", stamp, sizeof(stamp),
                             ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
            int h = 0, m = 0, s = 0, end = 0;
            std::sscanf(stamp, "%2d:%2d:%2d%n", &h, &m, &s, &end);
            if (!end) std::sscanf(stamp, "%2d:%2d%n", &h, &m, &end);
            if (end && stamp[end] == 0 && h >= 0 && h < 24 && m >= 0 && m < 60 && s >= 0 && s < 60) {
                day.Time = float(h * 3600 + m * 60 + s) / 3600.f;
                scene.ResetDaylight();
            } else ImGui::OpenPopup("Check start time");
        }
        if (ImGui::BeginPopup("Check start time")) {
            ImGui::TextUnformatted("Use 00:00 to 23:59:59.");
            ImGui::EndPopup();
        }
    }
    bool AuthoringPanel::EditDaylight(ScenePresentation& settings)
    {
        auto& scene=*m_Editor.m_EditorScene;
        auto& d=settings.Daylight;
        int mode=d.Linked ? 1 : 0;
        const bool changedSource = PropertyUI::Combo("daylight-source","Source",mode,"Independent HDRI\0Linked daylight\0");
        if (changedSource) d.Linked=mode==1;
        unsigned enabled=0;
        int candidate=0;
        std::string names="Choose directional light";
        names+='\0';
        std::vector<uint64_t> ids{0};
        int selected=0;
        for (auto h:scene.GetAllEntitiesWith<DirectionalLightComponent>()) {
            Entity e(h,&scene);
            const auto id=uint64_t(e.GetUUID());
            const bool on=e.GetComponent<DirectionalLightComponent>().Enabled;
            enabled+=on;
            if (on) candidate=int(ids.size());
            if (id==d.Sun) selected=int(ids.size());
            ids.push_back(id);
            names+=fmt::format("{}{} · {:04x}",e.GetName(),on ? "" : " (off)",id&0xffff);
            names+='\0';
        }
        if (!d.Linked) {
            if (enabled && !settings.Environment.Asset.empty() && settings.Environment.Lighting)
                ImGui::TextWrapped("An HDRI containing a bright sun can duplicate your directional light. Check both sources.");
            return false;
        }
        if (changedSource && enabled == 1 && !d.Sun) {
            selected = candidate;
            d.Sun = ids.at(selected);
        }
        if (PropertyUI::Combo("sun-entity","Sun",selected,names.c_str())) d.Sun=ids.at(selected);
        if (selected > 0 && ImGui::SmallButton("Show sun")) {
            auto& panel = m_Editor.m_SceneHierarchyPanel;
            if (panel.AuthoringScene().get() == &scene) {
                panel.PropertiesVisible = true;
                panel.SetSelectedEntity(scene.GetEntityByUUID(d.Sun));
            }
        }
        if (!enabled && PropertyUI::PrimaryButton("Create and link sun")) {
            CreateSun();
            return true;
        }
        if (const auto reason=scene.DaylightProblem(); !reason.empty())
            PropertyUI::Validation(reason.c_str());
        int orientation=d.Manual ? 1 : 0;
        if (PropertyUI::Combo("sun-mode","Position",orientation,"Local solar time\0Manual angles\0")) d.Manual=orientation==1;
        if (d.Manual) {
            PropertyUI::SliderFloat("az","Azimuth",d.Azimuth,-180,180,"%.1f°");
            PropertyUI::SliderFloat("elev","Elevation",d.Elevation,-90,90,"%.1f°");
        } else {
            SolarTimeline(scene, d);
            struct Preset { SolarEvent Event; const char* Label; const char* Hint; };
            constexpr Preset presets[]={
                {SolarEvent::FirstLight,"First light","Rising through +5° elevation."},
                {SolarEvent::Noon,"Solar noon","12:00 local solar time."},
                {SolarEvent::Evening,"Evening","Falling through +5° elevation."},
                {SolarEvent::Twilight,"Twilight","Falling through −2° elevation."}
            };
            for (const auto& preset:presets) {
                if (preset.Event!=SolarEvent::FirstLight) PropertyUI::WrapButton(preset.Label);
                const auto hour=SolarEventHour(d,preset.Event);
                ImGui::BeginDisabled(!hour);
                if (ImGui::SmallButton(preset.Label) && hour) {
                    d.Time=float(*hour);
                    scene.ResetDaylight();
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s%s",preset.Hint,hour ? "" : " No crossing at this latitude and date.");
            }
            PropertyUI::Checkbox("advance","Run in Play",d.Run);
            if (d.Run || scene.DaylightPlaying())
                PropertyUI::DragFloat("rate","Min / second",d.Rate,.1f,-240,240,"%.2f");
        }
        PropertyUI::SliderFloat("aerosol","Haze",d.Haze,.25f,3.f,"%.2f ×");
        PropertyUI::Checkbox("air","Distance haze",d.Aerial);
        if (ImGui::CollapsingHeader("Location")) {
            if (!d.Manual) {
                PropertyUI::SliderFloat("latitude","Latitude",d.Latitude,-90,90,"%.1f°");
                PropertyUI::SliderInt("day","Day of year",d.Day,1,366);
            }
            PropertyUI::SliderFloat("north","North offset",d.North,-180,180,"%.1f°");
            ImGui::TextDisabled("North is -Z. East is +X. Height 2 m.");
        }
        const auto& activeView = m_Editor.m_PreviewID && m_Editor.m_ShotView ? *m_Editor.m_ShotView : m_Editor.m_RenderView;
        const auto& live = scene.PublishedDaylight();
        const auto& bound = activeView.DaylightRevision;
        // Diagnostic views can advance without publishing a clean sky for probes.
        const bool current = live.Sky && scene.RenderError().empty() && scene.DaylightProblem().empty() &&
            d == scene.Presentation().Daylight && !m_Editor.m_PathEnabled && bound &&
            bound->SceneIdentity == scene.RenderEpoch() && !bound->Diagnostic && bound->Environment;
        if (current && bound->Environment != live.Sky)
            ImGui::TextWrapped("Waiting for sky resources. Showing the previous sky.");
        if (ImGui::CollapsingHeader("Lighting sources")) {
            if (!current || bound->Environment != live.Sky)
                ImGui::TextDisabled("Current sky details unavailable");
            else {
                ImGui::TextWrapped("Clear sky · linked sun %llu · generation %llu",
                    (unsigned long long)d.Sun,(unsigned long long)live.Generation);
                ImGui::Text("Azimuth %.1f°   Elevation %.1f°",live.Sun.Azimuth,live.Sun.Elevation);
                ImGui::Text("Direct RGB   %.3f   %.3f   %.3f",live.Incident.r,live.Incident.g,live.Incident.b);
                ImGui::TextWrapped("Diffuse irradiance and GGX from disk-free sky. Scene exposure %s, %+.2f EV.",
                    settings.Exposure.Mode==ExposureMode::Automatic ? "auto" : "manual",settings.Exposure.CompensationStops);
            }
        }
        if (!scene.GetAllEntitiesWith<ReflectionProbeComponent>().empty())
            ImGui::TextWrapped("Static probes stay fixed. Check each probe in Properties before baking at a new time.");
        if (!settings.Environment.Asset.empty())
            ImGui::TextDisabled("Independent HDRI retained while linked.");
        return false;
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
                        if (!settings.Environment.Asset.empty() || settings.Daylight.Linked) {
                            m_Editor.ActionFailed(
                                "Unlink daylight and clear the environment before switching to display-referred rendering.");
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
            } else
                ImGui::TextDisabled("Display-referred rendering");
        }
        const bool mode = settings.SceneReferred;
        if (page == 1) {
            if (!settings.Daylight.Linked) PropertyUI::Color("scene-background", "Background", &settings.Background.x, {}, false);
            if (mode && Project::GetActive() && EditDaylight(settings)) return;
            if (mode && !settings.Daylight.Linked && Project::GetActive()) {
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
            if (!mode) {
                ImGui::TextWrapped("Use scene-referred presentation for daylight and image lighting.");
                if (ImGui::Button("Enable scene-referred lighting")) settings.SceneReferred=true;
            }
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
        }
        if (settings != current)
            PublishPresentation(settings, activity.Changed && !activity.Committed);
    }
    void AuthoringPanel::ProjectRendering() {
        ImGui::PushID("runtime-rendering");
        const auto can = Availability(EditorAction::EditAsset);
        if (m_RenderingDraft.Version == 1) {
            if (RendererPolicy::RequiresMigration(m_RenderingDraft))
                ImGui::TextWrapped("This project requests retired OpenGL rendering. Play and standalone export require migration.");
            ImGui::BeginDisabled(!can);
            if (ImGui::Button("Migrate to Automatic")) {
                const bool vsync = m_RenderingDraft.VSync;
                m_RenderingDraft = {};
                m_RenderingDraft.VSync = vsync;
                m_RenderingAuthored = true;
            }
            ImGui::EndDisabled();
        } else if (Project::GetActive()->GetRendererRequests().Version == 1) {
            ImGui::TextWrapped("Save to use Automatic and keep a Rendering Version 1 backup.");
        } else {
            int backend = m_RenderingDraft.Backend == RendererBackend::Metal ? 1 : 0;
            if (PropertyUI::Combo("backend", "Backend request", backend, "Automatic\0Metal 4\0",
                                  {"Applies on launch.", nullptr, can.Reason})) {
                m_RenderingDraft.Backend = backend == 1 ? RendererBackend::Metal : RendererBackend::Automatic;
                m_RenderingAuthored = true;
            }
        }
        const auto& launch = Application::Get().GetSpecification();
        PropertyUI::ReadOnly("backend-requested", "Launch request",
                             RendererPolicy::BackendName(launch.RequestedBackend));
        PropertyUI::ReadOnly("backend-active", "Active backend",
                             Renderer::GetAPI() == RendererAPI::API::Metal ? "Metal 4" : "Unavailable");
        if (launch.BackendCLIOverride)
            ImGui::TextDisabled("Command line overrides the saved backend.");
        // Availability is probed once, without opening an inactive context/queue.
        static const auto availability = RendererAPI::GetBackendAvailability();
        if (m_RenderingDraft.Backend == RendererBackend::Metal && !availability.Metal)
            ImGui::TextWrapped("Metal 4 is unavailable here: %s", availability.MetalReason.c_str());
        PropertyUI::ReadOnly("active-device", "GPU", Renderer::GetCapabilities().Device.c_str());
        const bool resetVSync = true;
        if (PropertyUI::Checkbox("vsync", "Runtime VSync", m_RenderingDraft.VSync, &resetVSync,
                                 {"Requests swap interval 1 or 0. Driver/compositor timing is not measured.",
                                  nullptr, can.Reason}))
            m_RenderingAuthored = true;
        ImGui::PopID();
    }
    void AuthoringPanel::EditorRendering() {
        PropertyUI::Checkbox("editor-vsync", "Editor VSync", m_Draft.VSync);
        PropertyUI::Help(
            "Live for the main editor window in Edit; restored after Stop. Detached windows follow "
            "their existing ImGui swap behavior. Timing is not measured.");
        if (m_Editor.m_SceneState != EditorLayer::SceneState::Edit)
            ImGui::TextWrapped("Editor VSync takes effect after Stop.");
    }
    void AuthoringPanel::CopyDeviceReport() {
        const auto &c = Renderer::GetCapabilities();
        std::ostringstream out;
        out << (c.Metal ? "Metal 4 | " : "Unavailable | ") << c.Vendor << " | " << c.Device << " | " << c.Driver
            << "\nLimits source: " << c.LimitsSource << "\nTargets: " << c.TargetFormats << "\nShaders: " << c.ShaderLoading
            << "\nCompute: " << c.Compute << "\nFeatures: " << c.Features
            << "\nTexture slots/bindings/size: " << c.MaxTextureSlots << '/' << c.MaxTextureBindings
            << '/' << c.MaxTextureSize
            << "\nColor attachments/draw buffers: " << c.MaxColorAttachments << '/'
            << c.MaxDrawBuffers << "\nSample limits all/color/integer/depth: " << c.MaxSamples
            << '/' << c.MaxColorSamples << '/' << c.MaxIntegerSamples << '/' << c.MaxDepthSamples
            << "\nLine widths: " << c.MinLineWidth << "–" << c.MaxLineWidth
            << '\n'
            << RendererPolicy::Describe(Renderer::GetResolution())
            << "\nMain-window submitted swap interval: " << Application::Get().GetWindow().IsVSync()
            << " (timing not measured)";
        ImGui::SetClipboardText(out.str().c_str());
        Notify(out.str());
    }
} // namespace Hazel
