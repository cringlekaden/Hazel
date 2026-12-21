#include "UI/EditorIcons.h"
#include "Hazel/ImGui/ImGuiLayer.h"
#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "UI/PropertyUI.h"
#include <algorithm>
#include <imgui.h>

namespace Hazel
{
ActionAvailability AuthoringPanel::RuntimeAvailability(RuntimeAction action) const
{
    if (action == RuntimeAction::Play) return Availability(EditorAction::Play);
    if (action == RuntimeAction::Simulate) return Availability(EditorAction::Simulate);
    const auto available = Availability(EditorAction::RuntimeControl);
    if (!available) return available;
    if (!m_Editor.m_ActiveScene) return {"No runtime scene"};
    if (action == RuntimeAction::Step && !m_Editor.m_ActiveScene->IsPaused())
        return {"Pause first to advance one update"};
    return {};
}
bool AuthoringPanel::InvokeRuntime(RuntimeAction action)
{
    const auto available = RuntimeAvailability(action);
    if (!available) return m_Editor.ActionFailed(available.Reason);
    switch (action)
    {
    case RuntimeAction::Play: return m_Editor.OnScenePlay();
    case RuntimeAction::Simulate: return m_Editor.OnSceneSimulate();
    case RuntimeAction::Stop:
        m_Editor.OnSceneStop();
        return m_Editor.m_SceneState == EditorLayer::SceneState::Edit;
    case RuntimeAction::TogglePause:
        m_Editor.m_ActiveScene->SetPaused(!m_Editor.m_ActiveScene->IsPaused());
        return true;
    case RuntimeAction::Step:
        m_Editor.m_ActiveScene->Step();
        return true;
    }
    return false;
}
void AuthoringPanel::Toolbar()
{
    const bool editing = m_Editor.m_SceneState == EditorLayer::SceneState::Edit;
    const bool paused = !editing && m_Editor.m_ActiveScene && m_Editor.m_ActiveScene->IsPaused();
    const auto action = [&](const char* id, Icons::Icon icon, RuntimeAction command,
                            const char* help, bool active = false) {
        auto available = RuntimeAvailability(command);
        if (Icons::Button(id,icon,available.Reason && !active ? available.Reason : help,
                          active,bool(available),command==RuntimeAction::Play && editing))
            InvokeRuntime(command);
    };
    action("##play",Icons::Play,RuntimeAction::Play,"Play",m_Editor.m_SceneState==EditorLayer::SceneState::Play);
    ImGui::SameLine();
    action("##simulate",Icons::Simulate,RuntimeAction::Simulate,"Simulate physics",m_Editor.m_SceneState==EditorLayer::SceneState::Simulate);
    ImGui::SameLine();
    action("##pause",Icons::Pause,RuntimeAction::TogglePause,paused?"Resume":"Pause",paused);
    ImGui::SameLine();
    action("##step",Icons::Step,RuntimeAction::Step,"Step one frame");
    ImGui::SameLine();
    action("##stop",Icons::Stop,RuntimeAction::Stop,"Stop");
}
void AuthoringPanel::Caption() {
    auto &window = Application::Get().GetWindow();
    if (window.GetCaptionState().Requested != m_Preferences.CustomCaption)
        window.SetCustomCaption(m_Preferences.CustomCaption);
    const bool custom = window.GetCaptionState().Custom;
    const auto *viewport = ImGui::GetMainViewport();
    const float remaining = ImGui::GetContentRegionAvail().x;
    const float button = ImGui::GetFrameHeight() * 1.5f;
    const float controls = custom ? button * 3 + ImGui::GetStyle().ItemSpacing.x * 3 : 0;
    if (custom && remaining < controls + ImGui::GetFontSize() * 5) {
        window.UseNativeCaption("Native fallback: menus and caption controls need "
                                "more width; enable again in Preferences to retry");
        return;
    }
    const auto start = ImGui::GetCursorScreenPos();
    CaptionLayout layout;
    const auto project =
        Project::GetActive() ? Project::GetActive()->GetConfig().Name : std::string("No project");
    const std::string identity = project + " | " + ActiveName();
    // Clip identity on small windows; the full value remains in status/native
    // title.
    const float width = std::max(0.f, remaining - controls);
    if (width > ImGui::GetFontSize() * 3) {
        const auto end = ImVec2(start.x + width, start.y + ImGui::GetFrameHeight());
        ImGui::GetWindowDrawList()->PushClipRect(start, end, true);
        ImGui::GetWindowDrawList()->AddText(
            {start.x + ImGui::GetStyle().FramePadding.x,
             start.y + ImGui::GetStyle().FramePadding.y},
            ImGui::GetColorU32(window.IsFocused() ? ImGuiCol_Text : ImGuiCol_TextDisabled),
            identity.c_str());
        ImGui::GetWindowDrawList()->PopClipRect();
        ImGui::Dummy({width, ImGui::GetFrameHeight()});
        if (ImGui::CalcTextSize(identity.c_str()).x > width)
            PropertyUI::Help(identity.c_str());
        layout.Drag = {start.x - viewport->Pos.x, start.y - viewport->Pos.y, width,
                       ImGui::GetFrameHeight()};
    }
    if (custom) {
        const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        ImGui::SetCursorScreenPos({right - controls, start.y});
        bool first = true;
        auto control = [&](const char *id, CaptionRect &rect, CaptionHit hit, auto action,
                           const char *help) {
            if (!first)
                ImGui::SameLine();
            first = false;
            const auto position = ImGui::GetCursorScreenPos();
            const bool hover = window.GetCaptionPointerHit() == hit;
            if (hover)
                ImGui::PushStyleColor(ImGuiCol_Button,
                                      ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
            if (ImGui::Button(id, {button, ImGui::GetFrameHeight()}))
                action();
            if (hover)
                ImGui::PopStyleColor();
            rect = {position.x - viewport->Pos.x, position.y - viewport->Pos.y, button,
                    ImGui::GetFrameHeight()};
            auto *draw = ImGui::GetWindowDrawList();
            const auto color = ImGui::GetColorU32(ImGuiCol_Text);
            const float size = ImGui::GetFontSize() * .6f;
            const ImVec2 p{position.x + (button - size) * .5f,
                           position.y + (ImGui::GetFrameHeight() - size) * .5f};
            if (hit == CaptionHit::Minimize)
                draw->AddLine({p.x, p.y + size * .75f}, {p.x + size, p.y + size * .75f}, color);
            else if (hit == CaptionHit::Close) {
                draw->AddLine(p, {p.x + size, p.y + size}, color);
                draw->AddLine({p.x + size, p.y}, {p.x, p.y + size}, color);
            } else if (window.GetPlacement().Maximized) {
                draw->AddRect({p.x + size * .25f, p.y}, {p.x + size, p.y + size * .75f}, color);
                draw->AddRect({p.x, p.y + size * .25f}, {p.x + size * .75f, p.y + size}, color);
            } else
                draw->AddRect(p, {p.x + size, p.y + size}, color);
            if (hover && hit == CaptionHit::Maximize)
                ImGui::SetTooltip("%s", help);
            else
                PropertyUI::Help(help);
        };
        control(
            "##minimize", layout.Minimize, CaptionHit::Minimize, [&] { window.Minimize(); },
            "Minimize; editor documents remain open");
        control(
            "##maximize", layout.Maximize, CaptionHit::Maximize, [&] { window.ToggleMaximize(); },
            "Maximize or restore; Windows 11 offers Snap layouts on hover or Win+Z");
        control(
            "##close", layout.Close, CaptionHit::Close, [&] { window.RequestClose(); },
            "Close through document/job decisions (Alt+F4)");
    }
    window.SetCaptionLayout(custom ? layout : CaptionLayout{});
}
void AuthoringPanel::Report(Issue issue, std::string title, std::string reason, uint64_t entity,
                            const std::string& component, uint64_t operation, const std::filesystem::path& import)
{
    Problem problem;
    problem.Project = m_ProjectGeneration;
    problem.Kind = issue;
    problem.Import = import;
    problem.Serial = ++m_ProblemSequence;
    problem.Title = std::move(title);
    // Managed traces and compiler transcripts remain in Console.
    problem.Reason = reason.substr(0, reason.find_first_of("\r\n"));
    // Remove the runtime UUID and generation from the short initialization
    // message. No navigation or readiness decision depends on message text.
    if (issue==Issue::Play && !entity) {
        const auto where=problem.Reason.find(" on entity ");
        const auto end=problem.Reason.find("): ", where);
        if (end!=std::string::npos) problem.Reason.erase(where,end+1-where);
    }
    problem.Operation = operation;
    const auto& scene = m_Editor.m_EditorScene;
    if (scene && (issue == Issue::Play || issue == Issue::Simulation || issue==Issue::Daylight)) {
        problem.Scene = scene->GetIdentity();
        if (entity && scene->IsEntityValid(entity)) {
            problem.EntityID = entity;
            problem.Lifetime = scene->GetAuthoringLifetime(entity);
            problem.Structure = scene->GetAuthoringStructureVersion(entity);
            if (component == "ScriptComponent") problem.Section = "Script";
            if (component == "StaticCollider3DComponent") problem.Section = "Collider 3D";
            if (component == "CharacterControllerComponent") problem.Section = "Character Controller";
            if (component == "CapsuleProbe3DComponent") problem.Section = "Capsule Probe 3D";
        }
    }
    if (Project::GetActive()) problem.Epoch = Project::GetActive()->GetAssets()->Epoch();
    m_Problems.insert_or_assign(ProblemKey{issue, import}, std::move(problem));
}

bool AuthoringPanel::Current(const Problem& problem) const
{
    if (problem.Project != m_ProjectGeneration) return false;
    const auto active=m_Problems.find({problem.Kind, problem.Import});
    if (active==m_Problems.end() || active->second.Serial!=problem.Serial) return false;
    if (!problem.Scene) return true;
    const auto& scene = m_Editor.m_EditorScene;
    return scene && scene->GetIdentity() == problem.Scene &&
        (!problem.EntityID || (scene->IsEntityValid(problem.EntityID) &&
         scene->GetAuthoringLifetime(problem.EntityID) == problem.Lifetime &&
         scene->GetAuthoringStructureVersion(problem.EntityID) == problem.Structure));
}

bool AuthoringPanel::Locate(const Problem& problem)
{
    return Current(problem) && FocusProperties(problem.EntityID, problem.Section);
}

bool AuthoringPanel::FocusProperties(uint64_t entity, const std::string& section)
{
    const auto& scene=m_Editor.m_EditorScene;
    if (!entity || !scene || !scene->IsEntityValid(entity) || !Availability(EditorAction::EditScene)) return false;
    auto& panel = m_Editor.m_SceneHierarchyPanel;
    if (panel.AuthoringScene()!=scene || !panel.SetSelectedEntity(scene->GetEntityByUUID(entity))) return false;
    panel.PropertiesVisible = true;
    auto sections = panel.Sections();
    if (!section.empty()) sections[section] = true;
    panel.RestoreSections(sections);
    ImGui::SetWindowFocus("Properties");
    return true;
}

void AuthoringPanel::ShowProblems()
{
    m_ShowProblems = m_FocusProblems = true;
}

void AuthoringPanel::DrawProblems()
{
    if (m_PlayConflict) {
        auto scene = m_Editor.m_EditorScene;
        if (!scene || scene->GetIdentity() != m_PlayConflict) m_PlayConflict = 0;
        else {
            ImGui::OpenPopup("Multiple primary cameras");
            if (ImGui::BeginPopupModal("Multiple primary cameras", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextWrapped("Play may use a different camera. Choose a primary in Problems to fix this.");
                if (ImGui::Button("Choose camera")) {
                    m_PlayConflict = 0;
                    ImGui::CloseCurrentPopup();
                    ShowProblems();
                }
                ImGui::SameLine();
                if (ImGui::Button("Play anyway")) {
                    m_PlayConflict = 0;
                    ImGui::CloseCurrentPopup();
                    ContinuePlay(false);
                }
                ImGui::EndPopup();
            }
        }
    }
    if (!m_ShowProblems) return;
    if (m_FocusProblems) ImGui::SetNextWindowFocus();
    m_FocusProblems = false;
    ImGui::SetNextWindowSize({ImGui::GetFontSize()*28, ImGui::GetFontSize()*17}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Problems", &m_ShowProblems)) {
        bool conflict = m_Editor.m_SceneHierarchyPanel.DrawCameraConflict();
        if (m_PrefabScene) {
            ImGui::PushID("Prefab roles");
            if (SceneHierarchyPanel::PrimaryIDs(*m_PrefabScene).size() > 1) ImGui::TextUnformatted("Prefab");
            conflict |= m_PrefabInspector.DrawCameraConflict();
            ImGui::PopID();
        }
        if (!conflict && !HasOpenProblems() && std::none_of(m_Problems.begin(), m_Problems.end(),
                [&](const auto &item) { return Current(item.second); }))
            ImGui::TextDisabled("No current problems");
        RecoveryControls(true);
        for (const auto& [key, p] : m_Problems) {
            const auto issue=key.Kind;
            if (!Current(p)) continue;
            ImGui::PushID(int(issue));
            if (issue==Issue::Import) ImGui::PushID(std::to_string(p.Operation).c_str());
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored({1,.61f,.46f,1}, "%s",p.Title.c_str());
            ImGui::TextUnformatted(p.Reason.c_str());
            if (p.EntityID) {
                if (!Availability(EditorAction::EditScene)) ImGui::TextWrapped("Return to Edit to select this entity.");
                else if (ImGui::SmallButton(("Show " + (p.Section.empty() ? std::string("Properties") : p.Section)).c_str()))
                    Locate(p);
            }
            if (issue==Issue::Daylight) {
                if (ImGui::SmallButton("Choose linked sun")) {
                    m_SceneCategory=1;
                    m_ShowSceneSettings=true;
                    ImGui::SetWindowFocus("Scene Settings");
                }
            } else if (issue == Issue::Import) {
                ImGui::TextWrapped("%s",p.Import.generic_u8string().c_str());
                if (ImGui::SmallButton("Show import")) RevealImport(p);
            } else if (issue == Issue::Export || issue == Issue::SaveSelection || issue == Issue::ExportPackage) {
                if (Project::GetActive() && p.Epoch != Project::GetActive()->GetAssets()->Epoch())
                    ImGui::TextWrapped("Assets changed. Review files again.");
                if (ImGui::SmallButton("Build Settings")) ShowSetupOperation(SetupOperation::Export);
            } else if (issue == Issue::Build || issue == Issue::Reload || p.Section == "Script" ||
                       (issue == Issue::Play && !p.EntityID && m_Editor.m_RuntimeSession.HasScriptFault())) {
                if (!p.EntityID && issue == Issue::Play)
                    ImGui::TextWrapped("Check the script or prefab. The runtime entity may no longer exist.");
                if (ImGui::SmallButton("Build setup")) ShowSetupOperation(SetupOperation::BuildScripts);
            }
            PropertyUI::WrapButton("Console details");
            if (ImGui::SmallButton("Console details")) {
                if (p.Operation) m_Console.ShowOperation(p.Operation);
                else m_Console.ShowMessages();
            }
            ImGui::PopTextWrapPos();
            if (issue==Issue::Import) ImGui::PopID();
            ImGui::Separator();
            ImGui::PopID();
        }
    }
    ImGui::End();
}

void AuthoringPanel::Status()
{
    const auto docs = Documents();
    const auto dirty =
        std::count_if(docs.begin(), docs.end(), [](const auto &doc) { return doc.Dirty; });
    const auto project = Project::GetActive() ? Project::GetActive()->GetConfig().Name : "No project";
    const auto scene = m_Editor.m_EditorScenePath.empty()
                           ? std::string("Untitled scene")
                           : m_Editor.m_EditorScenePath.filename().u8string();
    const auto sceneDoc = std::find_if(docs.begin(), docs.end(), [](const auto &doc)
                                       { return doc.Kind == EditorDocument::Scene; });
    const std::string title = project + " — " + scene +
                              (sceneDoc != docs.end() && sceneDoc->Dirty ? " *" : "") + " — Hazelnut";
    if (title != m_LastTitle)
    {
        Application::Get().GetWindow().SetTitle(title);
        m_LastTitle = title;
    }
    ImGui::BeginChild("Editor status",
                      {0, ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().FramePadding.y * 2},
                      false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const char *mode = m_Editor.m_SceneState == EditorLayer::SceneState::Edit   ? "Edit"
                       : m_Editor.m_SceneState == EditorLayer::SceneState::Play ? "Play"
                                                                                : "Simulate";
    const std::string operation = m_Editor.m_Console->Status(m_ProjectGeneration);
    const auto& document=m_Editor.m_EditorScene;
    const auto conflict=document ? document->DaylightProblem() : std::string{};
    if (!conflict.empty()) Report(Issue::Daylight,"Linked daylight",conflict,document->Presentation().Daylight.Sun);
    else Resolve(Issue::Daylight);
    for (auto it=m_Problems.begin(); it!=m_Problems.end();)
        if (!Current(it->second)) it=m_Problems.erase(it);
        else ++it;
    const std::string identity = scene + "  ·  " + mode +
                                 (dirty ? "  ·  " + std::to_string(dirty) + " unsaved" : "");
    ImGui::AlignTextToFramePadding();
    if (!m_Problems.empty() || HasOpenProblems()) {
        const auto title = m_Problems.empty() ? "Open needs attention" : m_Problems.begin()->second.Title;
        ImGui::PushStyleColor(ImGuiCol_Text,{1,.61f,.46f,1});
        if (ImGui::SmallButton("View problem")) ShowProblems();
        ImGui::SameLine();
        ImGui::TextUnformatted(title.c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    if (m_Tools.Busy() || !operation.empty() || m_Editor.m_Console->Errors() ||
        m_Editor.m_SceneFile.NeedsBackup() || m_Editor.m_ProjectFile.NeedsBackup() ||
        m_Editor.m_SceneLoad.State==DocumentLoadState::EditableWithProblems ||
        m_Editor.m_ProjectLoad.State==DocumentLoadState::EditableWithProblems) {
        const std::string button = m_Tools.Busy() ? m_Tools.Request().Label + "…" : "Console";
        if (ImGui::SmallButton(button.c_str())) {
            if (m_Tools.Busy()) m_Console.ShowLatestOperation();
            else m_Console.ShowMessages();
        }
        PropertyUI::Help(m_Tools.Busy() ? operation.c_str() : "Open Console history, including earlier attempts");
        ImGui::SameLine();
    }
    if(!RenderingRestartReason().empty()) {
        if(ImGui::SmallButton("Renderer restart pending")) { OpenProjectSettings(); m_ProjectCategory=3; }
        PropertyUI::Help(RenderingRestartReason().c_str());ImGui::SameLine();
    }
    ImGui::TextUnformatted(identity.c_str());
    if (ImGui::GetItemRectMax().x > ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
        PropertyUI::Help(identity.c_str());
    ImGui::EndChild();
}
} // namespace Hazel
