#include "UI/EditorIcons.h"
#include "UI/MaterialPreview.h"
#include "UI/CameraExposureUI.h"
#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Assets/AssetData.h"
#include "Hazel/Core/BuildIdentity.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Project/ProjectCreation.h"
#include "Hazel/Project/ProjectSerializer.h"
#include "Hazel/Project/ScriptSource.h"
#include "Hazel/Renderer/Renderer.h"
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "Hazel/Utils/Process.h"
#include "LoadingUI.h"
#include "EditorBrand.h"
#include "Hazel/Project/ApplicationImage.h"
#include "ScenePresentationCommand.h"
#include "UI/PropertyUI.h"
#include <ImGuizmo.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <limits>
#include <misc/cpp/imgui_stdlib.h>
#include <utility>
namespace Hazel
{
static std::filesystem::path Path(const std::string &value) { return std::filesystem::u8path(value); }
static void Browse(std::string &value, bool folder)
{
    PropertyUI::WrapButton("Browse");
    if (ImGui::Button("Browse"))
    {
        auto chosen = folder ? FileDialogs::SelectFolder() : FileDialogs::OpenFile("All files\0*\0");
        if (!chosen.empty())
            value = chosen;
    }
}
static void PathInput(const char *label, std::string &value, bool folder)
{
    PropertyUI::Row row(label, label);
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 5));
    ImGui::InputText("##path", &value);
    Browse(value, folder);
}
static bool SetupPathField(const char *label, std::string &value, const char *hint)
{
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    const float browseWidth = ImGui::CalcTextSize("Browse").x + ImGui::GetStyle().FramePadding.x * 2;
    const float space = ImGui::GetContentRegionAvail().x;
    const bool stack = space < ImGui::GetFontSize() * 18;
    ImGui::SetNextItemWidth(stack ? -1.f : space - browseWidth - ImGui::GetStyle().ItemSpacing.x);
    bool changed = ImGui::InputTextWithHint("##location", hint, &value);
    PropertyUI::Help(value.c_str());
    if (!stack) ImGui::SameLine();
    if (ImGui::Button("Browse"))
    {
        const auto selected = FileDialogs::SelectFolder();
        if (!selected.empty())
        {
            changed |= value != selected;
            value = selected;
        }
    }
    ImGui::PopID();
    return changed;
}
static void SetupWindow(const ImVec2 &size)
{
    const auto *viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_FirstUseEver, {.5f, .5f});
    ImGui::SetNextWindowSize({std::min(size.x, viewport->WorkSize.x), std::min(size.y, viewport->WorkSize.y)},
                             ImGuiCond_FirstUseEver);
}
static bool Portable(const std::string &value)
{
    auto path = Project::NormalizeAssetPath(Path(value)).lexically_normal();
    return !value.empty() && !path.is_absolute() && value.find(':') == std::string::npos &&
           *path.begin() != "..";
}
static bool Contained(const std::filesystem::path &root, const std::filesystem::path &path)
{
    std::error_code error;
    auto absolute = std::filesystem::weakly_canonical(path, error);
    if (error)
        return false;
    auto base = std::filesystem::weakly_canonical(root, error);
    if (error)
        return false;
    auto relative = absolute.lexically_relative(base);
    return !relative.empty() && *relative.begin() != "..";
}
// Roslyn emits file.cs(line,column): error CS… . Parse the transcript as
// data only. Reading the file and opening an editor are separate user actions.
AuthoringPanel::CompilerLocation AuthoringPanel::CompilerLocation::Parse(std::string_view message, std::string_view project)
{
    while (!message.empty()) {
        const auto end=message.find('\n');
        auto row=message.substr(0,end);
        message=end==std::string_view::npos ? std::string_view{} : message.substr(end+1);
        const auto start=row.find_first_not_of(" \t");
        if (start==std::string_view::npos) continue;
        row.remove_prefix(start);
        const auto pos=row.find(".cs(");
        if (pos==std::string_view::npos || pos>4096) continue;
        CompilerLocation result;
        const char* last=row.data()+row.size();
        auto part=std::from_chars(row.data()+pos+4,last,result.Line);
        if (part.ec!=std::errc{} || !result.Line || part.ptr==last || *part.ptr!=',') continue;
        part=std::from_chars(part.ptr+1,last,result.Column);
        if (part.ec!=std::errc{} || !result.Column) continue;
        const std::string_view tail(part.ptr,last-part.ptr);
        if (tail.substr(0,11)!="): error CS" && tail.substr(0,13)!="): warning CS") continue;
        result.File=row.substr(0,pos+3);
        // script_build compiles a short-lived copy under projects/<descriptor digest>.
        // Only map this project's source subtree. Read() still validates the live file.
        if (!project.empty() && result.File.find("compile-") != std::string::npos) {
            auto path = result.File;
            std::replace(path.begin(), path.end(), '\\', '/');
            const auto& build = BuildIdentity::Current();
            const auto key = AssetHash(Path(std::string(project)).make_preferred().u8string()).substr(0,16);
            const auto marker = "/projects/" + key + "/" + build.OutputName(build.ToolConfiguration()) + "/compile-";
            const auto prefix = path.find(marker);
            if (prefix != std::string::npos) {
                const auto stage = prefix + marker.size();
                const auto end = path.find('/', stage);
                constexpr std::string_view source = "/Scripts/Source/";
                if (end != std::string::npos && end > stage && path.compare(end, source.size(), source) == 0 &&
                    path.find("/../") == std::string::npos && path.find("/./") == std::string::npos)
                    result.File = path.substr(end + std::string_view("/Scripts/").size());
            }
        }
        return result;
    }
    return {};
}
std::filesystem::path AuthoringPanel::CompilerLocation::Read(const std::filesystem::path& assets,
                                                              std::string& text) const
{
    const auto file=Project::NormalizeAssetPath(Path(File));
    // Relative compiler paths use the directory containing HazelScripts.csproj.
    const auto relative=file.is_absolute() ? file.lexically_relative(assets) : "Scripts"/file;
    const auto source=Project::ResolveOwnedAsset(assets,relative);
    if (!Line || !Column || source.extension()!=".cs" ||
        source!=std::filesystem::weakly_canonical(assets)/relative.lexically_normal() ||
        !std::filesystem::is_regular_file(source) || std::filesystem::file_size(source)>4*1024*1024)
        throw std::runtime_error("Choose a project C# source file up to 4 MiB.");
    const auto bytes=FileDocument::Read(source);
    size_t start=0;
    for (unsigned i=1; i<Line; ++i) {
        const auto end=bytes.find('\n',start);
        if (end==std::string::npos) throw std::runtime_error("Source changed. Rebuild to refresh the location.");
        start=end+1;
    }
    const auto end=bytes.find_first_of("\r\n",start);
    size_t count=std::min(bytes.size(),end)-start;
    if (count>2048) {
        count=2048;
        while (count && (static_cast<unsigned char>(bytes[start+count])&0xc0)==0x80) --count;
        text=bytes.substr(start,count)+"…";
    } else text=bytes.substr(start,count);
    return source;
}
AuthoringPanel::AuthoringPanel(EditorLayer &editor) : m_Editor(editor), m_Console(editor.m_Console)
{
    m_Console.OpenHistory=[this]{OpenHistory();};
    m_Console.DocumentProblems=[this]{RecoveryControls();};
    m_Console.ScriptLink = [this](const ConsoleOperation& op, std::string_view message)
    {
        if (op.Generation!=m_ProjectGeneration || op.Project!=m_Editor.m_ProjectPath.generic_u8string() ||
            !Project::GetActive() || op.Label!="Build Scripts") return;
        const auto location=CompilerLocation::Parse(message,op.Project);
        if (!location.Line) return;
        const auto label=location.File+":"+std::to_string(location.Line)+":"+std::to_string(location.Column);
        ImGui::PushID(label.c_str());
        const auto source=[&](bool open) {
            try {
                const auto file=location.Read(Project::GetAssetDirectory(),m_SourceLine);
                if (open) OpenScript(file);
                else ImGui::OpenPopup("Compiler location");
            } catch (const std::exception& error) {
                m_Editor.ActionFailed(std::string("Cannot show script location. ")+error.what());
            }
        };
        if (ImGui::Button(("Show line "+std::to_string(location.Line)).c_str())) source(false);
        PropertyUI::Help(label.c_str());
        if (ImGui::BeginPopup("Compiler location")) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize()*26.f);
            ImGui::TextDisabled("%s",label.c_str());
            ImGui::TextUnformatted(m_SourceLine.empty() ? "(empty line)" : m_SourceLine.c_str());
            ImGui::PopTextWrapPos();
            if (ImGui::Button("Open script")) source(true);
            ImGui::SameLine();
            if (ImGui::Button("Copy location")) ImGui::SetClipboardText(label.c_str());
            ImGui::EndPopup();
        }
        ImGui::PopID();
    };
    m_Console.SetupOperationLink = [this](const ConsoleOperation &op)
    {
        const auto match = [&](const ToolReport &report)
        {
            return report.Operation == op.ID && report.Request.Generation == m_ProjectGeneration;
        };
        if (std::any_of(m_SetupHistory.begin(), m_SetupHistory.end(), match) &&
            ImGui::Button(op.Label == "Build Scripts" ? "Open build setup" : "Open Build Settings"))
            RecoverSetup(op.ID);
    };
    auto &hierarchy = m_Editor.m_SceneHierarchyPanel;
    hierarchy.BakeProbe = [this](Entity entity) { StartProbeBake(entity); };
    hierarchy.ProbeBakeStatus = [this] { return ProbeBakeStatus(); };
    hierarchy.CancelProbeBake = [this] { CancelProbeBake(); };
    m_Preferences = EditorPreferences::Load(m_PreferenceRecovery);
    m_Tools.SetConsole(editor.m_Console);
    m_Console.CaptureLevel=m_Preferences.ConsoleCapture;
    editor.m_Console->CaptureLevel=m_Preferences.ConsoleCapture;
    Log::SetObserverLevel(editor.m_Console.get(),static_cast<spdlog::level::level_enum>(m_Preferences.ConsoleCapture));
    m_Draft = m_Preferences;
    auto* gui=Application::Get().GetImGuiLayer();
    m_State=std::make_unique<EditorState>(gui->OwnsWorkspace(),gui->InstanceToken());
    const auto& session=m_State->Session;
    m_Console.Visible=(session.Panels&16)!=0;
    m_Console.Restore(session.Severities,session.Sources,session.ConsoleSearch,session.Follow);
    m_Editor.m_SceneHierarchyPanel.HierarchyVisible=(session.Panels&1)!=0;
    m_Editor.m_SceneHierarchyPanel.PropertiesVisible=(session.Panels&2)!=0;
    m_Editor.m_ShowStats=(session.Panels&8)!=0;
    m_Editor.m_Studio.Visible=(session.Panels&32)!=0;
    Application::Get().GetWindow().SetVSync(m_Preferences.VSync);
    if(!m_State->Diagnostic.empty())Notify(m_State->Diagnostic,spdlog::level::warn);
    ImGui::GetIO().FontGlobalScale = m_Preferences.UIScale*std::clamp(Application::Get().GetWindow().GetContentScale(),.75f,2.f);
    PropertyUI::ApplyEditorStyle();
    m_Editor.m_ShowPhysicsColliders = m_Preferences.ShowColliders;
    if (!m_PreferenceRecovery.empty())
        Notify(m_PreferenceRecovery,spdlog::level::warn);
}
ActionAvailability AuthoringPanel::Availability(EditorAction action) const
{
    if (m_RelocationNeedsReopen && action != EditorAction::Browse && action != EditorAction::ReplaceProject)
        return {"Reopen the project to finish loading relocated assets"};
    if (m_QueuedDocumentAction && action != EditorAction::Browse)
        return {"A workspace operation is queued"};
    const auto available=EditorActionAvailability({static_cast<EditorMode>(m_Editor.m_SceneState), m_Tools.Busy() || bool(m_ProbeBake),
                                     bool(Project::GetActive()), bool(m_Editor.m_EditorScene),
                                     m_Documents.Pending() && !m_ResolvingDocumentAction},
                                    action);
    if(available && (action==EditorAction::Play || action==EditorAction::Simulate)) {
        const auto& reason=RenderingRestartReason();
        if(!reason.empty())return {reason.c_str()};
    }
    return available;
}
bool AuthoringPanel::Require(EditorAction action)
{
    auto availability = Availability(action);
    return availability ? true : m_Editor.ActionFailed(availability.Reason);
}
void AuthoringPanel::MarkSceneSaved() {
    if(!m_Editor.m_EditorScene)return;
    m_SceneHistory.Bind(m_Editor.m_EditorScene->GetIdentity());
    ScenePublished(SceneText(), m_SceneHistory.Revision());
    m_Editor.m_SceneHierarchyPanel.BindHistory(&m_SceneHistory);
    m_Editor.m_SceneHierarchyPanel.BeforeStructure=[this]{m_Editor.m_UIEdit.Finish(true);m_Editor.m_HoveredEntity={};};
    m_PrefabInspector.BeforeStructure=[this]{m_Editor.m_UIEdit.Finish(true);m_Editor.m_HoveredEntity={};};
}
void AuthoringPanel::ScenePublished(std::string authored, uint64_t revision)
{
    if (m_BuildSettings.Review) m_BuildSettings.Stale = true;
    m_SceneHistory.MarkSaved(std::move(authored), revision);
    if (m_ConflictDocument == EditorDocument::Scene) m_ShowSaveConflict = false;
}
std::string AuthoringPanel::SceneText() const
{
    return SceneSerializer(m_Editor.m_EditorScene).CaptureAuthoredState();
}
void AuthoringPanel::RememberProject()
{
    m_Preferences.Remember(m_Editor.m_ProjectPath);
    if (!m_PreferenceRecovery.empty())
        return; // Keep malformed/future preferences until an explicit Apply and
                // Save.
    try
    {
        m_Preferences.Save();
    }
    catch (const std::exception &error)
    {
        m_Editor.ActionFailed(error.what());
    }
}
void AuthoringPanel::BindProject(const ProjectWorkspace* relocatedWorkspace)
{
    m_RestoreRelocatedAssets = relocatedWorkspace != nullptr;
    m_RelocationNeedsReopen = false;
    m_Editor.m_RetryCloseAfterStill = false;
    ++m_ProjectGeneration;
    m_Problems.clear();
    m_SetupAttempt={};
    m_Reimport={};
    m_BuildSettings = {};
    m_ShowExport = false;
    m_IconPreview = {};
    m_SplashPreview = {};
    m_IconPicker = {};
    m_SplashPicker = {};
    m_PinnedSetupOperation = 0;
    m_RepairInstructions = SetupOperation::None;
    if (!relocatedWorkspace)
    {
        m_UIBindings.Values=Project::GetActive()?Project::GetActive()->GetUIBindings():GameUI::UIBindings::Defaults();
        m_UIBindings.CancelCapture();
        m_RenderingDraft=Project::GetActive()?Project::GetActive()->GetRendererRequests():RuntimeRendererRequests{};
        m_RenderingAuthored=Project::GetActive()&&Project::GetActive()->GetConfig().Rendering.has_value();
    }
    if(!RenderingRestartReason().empty())Notify(RenderingRestartReason(),spdlog::level::info);
    auto availability = [this](EditorAction action) { return Availability(action); };
    m_Editor.m_SceneHierarchyPanel.Availability = availability;
    m_Editor.m_SceneHierarchyPanel.OpenSceneSettings = [this](int page) {
        m_ShowSceneSettings = true;
        m_SceneCategory = page;
        ImGui::SetWindowFocus("Scene Settings");
    };
    m_Editor.m_SceneHierarchyPanel.PathViewActive = [this] { return m_Editor.m_PathEnabled; };
    m_Editor.m_SceneHierarchyPanel.ViewShadowMaps = [this]() -> const ShadowMapOwners* {
        if (!m_Editor.m_EditorScene || m_Editor.m_SceneState != EditorLayer::SceneState::Edit ||
            m_Editor.m_PathEnabled || m_SceneHistory.Active() ||
            m_Editor.m_LightingRevision != m_SceneHistory.Revision()) return nullptr;
        const auto* view = m_Editor.m_PreviewID ? m_Editor.m_ShotView.get() : &m_Editor.m_RenderView;
        if (!view || view->ShadowMaps.Scene != m_Editor.m_EditorScene->RenderEpoch()) return nullptr;
        return &view->ShadowMaps;
    };
    m_Editor.m_SceneHierarchyPanel.CameraViewport = [this] {
        CameraProperties::Viewport info;
        info.Fitted = m_Editor.m_FittedExtent.x != 0;
        info.Gate = m_Editor.m_UIPreview;
        const auto extent = m_Editor.ViewportFramebufferExtent();
        if (extent.x && extent.y && m_Editor.m_Framebuffer)
            info.Output = m_Editor.m_Framebuffer->PresentationResolution().Output.Extent;
        const auto& view = m_Editor.m_ShotView ? *m_Editor.m_ShotView : m_Editor.m_RenderView;
        if (m_Editor.m_PathEnabled) info.Inactive = "Switch to Raster to preview camera effects.";
        else if (view.Debug != SurfaceView::Shaded || view.AmbientOcclusionView ||
                 view.LocalLightingView || view.ShadowView || view.TemporalDebug)
            info.Inactive = "Return to Lit and close rendering diagnostics to preview camera effects.";
        const bool edit = m_Editor.m_SceneState == EditorLayer::SceneState::Edit &&
                          !m_Editor.m_GameView && info.Output.x && info.Output.y;
        info.CanAlign = edit && !m_Editor.m_PreviewID;
        info.CanPick = edit && !m_Editor.m_PathEnabled && !m_Editor.m_BeforePilot && !m_Editor.m_Studio.Busy();
        return info;
    };
    m_Editor.m_SceneHierarchyPanel.SetViewportGate = [this](int gate) {
        if (gate >= 0 && gate <= 6) m_Editor.m_UIPreview = gate;
    };
    m_Editor.m_SceneHierarchyPanel.AlignCamera = [this](Entity e) {
        auto& panel = m_Editor.m_SceneHierarchyPanel;
        if (e.BelongsTo(m_Editor.m_EditorScene.get()) && panel.GetSelectedEntity() == e &&
            panel.CameraViewport().CanAlign && m_Editor.WriteCamera(e.GetUUID()))
            Notify("Pose aligned · lens unchanged", spdlog::level::info);
    };
    m_Editor.m_SceneHierarchyPanel.PickCameraFocus = [this](Entity e) {
        auto& panel = m_Editor.m_SceneHierarchyPanel;
        if (!e.BelongsTo(m_Editor.m_EditorScene.get()) || panel.GetSelectedEntity() != e ||
            !panel.CameraViewport().CanPick || !e.HasComponent<CameraComponent>()) return;
        const auto& c = e.GetComponent<CameraComponent>();
        if (c.Camera.GetProjectionType() != SceneCamera::ProjectionType::Perspective ||
            c.DepthOfField.TrackedSubject || c.LensEffects.Distortion != 0) return;
        if (!m_Editor.m_PreviewID && m_Editor.ArmInsetFocus(e)) return;
        m_Editor.InspectCamera(e.GetUUID(), false);
        m_Editor.m_PickingFocus = true;
    };
    m_PrefabInspector.Availability = availability;
    m_PrefabInspector.EditOperation = EditorAction::EditAsset;
    if (m_Editor.m_ContentBrowserPanel)
    {
        m_Editor.m_ContentBrowserPanel->Availability = availability;
        m_Editor.m_ContentBrowserPanel->RequestRelocation = [this](const auto& from, const auto& to) {
            RequestAssetRelocation(from, to);
        };
    }
    m_Editor.m_SceneHierarchyPanel.OpenAsset = [this](const auto &path) { SelectAsset(path); };
    m_PrefabInspector.OpenAsset = m_Editor.m_SceneHierarchyPanel.OpenAsset;
    m_Editor.m_SceneHierarchyPanel.RevealAsset = [this](const auto &path) {
        if (m_Editor.m_ContentBrowserPanel)
            m_Editor.m_ContentBrowserPanel->Reveal(path);
    };
    m_SkeletalGraph.RevealAsset = m_Editor.m_SceneHierarchyPanel.RevealAsset;
    m_PrefabInspector.RevealAsset = m_Editor.m_SceneHierarchyPanel.RevealAsset;
    m_Editor.m_SceneHierarchyPanel.HasMaterialDraft=[this](const auto& reference) {
        return m_Materials.Dirty() && std::filesystem::u8path(m_Materials.Name())==reference;
    };
    m_PrefabInspector.HasMaterialDraft=m_Editor.m_SceneHierarchyPanel.HasMaterialDraft;
    if (m_Editor.m_ContentBrowserPanel)
        m_Editor.m_ContentBrowserPanel->SelectAsset = [this](auto &path) { SelectAsset(path); };
    if (Project::GetActive())
        m_Sprites.Bind(Project::GetActive()->GetAssets());
    m_SpriteGraph.Bind(Project::GetActive() ? Project::GetActive()->GetAssets() : nullptr);
    m_SkeletalGraph.Close();
    m_SkeletalGraph.RequestSave = [this] {
        m_ActiveDocument = EditorDocument::SkeletalGraph;
        SaveActive();
    };
    m_SkeletalGraph.ReportConflict = [this](const PublicationError& error) { ShowAnimationConflict(error); };
    m_SkeletalGraph.SelectSceneControl = [this](uint64_t id) {
        auto scene = m_Editor.m_ActiveScene;
        if (scene && scene->IsEntityValid(id)) m_Editor.m_SceneHierarchyPanel.SetSelectedEntity(scene->GetEntityByUUID(id));
    };
    m_SkeletalGraph.BindActor = [this](uint64_t id) {
        if (!Require(EditorAction::EditScene)) return;
        auto& hierarchy = m_Editor.m_SceneHierarchyPanel;
        hierarchy.Structural("Bind animation graph",[&] {
            auto scene = hierarchy.AuthoringScene();
            if (!scene || !scene->IsEntityValid(id)) return false;
            auto actor = scene->GetEntityByUUID(id);
            if (!actor.HasComponent<MeshRendererComponent>()) return false;
            actor.GetComponent<MeshRendererComponent>().SkeletalGraph = m_SkeletalGraph.Reference();
            return true;
        });
    };
    m_SkeletalGraph.RequestClose = [this] {
        Guard(OperationIntent::CloseSkeletalGraph, [this] {
            m_SkeletalGraph.Close();
            m_ActiveDocument = EditorDocument::Scene;
            return true;
        });
    };
    m_SpriteGraph.ReportError = [this](const auto& message) { m_Editor.ActionFailed(message); };
    m_SpriteGraph.OpenAsset = [this](const auto& path) { SelectAsset(path); };
    m_SpriteGraph.RequestSave = [this] {
        m_ActiveDocument = EditorDocument::SpriteGraph;
        SaveActive(false);
    };
    m_SpriteGraph.RequestClose = [this] {
        Guard(OperationIntent::CloseSpriteGraph, [this] {
            m_SpriteGraph.Close();
            if (m_ActiveDocument == EditorDocument::SpriteGraph) m_ActiveDocument = EditorDocument::Scene;
            return true;
        });
    };
    m_SpriteGraph.RequestCreate = [this](const auto& reference) {
        if (!Require(EditorAction::EditAsset)) return;
        Guard(OperationIntent::OpenSpriteGraph, [this, reference] {
            if (!Require(EditorAction::EditAsset)) return false;
            m_SpriteGraph.Create(reference);
            m_ActiveDocument = EditorDocument::SpriteGraph;
            if (m_Editor.m_ContentBrowserPanel)
                m_Editor.m_ContentBrowserPanel->Reveal(Project::GetAssetDirectory() / reference);
            return true;
        });
    };
    m_SpriteGraph.Assign = [this](const auto& reference) {
        const auto target = AssignmentTarget();
        try {
            if (!ResolveTarget(target)) return;
            Project::GetActive()->GetAssets()->Graph(reference);
            auto& hierarchy = m_Editor.m_SceneHierarchyPanel;
            if (hierarchy.Structural("Assign sprite graph", [&] {
                if (!ResolveTarget(target)) return false;
                auto edited = hierarchy.AuthoringScene()->GetEntityByUUID(target.Entity);
                if (!edited) return false;
                if (!edited.HasComponent<SpriteRendererComponent>()) edited.AddComponent<SpriteRendererComponent>();
                if (!edited.HasComponent<SpriteAnimationComponent>()) edited.AddComponent<SpriteAnimationComponent>();
                auto& animation = edited.GetComponent<SpriteAnimationComponent>();
                animation.Graph = reference;
                animation.ResetRuntime();
                return true;
            })) m_Editor.m_ActionError.clear();
        } catch (const std::exception& error) {
            m_Editor.ActionFailed(error.what());
        }
    };
    if (m_Editor.m_ContentBrowserPanel)
    {
        m_Editor.m_ContentBrowserPanel->CreateSkeletalGraph = [this](const auto &folder) {
            if (!Require(EditorAction::EditAsset)) return;
            auto target = m_Editor.m_SceneHierarchyPanel.GetSelectedEntity();
            if (!target || !target.HasComponent<MeshRendererComponent>())
            {
                m_Editor.ActionFailed("Expand the imported prefab and select its skinned Mesh Renderer. Then use Create > Skeletal Graph.");
                return;
            }
            const auto assets = Project::GetActive()->GetAssets();
            auto reference = (folder / "Animation.hskgraph").lexically_normal();
            for (unsigned number = 2; std::filesystem::exists(assets->Root()/reference); ++number)
                reference = folder/("Animation "+std::to_string(number)+".hskgraph");
            const auto mesh = target.GetComponent<MeshRendererComponent>().Mesh;
            Guard(OperationIntent::OpenSkeletalGraph, [this, assets, reference, mesh] {
                const auto resource = assets->Mesh(mesh);
                if (!resource.Accepted) throw std::runtime_error(resource.Error);
                m_SkeletalGraph.Create(assets, reference, *resource.Accepted);
                m_ActiveDocument = EditorDocument::SkeletalGraph;
                m_DocumentFocus = EditorDocument::SkeletalGraph;
                if (m_Editor.m_ContentBrowserPanel)
                    m_Editor.m_ContentBrowserPanel->Reveal(assets->Root() / reference);
                return true;
            });
        };
        m_Editor.m_ContentBrowserPanel->CreateSpriteGraph = [this](const auto& folder) {
            if (Require(EditorAction::EditAsset)) m_SpriteGraph.BeginCreate(folder);
        };
    }
    m_Fonts.Bind(Project::GetActive()?Project::GetActive()->GetAssets():nullptr);
    m_Fonts.Availability=availability;
    m_Fonts.GuardPending=[this]{return m_Documents.Pending();};
    m_Fonts.ReportError=[this](const std::string& error){
        m_Editor.ActionFailed(error);
        if(m_Fonts.HasDocument() && Project::GetActive()) {
            const auto file=std::filesystem::weakly_canonical(Project::GetAssetDirectory()/std::filesystem::u8path(m_Fonts.Name()));
            if(error.find("Document changed on disk: "+file.generic_u8string())!=std::string::npos) {
                m_ShowSaveConflict=true;m_ConflictDocument=EditorDocument::FontFamily;m_ConflictIdentity=m_Fonts.Identity();
            }
        }
    };
    m_Fonts.AssetsChanged=[this]{if(m_Editor.m_ContentBrowserPanel)m_Editor.m_ContentBrowserPanel->Refresh();};
    m_Fonts.ReplaceDocument=[this](std::function<bool()> action){Guard(OperationIntent::OpenFontFamily,std::move(action));};
    m_Fonts.RequestClose=[this]{Guard(OperationIntent::CloseFontFamily,[this]{m_Fonts.Close();if(m_ActiveDocument==EditorDocument::FontFamily)m_ActiveDocument=EditorDocument::Scene;return true;});};
    if(m_Editor.m_ContentBrowserPanel)m_Editor.m_ContentBrowserPanel->CreateFontFamily=[this](const auto& folder){if(Require(EditorAction::EditAsset))m_Fonts.BeginCreate(folder);};
    MaterialPreview::Bind(Project::GetActive()?Project::GetActive()->GetAssets():nullptr);
    m_Materials.Bind(Project::GetActive()?Project::GetActive()->GetAssets():nullptr);
    m_Materials.Availability=availability;
    m_Materials.GuardPending=[this]{return m_Documents.Pending();};
    m_Materials.ReportError=[this](const std::string& error){m_Editor.ActionFailed(error);if(m_Materials.HasDocument()&&error.find("changed on disk")!=std::string::npos){m_ShowSaveConflict=true;m_ConflictDocument=EditorDocument::Material;m_ConflictIdentity=m_Materials.Identity();}};
    m_Materials.AssetsChanged=[this]{if(m_Editor.m_ContentBrowserPanel)m_Editor.m_ContentBrowserPanel->Refresh();};
    m_Materials.ReplaceDocument=[this](std::function<bool()> action){Guard(OperationIntent::OpenMaterial,std::move(action));};
    m_Materials.RequestClose=[this]{Guard(OperationIntent::CloseMaterial,[this]{m_Materials.Close();if(m_ActiveDocument==EditorDocument::Material)m_ActiveDocument=EditorDocument::Scene;return true;});};
    m_Environments.Bind(Project::GetActive()?Project::GetActive()->GetAssets():nullptr);
    m_Environments.Availability=availability;
    m_Environments.GuardPending=[this]{return m_Documents.Pending();};
    m_Environments.ReportError=[this](const std::string& error){m_Editor.ActionFailed(error);if(m_Environments.HasDocument()&&error.find("changed on disk")!=std::string::npos){m_ShowSaveConflict=true;m_ConflictDocument=EditorDocument::Environment;m_ConflictIdentity=m_Environments.Identity();}};
    m_Environments.AssetsChanged=[this]{if(m_Editor.m_ContentBrowserPanel)m_Editor.m_ContentBrowserPanel->Refresh();};
    m_Environments.ReplaceDocument=[this](std::function<bool()> action){Guard(OperationIntent::OpenEnvironment,std::move(action));};
    m_Environments.RequestClose=[this]{Guard(OperationIntent::CloseEnvironment,[this]{m_Environments.Close();if(m_ActiveDocument==EditorDocument::Environment)m_ActiveDocument=EditorDocument::Scene;return true;});};
    m_Environments.DaylightLinked=[this] {
        return m_Editor.m_EditorScene && m_Editor.m_EditorScene->Presentation().Daylight.Linked;
    };
    m_Environments.Apply=[this](const std::filesystem::path& reference,bool sky,bool lighting) {
        if (!Require(EditorAction::EditScene) || !m_Editor.m_EditorScene) return false;
        auto& scene = *m_Editor.m_EditorScene;
        auto settings = scene.Presentation();
        settings.SceneReferred = true;
        // Applying an HDRI changes the active source in the same undo step.
        // Keep the linked settings available if the author switches back.
        settings.Daylight.Linked = false;
        settings.Environment.Asset = reference;
        settings.Environment.Background = sky;
        settings.Environment.Lighting = lighting;
        PrepareSave();
        if (!m_SceneHistory.Execute(scene,CreateScope<ScenePresentationCommand>(scene,settings)))
            return m_Editor.ActionFailed(m_SceneHistory.TakeDiagnostic());
        m_ActiveDocument = EditorDocument::Scene;
        Notify("Environment applied. Save the scene to keep this assignment.");
        return true;
    };
    m_Environments.OpenOperation=[this]{
        if (m_Tools.Busy()) m_Console.ShowLatestOperation();
        else if (m_Environments.PreparationOperation) m_Console.ShowOperation(m_Environments.PreparationOperation);
    };
    m_Environments.OperationStatus=[this] {
        auto ops = m_Editor.m_Console->Operations();
        for (const auto& op : ops)
            if (op.Outcome == ToolOutcome::Running && op.Generation == m_ProjectGeneration)
            {
                auto elapsed = std::chrono::steady_clock::now()-op.ClockStart;
                return op.Stage + "  " + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(elapsed).count()) + " s";
            }
        return std::string("Starting preparation");
    };
    if (m_Editor.m_ContentBrowserPanel)
        m_Editor.m_ContentBrowserPanel->ImportEnvironment = [this](const auto& folder) {
            if (Require(EditorAction::EditAsset)) m_Environments.BeginCreate(folder,false,{},true);
        };
    m_Environments.Prepare=[this](const auto &r){PrepareEnvironment(r);};
    m_Environments.Busy=[this]{
        return m_Tools.Busy() && m_Environments.HasDocument() &&
            m_Tools.Request().Artifact==Project::GetAssetDirectory()/std::filesystem::u8path(m_Environments.Name());
    };m_Environments.Cancel=[this]{m_Tools.Cancel();};

    m_ShowImport=m_ShowMesh=false;m_MeshReference.clear();m_ImportError.clear();m_Metadata.reset();m_MetadataAccepted.reset();m_MetadataError.clear();m_MetadataReference.clear();m_MetadataEpoch=0;
    if(m_Editor.m_ContentBrowserPanel){m_Editor.m_ContentBrowserPanel->CreateEnvironment=[this](const auto& folder){if(Require(EditorAction::EditAsset))m_Environments.BeginCreate(folder);};m_Editor.m_ContentBrowserPanel->CreateMaterial=[this](const auto& folder){if(Require(EditorAction::EditAsset))m_Materials.BeginCreate(folder);};m_Editor.m_ContentBrowserPanel->ImportGLB=[this](const auto& folder){BeginImport(folder);};}
    m_Styles.Bind(Project::GetActive()?Project::GetActive()->GetAssets():nullptr);
    m_Styles.Availability=availability;
    m_Styles.GuardPending=[this]{return m_Documents.Pending();};
    m_Styles.ReportError=[this](const std::string& error){
        m_Editor.ActionFailed(error);
        if(m_Styles.HasDocument() && Project::GetActive()) {
            const auto file=std::filesystem::weakly_canonical(Project::GetAssetDirectory()/std::filesystem::u8path(m_Styles.Name()));
            if(error.find("Document changed on disk: "+file.generic_u8string())!=std::string::npos) {
                m_ShowSaveConflict=true;m_ConflictDocument=EditorDocument::UIStyle;m_ConflictIdentity=m_Styles.Identity();
            }
        }
    };
    m_Styles.AssetsChanged=[this]{if(m_Editor.m_ContentBrowserPanel)m_Editor.m_ContentBrowserPanel->Refresh();};
    m_Styles.ReplaceDocument=[this](std::function<bool()> action){Guard(OperationIntent::OpenUIStyle,std::move(action));};
    m_Styles.RequestClose=[this]{Guard(OperationIntent::CloseUIStyle,[this]{m_Styles.Close();if(m_ActiveDocument==EditorDocument::UIStyle)m_ActiveDocument=EditorDocument::Scene;return true;});};
    if(m_Editor.m_ContentBrowserPanel)m_Editor.m_ContentBrowserPanel->CreateUIStyle=[this](const auto& folder){if(Require(EditorAction::EditAsset))m_Styles.BeginCreate(folder);};
    m_Sprites.ReportError = [this](const std::string &error) { m_Editor.ActionFailed(error); };
    m_Sprites.Availability = availability;
    m_Sprites.AssetsChanged = [this]
    {
        if (m_Editor.m_ContentBrowserPanel)
            m_Editor.m_ContentBrowserPanel->Refresh();
    };
    m_Sprites.CaptureTarget = [this] { return AssignmentTarget(); };
    m_Sprites.TargetName = [this](SceneTarget target)
    {
        const auto &scene = m_Editor.m_EditorScene;
        if (!scene || scene->GetIdentity() != target.Scene || !target.Lifetime ||
            scene->GetAuthoringLifetime(target.Entity) != target.Lifetime)
            return std::string{};
        auto entity = scene->GetEntityByUUID(target.Entity);
        return entity ? entity.GetName() : std::string{};
    };
    m_Sprites.RequestClose = [this]
    {
        Guard(OperationIntent::CloseSheet,
              [this]
              {
                  m_Sprites.Close();
                  if (m_ActiveDocument == EditorDocument::Sheet)
                      m_ActiveDocument = EditorDocument::Scene;
                  m_ProjectChoicesLoaded = false;
                  return true;
              });
    };
    if (m_Editor.m_ContentBrowserPanel)
        m_Editor.m_ContentBrowserPanel->CreateSpriteSheet = [this](const auto &path)
        {
            if (Require(EditorAction::EditAsset))
                m_Sprites.BeginCreate(path);
        };
    if (m_Editor.m_ContentBrowserPanel)
        m_Editor.m_ContentBrowserPanel->ImportTexture = [this](bool sheet)
        {
            if (Require(EditorAction::EditAsset))
                m_Sprites.BeginImport(m_Editor.m_ContentBrowserPanel->Folder(),sheet);
        };
    if (m_Editor.m_ContentBrowserPanel)
        m_Editor.m_ContentBrowserPanel->ReimportTexture = [this](const auto& reference) {
            if (Require(EditorAction::EditAsset)) m_Sprites.BeginImport({},false,reference);
        };
    m_Sprites.ImportImage=[this](const auto& source, const auto& destination, const std::string& expected,
                                 const std::string& sourceHash) {
        if (!Require(EditorAction::StartTool) || !Require(EditorAction::EditAsset)) return false;
        try
        {
            AssetPath(destination);
            m_Editor.m_ProjectFile.Check();
            ToolRequest request;
            request.Generation=m_ProjectGeneration;
            request.Project=m_Editor.m_ProjectPath;
            request.NativeExecutable=ProjectTools::ImportTool();
            request.Completion=ToolCompletion::PublishTexture;
            request.Label=expected.empty() ? "Import image" : "Reimport image";
            request.Artifact=Project::ResolveOwnedAsset(Project::GetAssetDirectory(),destination);
            request.Arguments={"import-image",request.Project.generic_u8string(),source.generic_u8string(),
                               destination.generic_u8string()};
            if (!expected.empty()) request.Arguments.insert(request.Arguments.end(), {"--replace-hash", expected});
            if (!sourceHash.empty()) request.Arguments.insert(request.Arguments.end(), {"--source-hash", sourceHash});
            return m_Tools.Start(std::move(request));
        }
        catch (const std::exception& error) { return m_Editor.ActionFailed(error.what()); }
    };
    m_Sprites.CancelImage=[this]{m_Tools.Cancel();};
    m_Sprites.OpenImageOperation=[this]{m_Console.ShowLatestOperation();};
    m_Sprites.ImageStatus=m_Environments.OperationStatus;
    m_Sprites.RevealPublished = [this](const auto& reference) {
        if (m_Editor.m_ContentBrowserPanel)
            m_Editor.m_ContentBrowserPanel->Reveal(Project::GetAssetDirectory()/reference);
    };
    m_Sprites.ReplaceDocument = [this](std::function<bool()> action)
    { Guard(OperationIntent::OpenSheet, std::move(action)); };
    m_Sprites.GuardPending = [this] { return m_Documents.Pending(); };
    m_Sprites.AssignSprite = [this](SpriteReference reference, SceneTarget target)
    {
        try
        {
            auto entity = ResolveTarget(target);
            if (!entity)
                return false;
            Project::GetActive()->GetAssets()->Resolve(reference);
            entity = ResolveTarget(target);
            if (!entity)
                return false;
            if (!entity.HasComponent<SpriteRendererComponent>())
                entity.AddComponent<SpriteRendererComponent>();
            if (entity.HasComponent<UIRectComponent>() || entity.HasComponent<UICanvasComponent>())
            {
                CancelEdits();
                auto before=UIEditValues::Capture(entity),next=before;
                next.Image->Source=reference;
                UIInspectorEditing edit;PropertyUI::EditActivity immediate;
                immediate.Changed=immediate.Committed=true;
                if(!edit.Edit(*m_Editor.m_EditorScene,&m_SceneHistory,entity.GetUUID(),
                              "Assign UI sprite",before,std::move(next),immediate,0))
                    return m_Editor.ActionFailed(edit.Error());
            }
            else entity.GetComponent<SpriteRendererComponent>().Source = reference;
            m_Editor.m_ActionError.clear();
            return true;
        }
        catch (const std::exception &error)
        {
            return m_Editor.ActionFailed(error.what());
        }
    };
    m_Sprites.AssignClip = [this](AnimationReference reference, SceneTarget target)
    {
        try
        {
            auto entity = ResolveTarget(target);
            if (!entity)
                return false;
            Project::GetActive()->GetAssets()->Clip(reference);
            entity = ResolveTarget(target);
            if (!entity)
                return false;
            auto &hierarchy = m_Editor.m_SceneHierarchyPanel;
            const bool applied = hierarchy.Structural("Assign sprite clip", [&]
            {
                if (!ResolveTarget(target))
                    return false;
                auto edited = hierarchy.AuthoringScene()->GetEntityByUUID(target.Entity);
                if (!edited)
                    return false;
                if (!edited.HasComponent<SpriteRendererComponent>())
                    edited.AddComponent<SpriteRendererComponent>();
                if (!edited.HasComponent<SpriteAnimationComponent>())
                    edited.AddComponent<SpriteAnimationComponent>();
                auto &animation = edited.GetComponent<SpriteAnimationComponent>();
                animation.DefaultClip = reference;
                animation.ResetRuntime();
                return true;
            });
            if (applied)
                m_Editor.m_ActionError.clear();
            return applied;
        }
        catch (const std::exception &error)
        {
            return m_Editor.ActionFailed(error.what());
        }
    };
    m_Editor.m_SceneHierarchyPanel.ReportError = [this](const std::string &error)
    { m_Editor.ActionFailed(error); };
    m_Editor.m_SceneHierarchyPanel.CreatePrefab = [this](auto entity) { CreatePrefab(entity); };
    m_Editor.m_SceneHierarchyPanel.EditScript = [this](auto &name)
    {
        try
        {
            OpenScript(ScriptSource::Find(Project::GetAssetDirectory(), name));
        }
        catch (const std::exception &error)
        {
            m_Editor.ActionFailed(error.what());
        }
    };
    m_ShowSaveConflict=false;
    m_PrefabFile={};
    m_PrefabInspector.SetContext(nullptr);
    m_PrefabScene.reset();
    m_PrefabPreview.reset();
    m_PrefabOutput.reset();
    m_PrefabHistory.Bind(0);
    m_ShowPrefab = false;
    m_CreatePrefab = false;
    m_PrefabSourceID = m_PrefabSourceScene = 0;
    m_ActiveDocument = EditorDocument::Scene;
    m_DocumentFocus.reset();
    if (m_ShowProject && !relocatedWorkspace) OpenProjectSettings();
    MarkSceneSaved();
    RememberProject();
    if(!m_MissingProject.empty()){m_PreviousWorkspace=m_MissingProject;m_MissingProject.clear();}
    m_Editor.m_GameView=false;
    m_WorkspaceProject=m_Editor.m_ProjectPath;
    m_Workspace=relocatedWorkspace ? *relocatedWorkspace : m_State->LoadWorkspace(m_WorkspaceProject);
    if(!m_Workspace.HasNavigation)m_Workspace.Navigation=Project::GetActive()->GetConfig().SceneDefaults.Navigation;
    if(m_Workspace.Scene.empty() && !m_Editor.m_EditorScenePath.empty())SceneOpened();
    if(m_Editor.m_ContentBrowserPanel)m_Editor.m_ContentBrowserPanel->Visible=(m_State->Session.Panels&4)!=0;
    RestoreWorkspace(false);
    m_State->Session.LastProject=m_WorkspaceProject.generic_u8string();
    try{m_State->SaveSession();}catch(const std::exception& error){m_PersistenceError=error.what();Notify(m_PersistenceError,spdlog::level::warn);}
}
void AuthoringPanel::Notify(const std::string &message, spdlog::level::level_enum level)
{
    Log::GetClientLogger()->log(spdlog::source_loc{"Authoring", 0, ""}, level, "{}", message);
}
void AuthoringPanel::DrawAnimationOverlay(glm::vec2 origin,glm::vec2 size)
{
    if (!m_SkeletalGraph.ShowsSceneRig()) return;
    const auto scene = m_Editor.m_ActiveScene;
    if (!scene) return;
    auto rig = m_SkeletalGraph.InspectActor(scene.get(), m_Editor.m_SceneHierarchyPanel.GetSelectedEntity());
    if (!rig) return;
    auto vp = m_Editor.m_NavigationCamera.GetProjection() * m_Editor.m_NavigationCamera.GetViewMatrix();
    if (m_Editor.m_SceneState == EditorLayer::SceneState::Play)
    {
        auto camera = scene->GetPrimaryCameraEntity();
        if (!camera) return;
        vp = camera.GetComponent<CameraComponent>().Camera.GetProjection() * glm::inverse(scene->GetRenderWorldTransform(camera));
    }
    m_SkeletalGraph.DrawSceneRig(*scene,rig,vp,origin,size);
}

void AuthoringPanel::Tick(double timestep)
{
    if(m_RestoreAssetsPending && !m_Documents.Pending() && !m_Tools.Busy())RestoreWorkspace(false);
    AdvanceProbeBake();
    m_Sprites.Tick(timestep);
    m_SpriteGraph.Tick(timestep);
    if (m_Editor.m_SceneState == EditorLayer::SceneState::Edit) m_SkeletalGraph.Tick(timestep);
    m_StateClock+=std::isfinite(timestep)?std::clamp(timestep,0.,1.):0.;
    if(m_StateClock-m_StatePolled<.5)return;
    m_StatePolled=m_StateClock;
    CaptureWorkspace();
    const auto snapshot=EditorState::Encode(m_State->Session)+EditorState::Encode(m_Workspace);
    if(snapshot!=m_PendingState){m_PendingState=snapshot;m_StateChanged=m_StateClock;}
    else if(snapshot!=m_WrittenState && m_StateClock-m_StateChanged>=1){FlushWorkspace();m_WrittenState=snapshot;}
    const float scale=m_Preferences.UIScale*std::clamp(Application::Get().GetWindow().GetContentScale(),.75f,2.f);
    if (ImGui::GetIO().FontGlobalScale!=scale) {
        ImGui::GetIO().FontGlobalScale=scale;
        PropertyUI::ApplyEditorStyle();
    }
}
void AuthoringPanel::PollTools()
{
    if (m_QueuedDocumentAction)
    {
        auto action = std::exchange(m_QueuedDocumentAction, {});
        action();
    }
    m_Editor.m_Console->Pump();
    const ToolOwner owner{m_ProjectGeneration, m_Editor.m_ProjectPath};
    if (m_Tools.Collect(m_Report, &owner)) ApplyToolResult();
}

void AuthoringPanel::ApplyToolResult()
{
    if ((m_Report.Request.Setup != SetupOperation::None &&
         (m_Report.Operation != m_SetupAttempt.Operation || m_Report.Request.Generation!=m_ProjectGeneration ||
          m_Report.Request.Project!=m_Editor.m_ProjectPath)) ||
        (m_Report.Request.Completion==ToolCompletion::ReloadScripts &&
         m_SetupAttempt.Scene!=(m_Editor.m_EditorScene ? m_Editor.m_EditorScene->GetIdentity() : 0)) ||
        (!m_Report.Request.Arguments.empty() && m_Report.Request.Arguments.front()=="reimport-glb" &&
         !OwnsReimport())) {
        // Never activate, reveal, refresh or retire findings on behalf of a stale operation.
        m_Report.Success=false;
        m_Report.Outcome=ToolOutcome::Superseded;
    }
    if (m_Report.Request.Completion == ToolCompletion::PublishTexture && m_Report.Outcome != ToolOutcome::Superseded)
    {
        // A cancelled or failed tool may already have installed the image.
        // Expire previews even if its final verification did not reach us.
        if (Project::GetActive()) Project::GetActive()->GetAssets()->InvalidateTextures();
        m_Sprites.FinishImageImport(m_Report.Success,m_Report.Output);
    }
    if (m_Report.Request.Completion == ToolCompletion::ApplyReflectionBake && !m_Report.Success)
        FinishProbeBake(false);
    if (m_Editor.m_ContentBrowserPanel && m_Report.Outcome != ToolOutcome::Superseded &&
        m_Report.Request.Completion == ToolCompletion::RefreshImportedAssets)
    {
        const auto& args = m_Report.Request.Arguments;
        const auto& artifact = m_Report.Request.Artifact;
        const std::string status = m_Report.Success ? "" :
            m_Report.Outcome == ToolOutcome::Cancelled ? "Import cancelled" :
            m_Report.Outcome == ToolOutcome::TimedOut ? "Preparation timed out" : "Import failed";
        auto& browser = *m_Editor.m_ContentBrowserPanel;
        if (args.size() >= 3 && (args.front()=="import-glb" || args.front()=="import-gltf"))
            browser.SetImportStatus(Path(args[2]),status);
        try
        {
            if (artifact.extension()==".henv")
            {
                browser.SetImportStatus(artifact,status);
                if (m_Environments.HasDocument() && artifact == Project::GetAssetDirectory()/std::filesystem::u8path(m_Environments.Name()))
                {
                    m_Environments.LastPreparation=status;
                    m_Environments.PreparationOperation=m_Report.Operation;
                }
                browser.SetImportStatus(Project::GetAssetDirectory()/ReadEnvironment(artifact).Image,status);
            }
            else if (args.size() >= 3 && args.front()=="reimport-glb")
                browser.SetImportStatus(Project::GetAssetDirectory()/ReadImport(artifact).Prefab,status);
        }
        catch (const std::exception& e) { HZ_CORE_WARN("Import status unavailable: {}",e.what()); }
    }
    if (m_Report.Success)
    {
        try
        {
            if(!m_Report.Request.Arguments.empty() && (m_Report.Request.Arguments[0]=="script-build" || m_Report.Request.Arguments[0]=="editor-export"))
                m_Editor.m_ProjectFile.Check();
            if (m_Report.Request.Completion == ToolCompletion::ReloadScripts) {
                m_Report.Stage = "Reloading project scripts";
                m_Editor.m_Console->Stage(m_Report.Operation, m_Report.Stage);
                if (m_Report.Request.Artifact != Project::ResolveOwnedAsset(Project::GetAssetDirectory(),
                        Project::GetActive()->GetConfig().ScriptModulePath))
                    throw std::runtime_error("The game module location changed. Retry Build Scripts.");
                ScriptEngine::ActivateBuild(m_Report.Request.StagedModule, m_Editor.m_EditorScene);
                m_Editor.m_ActionError.clear();
            }
            else if (m_Report.Request.Completion == ToolCompletion::ApplyReflectionBake)
                FinishProbeBake(true);
            else if(m_Report.Request.Completion==ToolCompletion::RefreshImportedAssets){
                if (OwnsReimport()) {
                    const auto accepted=ReadImport(Project::ResolveOwnedAsset(Project::GetAssetDirectory(),m_Reimport.Reference));
                    if (accepted.ID!=m_Reimport.ID)
                        throw std::runtime_error("Import identity changed. Refresh the Content Browser and check the manifest.");
                }
                if(Project::GetActive())Project::GetActive()->GetAssets()->Refresh();
                if (m_Editor.m_ContentBrowserPanel)
                {
                    auto result = m_Report.Request.Artifact;
                    if (result.extension() == ".himport")
                        result = Project::ResolveOwnedAsset(Project::GetAssetDirectory(), ReadImport(result).Prefab);
                    m_Editor.m_ContentBrowserPanel->Reveal(result);
                }
                m_ImportError.clear();m_ShowImport=false;
            }

        }
        catch (const std::exception &error)
        {
            m_Report.Success = false;
            m_Report.Outcome = ToolOutcome::Failed;
            m_Report.ActivationFailed = m_Report.Request.Completion == ToolCompletion::ReloadScripts;
            m_Report.Output += m_Report.ActivationFailed ? "\nBuild finished · activation failed: " :
                                                          "\nEditor follow-up failed: ";
            m_Report.Output += error.what();
            m_Editor.ActionFailed(error.what());
        }
    }
    // Publish just once, after the editor consumed the candidate. Keep the
    // compiler exit code even when the editor rejected the new assembly.
    m_Tools.Finish(m_Report);
    if (m_Report.Request.Completion == ToolCompletion::ReloadScripts && m_Report.ExitCode == 0 &&
        !m_Report.Request.StagedModule.empty() && m_Report.Request.StagedModule.parent_path() == m_Report.Request.Cache) {
        std::error_code error;
        std::filesystem::remove(m_Report.Request.StagedModule, error);
        if (error) HZ_CORE_WARN("Cannot retire staged game module: {}", error.message());
    }
    if (m_Report.Request.Setup != SetupOperation::None && m_Report.Outcome != ToolOutcome::Superseded)
    {
        const auto &request = m_Report.Request;
        if (request.Review != ReviewAction::None && m_Report.Success)
        {
            auto &settings = m_BuildSettings;
            settings.Review = std::move(m_Report.Review);
            const auto &plan = *settings.Review;
            settings.Include = plan.Include;
            settings.Exclude = plan.Exclude;
            settings.Descriptor = m_Editor.m_ProjectFile.Original();
            settings.Epoch = Project::GetActive()->GetAssets()->Epoch();
            settings.SDK = request.SDK.generic_u8string();
            settings.Python = request.Python.generic_u8string();
            settings.Stale = false;
            settings.Editing = settings.Editing && !plan.Saved;
            settings.Selected = -1;
            settings.Filter = plan.Ambiguous ? 1 : 0;
            settings.Search.clear();
            settings.Refilter = true;
        }
        else if (request.Setup == SetupOperation::Export && m_Report.Outcome == ToolOutcome::Failed &&
                 m_Report.Recovery != ToolRecovery::ChangeDestination)
            m_BuildSettings.Stale = true;
        if (m_SetupHistory.size() == 20) m_SetupHistory.pop_front();
        m_SetupHistory.push_back(m_Report);
        std::string{}.swap(m_SetupHistory.back().Output); // Console owns bounded output retention.
        m_PinnedSetupOperation = 0;
    }
    UpdateToolProblems();
    if(!m_Report.Request.NativeExecutable.empty()&&!m_Report.Success && m_Report.Outcome!=ToolOutcome::Superseded)
        m_ImportError=m_Report.Output;
    if (m_ExitAfterJob)
    {
        m_ExitAfterJob = false;
        RequestClose();
    }
}
bool AuthoringPanel::OwnsReimport() const
{
    const auto& request=m_Report.Request;
    return m_Report.Operation && m_Report.Operation==m_Reimport.Operation &&
        m_Reimport.Project==m_ProjectGeneration && request.Generation==m_ProjectGeneration &&
        request.Project==m_Editor.m_ProjectPath && request.Completion==ToolCompletion::RefreshImportedAssets &&
        request.Arguments.size()>=3 && request.Arguments.front()=="reimport-glb" &&
        Path(request.Arguments[2])==m_Reimport.Reference;
}
void AuthoringPanel::UpdateToolProblems()
{
    const auto& request=m_Report.Request;
    const bool reimport=OwnsReimport();
    const auto attempt=reimport?std::exchange(m_Reimport,ImportAttempt{}):ImportAttempt{};
    const bool ownsSetup=request.Setup!=SetupOperation::None && m_Report.Operation &&
                         m_Report.Operation==m_SetupAttempt.Operation;
    const auto setup=ownsSetup ? std::exchange(m_SetupAttempt,SetupAttempt{}) : SetupAttempt{};
    if (!m_Report.Operation || request.Generation!=m_ProjectGeneration || request.Project!=m_Editor.m_ProjectPath ||
        m_Report.Outcome==ToolOutcome::Superseded || m_Report.Outcome==ToolOutcome::Cancelled ||
        m_Report.Outcome==ToolOutcome::Running || m_Report.Success!=(m_Report.Outcome==ToolOutcome::Succeeded)) return;
    if (request.Completion==ToolCompletion::RefreshImportedAssets && !request.Arguments.empty() &&
        request.Arguments.front()=="reimport-glb") {
        if (!reimport) return;
        const auto& reference=attempt.Reference;
        const ProblemKey key{Issue::Import,reference};
        if (m_Report.Success) {
            const auto previous=m_Problems.find(key);
            if (previous!=m_Problems.end() && previous->second.ImportID==attempt.ID &&
                previous->second.Operation<attempt.Operation) {
                m_Editor.m_Console->MarkResolved(previous->second.Operation,attempt.Operation);
                m_Problems.erase(previous);
            }
            return;
        }
        auto reason=m_Report.Output;
        auto position=reason.find("Reimport conflict:");
        if (position!=std::string::npos) reason.erase(0,position);
        if (reason.empty()) reason="Check the source and its linked files, then retry.";
        Report(Issue::Import,"Reimport failed",reason,0,{},m_Report.Operation,reference);
        auto& problem=m_Problems.at(key);
        problem.ImportID=attempt.ID;
        problem.Generation=attempt.Generation;
        try {
            const auto accepted=ReadImport(Project::ResolveOwnedAsset(Project::GetAssetDirectory(),reference));
            if (accepted.ID!=attempt.ID || accepted.Generation!=attempt.Generation)
                throw std::runtime_error("Import changed");
            problem.Reason += " The current import is still available. Check the owned copy and original in import metadata.";
        } catch (const std::exception&) {
            problem.Reason += " Import metadata unavailable. Refresh and check the manifest in the Content Browser.";
        }
        return;
    }
    if (!ownsSetup) return;
    const auto owns=[&](Issue issue) {
        const auto previous=m_Problems.find(issue);
        return previous==m_Problems.end() ||
            (previous->second.Serial<=setup.ThroughSerial && previous->second.Operation<setup.Operation);
    };
    const auto resolved=[&](Issue issue) {
        const auto previous=m_Problems.find(issue);
        if (previous==m_Problems.end() || !owns(issue)) return;
        m_Editor.m_Console->MarkResolved(previous->second.Operation,setup.Operation);
        m_Problems.erase(previous);
    };
    if (request.Setup==SetupOperation::Export) {
        // Refreshing the file list does not publish a selection or a package.
        const auto issue=request.Review==ReviewAction::Refresh ? Issue::Export :
                         request.Review==ReviewAction::Save ? Issue::SaveSelection : Issue::ExportPackage;
        if (!owns(issue)) return;
        if (!m_Report.Success)
            Report(issue, request.Label+" failed", "Open Build Settings to check the destination, required files and tool setup.",0,{},m_Report.Operation);
        else if (request.Review==ReviewAction::None)
            resolved(issue);
        else if (m_BuildSettings.Review) {
            const auto& plan=*m_BuildSettings.Review;
            if (!plan.Blockers.empty() || plan.Ambiguous) {
                if (owns(Issue::Export))
                    Report(Issue::Export,"Export needs attention",
                           plan.Blockers.empty() ? "Choose which files to include in Build Settings." :
                                                   plan.Blockers.front(),0,{},m_Report.Operation);
            } else {
                resolved(Issue::Export);
                if (request.Review==ReviewAction::Save && plan.Saved) resolved(Issue::SaveSelection);
            }
        }
    } else if (request.Completion==ToolCompletion::ReloadScripts) {
        if (m_Report.Success) {
            resolved(Issue::Build);
            resolved(Issue::Reload);
            ResolveScriptFindings(request.Artifact);
        } else if (owns(Issue::Build)) {
            if (m_Report.ActivationFailed)
                Report(Issue::Build, "Build finished · activation failed", m_Editor.m_ActionError,0,{},m_Report.Operation);
            else
                Report(Issue::Build, "Build Scripts failed", "Check the first compiler error or tool setup. No new module was activated.",0,{},m_Report.Operation);
        }
    }
}

void AuthoringPanel::RequestClose()
{
    // Consume the old request before any prompt or handoff to a tool. Guard
    // normally cancels gestures. A deferred quit must leave a new edit alone.
    const bool retry = std::exchange(m_Editor.m_RetryCloseAfterStill, false);
    if (Application::Get().IsClosing() || m_Documents.Pending() || m_QueuedDocumentAction)
        return;
    if (retry && (m_SceneHistory.Active() || m_PrefabHistory.Active() || m_Editor.m_UIEdit.Active() ||
                  m_Sprites.GestureActive() || m_SpriteGraph.GestureActive() || m_SkeletalGraph.GestureActive() ||
                  ImGui::GetIO().WantTextInput))
    {
        Notify("An edit is in progress. Finish editing and close again.");
        return;
    }
    if (m_Tools.Busy())
    {
        m_ExitAfterJob = true;
        m_Console.Show();
        return;
    }
    Guard(OperationIntent::CloseEditor,
          [this]
          {
              if (m_Editor.m_Studio.Busy()) {
                  m_Editor.m_RetryCloseAfterStill = true;
                  m_Editor.m_Studio.Cancel();
              } else Application::Get().Close();
              return true;
          });
}
// Query after every panel has drawn: an appearing window can change focus after
// the viewport's earlier render-time observation. Match ImGui RootAndChildWindows.
static bool FocusedPanel(const char *name)
{
    auto *context = ImGui::GetCurrentContext();
    auto *window = ImGui::FindWindowByName(name);
    return context && context->NavWindow && window &&
           ImGui::IsWindowChildOf(context->NavWindow, window->RootWindow, true, false);
}
void AuthoringPanel::SyncHistoryFocus()
{
    // The menu itself can take focus. Keep the last document when no document
    // window owns NavWindow. Match child windows in detached hosts as well.
    if (FocusedPanel("Viewport") || FocusedPanel("Scene Hierarchy") || FocusedPanel("Properties"))
        m_ActiveDocument=EditorDocument::Scene;
    else if (m_PrefabScene && FocusedPanel("Prefab Inspector")) m_ActiveDocument=EditorDocument::Prefab;
    else if (m_Sprites.HasDocument() && FocusedPanel("###Sprite Sheet")) m_ActiveDocument=EditorDocument::Sheet;
    else if (m_SpriteGraph.HasDocument() && FocusedPanel("###Sprite Graph")) m_ActiveDocument=EditorDocument::SpriteGraph;
    else if (m_SkeletalGraph.HasDocument() && FocusedPanel("Animation Graph")) m_ActiveDocument=EditorDocument::SkeletalGraph;
    else if (m_Materials.HasDocument() && FocusedPanel("###Material")) m_ActiveDocument=EditorDocument::Material;
    else if (m_Environments.HasDocument() && FocusedPanel("###Environment")) m_ActiveDocument=EditorDocument::Environment;
    else if (m_Styles.HasDocument() && FocusedPanel("UI Style")) m_ActiveDocument=EditorDocument::UIStyle;
    else if (m_Fonts.HasDocument() && FocusedPanel("Font Family")) m_ActiveDocument=EditorDocument::FontFamily;
}
void AuthoringPanel::Shortcuts()
{
    if(m_Editor.m_Navigation.Active())return;
    const auto &io = ImGui::GetIO();
    if (io.WantTextInput || ImGui::IsAnyItemActive() || m_Documents.Pending() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
        return;
    const bool viewportFocused = FocusedPanel("Viewport");
    if(viewportFocused && (io.MouseDown[1]||io.MouseDown[2]||
       (io.MouseDown[0]&&(io.KeyAlt||io.KeyShift||Input::IsKeyPressed(Key::Space)))))return;
    const bool sceneFocused = FocusedPanel("Scene Hierarchy") || FocusedPanel("Properties");
    const bool prefabFocused=FocusedPanel("Prefab Inspector") && bool(m_PrefabScene);
    if (io.KeyCtrl || io.KeySuper)
    {
        const bool undo = ImGui::IsKeyPressed(ImGuiKey_Z, false);
        const bool redo = ImGui::IsKeyPressed(ImGuiKey_Y, false);
        if (undo || redo)
        {
            SyncHistoryFocus();
            const auto route=CurrentHistory();
            const bool forward=redo || io.KeyShift;
            if (!route.Reason && (forward ? route.CanRedo : route.CanUndo)) UndoRedo(forward);
            return;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_O, false))
            Guard(OperationIntent::OpenProject, [this] { return m_Editor.OpenProject(); });
        if (ImGui::IsKeyPressed(ImGuiKey_N, false))
            Guard(OperationIntent::NewScene,
                  [this]
                  {
                      m_Editor.NewScene();
                      MarkSceneSaved();
                      return true;
                  });
        if (ImGui::IsKeyPressed(ImGuiKey_S, false))
        {
            if (io.KeyAlt)
                SaveAll();
            else
                SaveActive(io.KeyShift);
        }
        if(ImGui::IsKeyPressed(ImGuiKey_D,false)) {
            if(prefabFocused)m_PrefabInspector.DuplicateSelected();
            else if(viewportFocused || sceneFocused)m_Editor.OnDuplicateEntity();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_R, false))
            m_Editor.ReloadScripts();
        return;
    }
    if (viewportFocused && ImGui::IsKeyPressed(ImGuiKey_G,false) && m_Editor.m_SceneState!=EditorLayer::SceneState::Play)
        m_Editor.m_GameView=!m_Editor.m_GameView;
    if (viewportFocused && Availability(EditorAction::EditScene) && !ImGuizmo::IsUsing())
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Q, false))
            m_Editor.m_GizmoType = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_W, false))
            m_Editor.m_GizmoType = ImGuizmo::TRANSLATE;
        if (ImGui::IsKeyPressed(ImGuiKey_E, false))
            m_Editor.m_GizmoType = ImGuizmo::ROTATE;
        if (ImGui::IsKeyPressed(ImGuiKey_R, false))
            m_Editor.m_GizmoType = ImGuizmo::SCALE;
    }
    if(prefabFocused && ImGui::IsKeyPressed(ImGuiKey_Delete,false))m_PrefabInspector.RequestDelete();
    if(m_Editor.m_SceneState!=EditorLayer::SceneState::Play && (viewportFocused || sceneFocused) && ImGui::IsKeyPressed(ImGuiKey_F,false)) {
        auto selected=m_Editor.m_SceneHierarchyPanel.GetSelectedEntity();
        if(selected) {
            m_Editor.m_SceneHierarchyPanel.RevealSelected();
            m_Editor.FrameSelection();
        }
    }
    if ((viewportFocused || sceneFocused) && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        m_Editor.m_SceneHierarchyPanel.RequestDelete();
}
void AuthoringPanel::ProjectLauncher()
{
    if (m_ShowNew || m_ShowAbout)
        return;
    const auto min = ImGui::GetWindowContentRegionMin();
    const auto max = ImGui::GetWindowContentRegionMax();
    const float width = std::min(490.f, max.x - min.x - 16);
    if (width < ImGui::GetFontSize() * 8) return;
    const auto recent = std::min<size_t>(3, m_Preferences.RecentProjects.size());
    const float height = std::min(max.y-min.y, width*262/1200 + 112 + (recent ? (recent+1)*ImGui::GetFrameHeightWithSpacing() : 0));
    ImGui::SetCursorPos({min.x + (max.x-min.x-width)*.5f, min.y + (max.y-min.y-height)*.42f});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.083f,.103f,.115f,1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16, 14});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 7.f);
    ImGui::BeginChild("Project launcher", {width,height}, true);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    EditorBrand::Image(m_Hero, "Brand/hero.png", ImGui::GetContentRegionAvail().x);
    ImGui::Spacing();
    const float half = (ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f;
    ImGui::BeginDisabled(!Availability(EditorAction::CreateProject));
    if (EditorBrand::Action("New Project...", {half, 32}))
        m_ShowNew = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!Availability(EditorAction::ReplaceProject));
    if (ImGui::Button("Open Project...", {-1,32}))
        Guard(OperationIntent::OpenProject, [this] { return m_Editor.OpenProject(); });
    if (!m_Preferences.RecentProjects.empty())
    {
        ImGui::Spacing();
        ImGui::TextDisabled("Recent projects");
        for (size_t i = 0; i < recent; ++i)
        {
            const auto path = Path(m_Preferences.RecentProjects[i]);
            ImGui::PushID(int(i));
            const bool open = ImGui::Selectable(path.stem().u8string().c_str());
            PropertyUI::Help(m_Preferences.RecentProjects[i].c_str());
            ImGui::PopID();
            if (open)
            {
                Guard(OperationIntent::OpenProject, [this, path] { return m_Editor.OpenProject(path); });
                break;
            }
        }
    }
    ImGui::EndDisabled();
    ImGui::Spacing();
    ImGui::TextColored({.64f,.71f,.70f,1}, "Hazelnut  /  %s", EditorBrand::BuildLabel().c_str());
    ImGui::EndChild();
}

void AuthoringPanel::FileMenu()
{
    if (ImGui::MenuItem("New Project...", nullptr, false,
                        bool(Availability(EditorAction::CreateProject))))
    {
        m_ShowNew = true;
        ImGui::SetWindowFocus("New Project");
        if (m_NewProjectParent.empty() && !m_Editor.m_ProjectPath.empty())
            m_NewProjectParent = m_Editor.m_ProjectPath.parent_path().parent_path().generic_u8string();
    }
    if (ImGui::MenuItem("Open Project...", "Ctrl+O", false,
                        bool(Availability(EditorAction::ReplaceProject))))
        Guard(OperationIntent::OpenProject, [this] { return m_Editor.OpenProject(); });
    if(!m_MissingProject.empty() && ImGui::MenuItem("Locate remembered project...",nullptr,false,bool(Availability(EditorAction::ReplaceProject)))) {
        const auto chosen=FileDialogs::OpenFile("Hazel project\0*.hproj\0");
        if(!chosen.empty()){const auto previous=m_MissingProject;const auto path=std::filesystem::u8path(chosen);
            Guard(OperationIntent::OpenProject,[this,previous,path]{if(!m_Editor.OpenProject(path))return false;m_PreviousWorkspace=previous;m_MissingProject.clear();return true;});}
    }
    if (ImGui::BeginMenu("Recent Projects"))
    {
        if (ImGui::IsWindowAppearing())
        {
            m_RecentAvailable.clear();
            for (const auto &path : m_Preferences.RecentProjects)
            {
                std::error_code error;
                m_RecentAvailable[path] = std::filesystem::is_regular_file(Path(path), error);
            }
        }
        std::string remove;
        for (auto &path : m_Preferences.RecentProjects)
        {
            bool exists = m_RecentAvailable[path];
            if (ImGui::MenuItem(path.c_str(), exists ? nullptr : "Missing", false,
                                exists && bool(Availability(EditorAction::ReplaceProject))))
                Guard(OperationIntent::OpenProject,
                      [this, path] { return m_Editor.OpenProject(Path(path)); });
            if (!exists)
            {
                ImGui::PushID(path.c_str());
                if (ImGui::SmallButton("Remove missing entry"))
                    remove = path;
                ImGui::PopID();
            }
        }
        if (!remove.empty())
        {
            m_Preferences.RecentProjects.erase(std::remove(m_Preferences.RecentProjects.begin(),
                                                           m_Preferences.RecentProjects.end(), remove),
                                               m_Preferences.RecentProjects.end());
            try
            {
                if (m_PreferenceRecovery.empty())
                    m_Preferences.Save();
            }
            catch (const std::exception &error)
            {
                m_Editor.ActionFailed(error.what());
            }
        }
        if (m_Preferences.RecentProjects.empty())
            ImGui::TextDisabled("No recent projects");
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Save Project", nullptr, false, bool(Availability(EditorAction::EditAsset))))
        m_Editor.SaveProject();
    ImGui::Separator();
    if (ImGui::MenuItem("New Scene", "Ctrl+N", false, bool(Availability(EditorAction::ReplaceScene))))
        Guard(OperationIntent::NewScene,
              [this]
              {
                  m_Editor.NewScene();
                  MarkSceneSaved();
                  return true;
              });
    if(ImGui::BeginMenu("New Scene with projection",bool(Availability(EditorAction::ReplaceScene)))) {
        for(bool perspective:{false,true})if(ImGui::MenuItem(perspective?"Perspective":"Orthographic")) {
            auto defaults=Project::GetActive()?Project::GetActive()->GetConfig().SceneDefaults:NewSceneDefaults{};defaults.Perspective=perspective;
            Guard(OperationIntent::NewScene,[this,defaults]{m_Editor.NewScene(defaults);return true;});
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Open Scene...", nullptr, false, bool(Availability(EditorAction::ReplaceScene))))
        Guard(OperationIntent::OpenScene, [this] { return m_Editor.OpenScene(); });
    if (ImGui::MenuItem(
            ("Save " + ActiveName()).c_str(), "Ctrl+S", false,
            bool(Availability(m_ActiveDocument == EditorDocument::Scene ? EditorAction::SaveScene
                                                                        : EditorAction::SaveAsset))))
        SaveActive();
    if (ImGui::MenuItem("Save As...", "Ctrl+Shift+S", false,
                        m_ActiveDocument == EditorDocument::Scene &&
                            bool(Availability(EditorAction::SaveScene))))
        SaveActive(true);
    if (m_ActiveDocument != EditorDocument::Scene)
        ImGui::TextDisabled("Save this asset in place. Save As is for scenes.");
    if (ImGui::MenuItem("Save All...", "Ctrl+Alt+S"))
        SaveAll();
    ImGui::Separator();
    if (ImGui::MenuItem("Exit"))
        RequestClose();
}
void AuthoringPanel::Menus()
{
    if (ImGui::BeginMenu("Project"))
    {
        bool project = bool(Project::GetActive());
        if(ImGui::MenuItem("Scene Settings...",nullptr,false,bool(Availability(EditorAction::EditScene)))) {
            m_ShowSceneSettings=true;
        }
        if (ImGui::MenuItem("Project Settings...", nullptr, false, project)) {
            if (!m_ShowProject) OpenProjectSettings();
            ImGui::SetWindowFocus("Project Settings");
        }
        if (ImGui::MenuItem("Create Script...", nullptr, false,
                            bool(Availability(EditorAction::EditAsset))))
            m_ShowScripts = true;
        if (ImGui::MenuItem("Build Scripts...", nullptr, false,
                            bool(Availability(EditorAction::StartTool)) ||
                                (m_Tools.Busy() && m_Tools.Request().Setup == SetupOperation::BuildScripts)))
        {
            ShowSetupOperation(SetupOperation::BuildScripts);
        }
        if (ImGui::MenuItem("Reload Scripts", "Ctrl+R", false,
                            project && bool(Availability(EditorAction::ReloadScripts))))
            m_Editor.ReloadScripts();
        if (ImGui::MenuItem("Build Settings...", nullptr, m_ShowExport, project))
            ShowSetupOperation(SetupOperation::Export);
        if (ImGui::MenuItem("Export Game...", nullptr, false, project))
            ShowSetupOperation(SetupOperation::Export);
        if (ImGui::MenuItem("Open Project Folder", nullptr, false, project))
            if (!FileDialogs::OpenPath(m_Editor.m_ProjectPath.parent_path().generic_u8string()))
                m_Editor.ActionFailed("No application could open the project folder");
        if (!project)
            ImGui::TextDisabled("Open or create a project first");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Scene"))
    {
        if (ImGui::MenuItem("Add Entity", nullptr, false, bool(Availability(EditorAction::EditScene))))
            m_Editor.m_SceneHierarchyPanel.AddEntity();
        auto& hierarchy = m_Editor.m_SceneHierarchyPanel;
        if (ImGui::MenuItem(hierarchy.EnabledDirectionalLight() ? "Select Directional Light" : "Add Directional Light",
                            nullptr, false, bool(Availability(EditorAction::EditScene))))
            hierarchy.AddDirectionalLight();
        if (ImGui::MenuItem("Add Point Light",nullptr,false,bool(Availability(EditorAction::EditScene))))
            m_Editor.m_SceneHierarchyPanel.AddLocalLight(false);
        if (ImGui::MenuItem("Add Spot Light",nullptr,false,bool(Availability(EditorAction::EditScene))))
            m_Editor.m_SceneHierarchyPanel.AddLocalLight(true);
        if (ImGui::MenuItem("Add Rectangle Light", nullptr, false, bool(Availability(EditorAction::EditScene))))
            m_Editor.m_SceneHierarchyPanel.AddRectLight();
        if (ImGui::MenuItem("Duplicate Selected Subtree", "Ctrl+D", false,
                            bool(Availability(EditorAction::EditScene)) &&
                                bool(m_Editor.m_SceneHierarchyPanel.GetSelectedEntity())))
            m_Editor.OnDuplicateEntity();
        if (ImGui::MenuItem("Delete Selected Subtree...", "Delete", false,
                            bool(Availability(EditorAction::EditScene)) &&
                                bool(m_Editor.m_SceneHierarchyPanel.GetSelectedEntity())))
            m_Editor.m_SceneHierarchyPanel.RequestDelete();
        ImGui::Separator();
        if (ImGui::MenuItem("Play", nullptr, false, bool(Availability(EditorAction::Play))))
            InvokeRuntime(RuntimeAction::Play);
        if (ImGui::MenuItem("Simulate", nullptr, false, bool(Availability(EditorAction::Simulate))))
            InvokeRuntime(RuntimeAction::Simulate);
        const auto runtime = Availability(EditorAction::RuntimeControl);
        if (ImGui::MenuItem("Stop", nullptr, false, bool(runtime)))
            InvokeRuntime(RuntimeAction::Stop);
        if (ImGui::MenuItem("Pause / Resume", nullptr, false, bool(runtime)))
            InvokeRuntime(RuntimeAction::TogglePause);
        if (ImGui::MenuItem("Step", nullptr, false, bool(runtime) && m_Editor.m_ActiveScene->IsPaused()))
            InvokeRuntime(RuntimeAction::Step);
        if (auto reason = Availability(EditorAction::EditScene).Reason)
            ImGui::TextWrapped("%s", reason);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit"))
    {
        HistoryMenu();
        if (ImGui::MenuItem("Editor Preferences..."))
        {
            m_Draft = m_Preferences;
            m_ShowPreferences = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View"))
    {
        ImGui::MenuItem("Scene Hierarchy",nullptr,&m_Editor.m_SceneHierarchyPanel.HierarchyVisible);
        ImGui::MenuItem("Properties",nullptr,&m_Editor.m_SceneHierarchyPanel.PropertiesVisible);
        if(m_Editor.m_ContentBrowserPanel)ImGui::MenuItem("Content Browser",nullptr,&m_Editor.m_ContentBrowserPanel->Visible);
        ImGui::MenuItem("Game view","G",&m_Editor.m_GameView);
        ImGui::MenuItem("Statistics",nullptr,&m_Editor.m_ShowStats);
        if (ImGui::MenuItem("Render Studio",nullptr,m_Editor.m_Studio.Visible))
            m_Editor.m_Studio.Open();
        if (ImGui::MenuItem("Diagnostics...", nullptr, m_ShowDiagnostics))
        {
            m_ShowDiagnostics = true;
            ImGui::SetWindowFocus("Diagnostics");
        }
        ImGui::MenuItem("Runtime UI Debugger",nullptr,&m_Editor.m_ShowUIDebugger);
        if(ImGui::MenuItem("Environment",nullptr,m_Environments.Visible(),m_Environments.HasDocument()))m_Environments.Show();
        if(ImGui::MenuItem("Material",nullptr,m_Materials.Visible(),m_Materials.HasDocument()))m_Materials.Show();
        if(ImGui::MenuItem("Mesh metadata",nullptr,m_ShowMesh,!m_MeshReference.empty()))m_ShowMesh=true;
        if(ImGui::MenuItem("UI Style",nullptr,m_Styles.Visible(),m_Styles.HasDocument()))m_Styles.Show();
        if(ImGui::MenuItem("Font Family",nullptr,m_Fonts.Visible(),m_Fonts.HasDocument()))m_Fonts.Show();
        if (ImGui::MenuItem("Sprite Sheet", nullptr, m_Sprites.Visible(), m_Sprites.HasDocument()))
            m_Sprites.Show();
        if (ImGui::MenuItem("Sprite Graph", nullptr, m_SpriteGraph.Visible(), m_SpriteGraph.HasDocument()))
        {
            m_SpriteGraph.Show();
            m_DocumentFocus = EditorDocument::SpriteGraph;
        }
        if (ImGui::MenuItem("Animation Graph", nullptr, m_SkeletalGraph.Focused(), m_SkeletalGraph.HasDocument()))
            m_DocumentFocus = EditorDocument::SkeletalGraph;
        if (ImGui::MenuItem("Prefab Inspector", nullptr, m_ShowPrefab, bool(m_PrefabScene)))
        {
            m_ShowPrefab = !m_ShowPrefab;
            if (!m_ShowPrefab && m_ActiveDocument == EditorDocument::Prefab)
                m_DocumentFocus = m_ActiveDocument = EditorDocument::Scene;
        }
        if (ImGui::MenuItem("Problems", nullptr, m_ShowProblems)) {
            if (m_ShowProblems) m_ShowProblems=false;
            else ShowProblems();
        }
        if (ImGui::MenuItem("Console", nullptr, m_Console.Visible))
            {if(m_Console.Visible)m_Console.Visible=false;else m_Console.Show();}
        ImGui::Separator();
        if (ImGui::MenuItem("Reset Workspace Layout"))
        {
            m_Editor.m_ResetWorkspaceLayout = true;
            m_Editor.m_SceneHierarchyPanel.HierarchyVisible = true;
            m_Editor.m_SceneHierarchyPanel.PropertiesVisible = true;
            if (m_Editor.m_ContentBrowserPanel)
                m_Editor.m_ContentBrowserPanel->Visible = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help"))
    {
        if (ImGui::MenuItem("About Hazelnut")) m_ShowAbout = true;
        ImGui::EndMenu();
    }
}
void AuthoringPanel::Preferences()
{
    if (!m_ShowPreferences)
        return;
    Icons::SettingsWindow();
    ImGui::Begin("Editor Preferences", &m_ShowPreferences);
    if (!m_PreferenceRecovery.empty())
    {
        ImGui::TextWrapped("%s", m_PreferenceRecovery.c_str());
        ImGui::TextWrapped("Save backs up the unreadable file before replacing it.");
        ImGui::Separator();
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
        ImGui::IsKeyPressed(ImGuiKey_Escape))
        m_ShowPreferences = false;
    static constexpr Icons::Category pages[] = {{Icons::Palette, "Appearance"},
                                                {Icons::Code, "Tools"},
                                                {Icons::Monitor, "Graphics"},
                                                {Icons::Application, "Workspace"}};
    PropertyUI::Text("preference-search", "Find settings", m_PreferenceSearch);
    const float footer = ImGui::GetFrameHeightWithSpacing() + 8;
    if (m_PreferenceSearch.empty())
        Icons::Categories(pages, m_PreferenceCategory, "Preferences body", footer);
    else
    {
        ImGui::BeginChild("Preferences results", {0, -footer});
        ImGui::SeparatorText("Search results");
    }
    auto matches = [&](const char* names, int category)
    {
        if (m_PreferenceSearch.empty())
            return m_PreferenceCategory == category;
        std::string query = m_PreferenceSearch;
        std::transform(query.begin(), query.end(), query.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        return std::string(names).find(query) != std::string::npos;
    };
    const bool general = matches("general appearance ui scale colliders caption native window", 0);
    const bool tools = matches("tools python sdk script editor executable compiler", 1);
    const bool graphics = matches("graphics renderer api version vendor device driver texture samples debug "
                                  "shader capabilities vsync swap interval diagnostics",
                                  2);
    const bool workspace =
        matches("workspace restore startup session storage project scene layout folder reset", 3);
    if (!general && !tools && !graphics && !workspace)
        ImGui::TextWrapped("No matching settings. Clear search to choose a category.");
    if (general)
    {
        PropertyUI::SliderFloat("ui-scale", "UI scale", m_Draft.UIScale, .8f, 2, "%.2f");
        PropertyUI::Checkbox("colliders", "Collider overlay", m_Draft.ShowColliders);
    }
    if (workspace)
    {
        PropertyUI::ReadOnly("location", "Settings file",
                             EditorPreferences::Location().generic_u8string().c_str());
        PropertyUI::Checkbox("restore-session", "Reopen last project / scene", m_Draft.RestoreSession);

        WorkspaceControls();
    }
    if (tools)
    {
        const bool automatic = m_Draft.SDK.empty() && m_Draft.Python.empty();
        ImGui::TextUnformatted(automatic ? "Automatic tool selection" : "Custom tool selection");
        PropertyUI::Help("Build and Export check these tools at launch.");
        if (ImGui::CollapsingHeader("Machine overrides", automatic ? 0 : ImGuiTreeNodeFlags_DefaultOpen))
        {
            PathInput("Build tools folder", m_Draft.SDK, true);
            PathInput("Python executable", m_Draft.Python, false);
            ImGui::BeginDisabled(automatic);
            if (ImGui::Button("Use Automatic"))
            {
                m_Draft.SDK.clear();
                m_Draft.Python.clear();
            }
            ImGui::EndDisabled();
        }
        PathInput("Script editor", m_Draft.ScriptEditor, false);
        PropertyUI::Help("Blank uses the system's default editor for C# files.");
        if (ImGui::Button("Open Diagnostics"))
        {
            m_ShowDiagnostics = true;
            ImGui::SetWindowFocus("Diagnostics");
        }
    }
    if (general)
    {
#ifdef HZ_PLATFORM_WINDOWS
        PropertyUI::Checkbox("custom-caption", "Custom editor caption", m_Draft.CustomCaption);
        PropertyUI::Help("Opt-in Windows frame integration. Unsupported platforms keep native decorations; "
                         "detached windows always retain their own native frame.");
#endif
        const auto& caption = Application::Get().GetWindow().GetCaptionState();
        PropertyUI::ReadOnly("caption-effective", "Effective caption", caption.Custom ? "Custom" : "Native");
        PropertyUI::Help(caption.Reason.c_str());
    }
    if (graphics)
        EditorRendering();
    ImGui::EndChild();
    ImGui::Separator();
    bool paths = (m_Draft.Python.empty() || Path(m_Draft.Python).is_absolute()) &&
                 (m_Draft.SDK.empty() || Path(m_Draft.SDK).is_absolute()) &&
                 (m_Draft.ScriptEditor.empty() || Path(m_Draft.ScriptEditor).is_absolute());
    if (!paths)
        ImGui::TextWrapped("Tool locations must be absolute paths.");
    ImGui::BeginDisabled(!paths || m_Tools.Busy());
    if (PropertyUI::PrimaryButton("Save"))
        try
        {
            // Opening a project and saving Console preferences can advance our own
            // accepted file while this form is open. Save still checks disk under lease.
            m_Draft.AcceptedBytes = m_Preferences.AcceptedBytes;
            m_Draft.ObservedExists = m_Preferences.ObservedExists;
            m_Draft.Invalid = m_Preferences.Invalid;
            m_Draft.RecentProjects = m_Preferences.RecentProjects;
            m_Draft.Save(true);
            m_PreferenceRecovery.clear();
            m_Preferences = m_Draft;
            Application::Get().GetWindow().SetCustomCaption(m_Preferences.CustomCaption);

            m_Editor.m_ShowPhysicsColliders = m_Preferences.ShowColliders;
            if (m_Editor.m_SceneState == EditorLayer::SceneState::Edit)
                RestoreEditorVSync();
            else
                ApplyRuntimeVSync();
            Notify("Preferences saved.");
            m_Console.CaptureLevel = m_Preferences.ConsoleCapture;
        }
        catch (const std::exception& error)
        {
            m_Editor.ActionFailed(error.what());
        }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Revert"))
    {
        m_Draft = m_Preferences;
    }
    PropertyUI::WrapButton("Reset to defaults");
    if (ImGui::Button("Reset to defaults"))
    {
        auto recent = m_Draft.RecentProjects;
        m_Draft.ResetValues();
        m_Draft.RecentProjects = recent;
    }
    ImGui::End();
}
void AuthoringPanel::DeviceDiagnostics()
{
    auto &caps = Renderer::GetCapabilities();
    if (ImGui::CollapsingHeader("Detected renderer (read-only)",ImGuiTreeNodeFlags_DefaultOpen)) {
        PropertyUI::ReadOnly("api","Graphics API",Renderer::GetAPI()==RendererAPI::API::Metal?"Metal 4":"Unavailable");
        PropertyUI::ReadOnly("driver","API version / driver",caps.Driver.c_str());
        PropertyUI::ReadOnly("vendor", "Vendor", caps.Vendor.c_str());
        PropertyUI::ReadOnly("device", "Device", caps.Device.c_str());
        ImGui::TextWrapped("Limits source: %s", caps.LimitsSource.c_str());
        PropertyUI::ReadOnly("slots", "Texture slots", std::to_string(caps.MaxTextureSlots).c_str());
        PropertyUI::ReadOnly("texture-size", "Maximum texture size",
                             std::to_string(caps.MaxTextureSize).c_str());
        PropertyUI::ReadOnly("bindings","Texture bindings",std::to_string(caps.MaxTextureBindings).c_str());
        PropertyUI::ReadOnly("color-attachments","Color attachments",std::to_string(caps.MaxColorAttachments).c_str());
        PropertyUI::ReadOnly("draw-buffers","Draw buffers",std::to_string(caps.MaxDrawBuffers).c_str());
        PropertyUI::ReadOnly("samples","Device sample limit",std::to_string(caps.MaxSamples).c_str());
        PropertyUI::ReadOnly("line-range","Line width range",(std::to_string(caps.MinLineWidth)+" to "+std::to_string(caps.MaxLineWidth)).c_str());
        if(ImGui::Button("Copy device report"))CopyDeviceReport();

    }
}

void AuthoringPanel::RefreshProjectChoices()
{
    m_SceneChoices.clear();
    m_ModuleChoices.clear();
    m_ProjectChoicesLoaded = true;
    m_ProjectChoiceRoot = m_Editor.m_ProjectPath.parent_path() / Path(m_AssetDirectory);
    if (!Portable(m_AssetDirectory) ||
        !Contained(m_Editor.m_ProjectPath.parent_path(), m_ProjectChoiceRoot))
    {
        m_Editor.ActionFailed("Assets choices require a contained project-relative folder");
        return;
    }
    std::error_code error;
    for (auto it = std::filesystem::recursive_directory_iterator(
             m_ProjectChoiceRoot, std::filesystem::directory_options::skip_permission_denied, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
    {
        if (!it->is_regular_file(error))
            continue;
        auto path = it->path().lexically_relative(m_ProjectChoiceRoot).generic_u8string();
        if (it->path().extension() == ".hazel")
            m_SceneChoices.push_back(path);
        else if (it->path().extension() == ".dll")
            m_ModuleChoices.push_back(path);
    }
    std::sort(m_SceneChoices.begin(), m_SceneChoices.end());
    std::sort(m_ModuleChoices.begin(), m_ModuleChoices.end());
    if (error)
        m_Editor.ActionFailed("Cannot list project choices: " + error.message());
}
void AuthoringPanel::ProjectSettings()
{
    if (!m_ShowProject || !Project::GetActive())
    {
        m_UIBindings.CancelCapture();
        if (m_IconPicker.Assets || m_SplashPicker.Assets)
        {
            m_IconPreview = {};
            m_SplashPreview = {};
            m_IconPicker = {};
            m_SplashPicker = {};
        }
        return;
    }
    Icons::SettingsWindow();
    if (!ImGui::Begin("Project Settings", &m_ShowProject))
    {
        m_UIBindings.CancelCapture();
        ImGui::End();
        return;
    }
    ImGui::PushID(m_Editor.m_ProjectPath.generic_u8string().c_str());
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
        ImGui::IsKeyPressed(ImGuiKey_Escape))
        m_ShowProject = false;
    static constexpr Icons::Category pages[] = {
        {Icons::Application, "Application"}, {Icons::Folder, "General"}, {Icons::Box, "New scenes"},
        {Icons::Quality, "Rendering"},       {Icons::Input, "Input"},    {Icons::Physics, "Physics"},
        {Icons::Code, "Scripting"}};
    Icons::Categories(pages, m_ProjectCategory,
                      m_ProjectCategory == 0 ? "Application settings" : "Project options",
                      ImGui::GetFrameHeightWithSpacing() + 8);
    if (m_ProjectCategory != 4)
        m_UIBindings.CancelCapture();
    if (m_ProjectCategory == 0)
        ApplicationSettings();
    else
        ProjectOptions();
    ImGui::EndChild();
    bool renderingValid = true;
    try
    {
        RendererPolicy::Validate(m_RenderingDraft);
    }
    catch (const std::exception&)
    {
        renderingValid = false;
    }
    bool valid = ProjectConfig::ValidCollisionLayers(m_CollisionLayers) && m_UIBindings.Valid() &&
                 renderingValid && (m_SaveNamespace.empty() || RuntimeStorage::ValidName(m_SaveNamespace)) &&
                 !m_ProjectName.empty() && Portable(m_AssetDirectory) && Portable(m_Startup) &&
                 Portable(m_Module);
    if (!m_SaveNamespace.empty() && !RuntimeStorage::ValidName(m_SaveNamespace))
        ImGui::TextWrapped("Check Save namespace in General. Use up to 96 ASCII letters, digits, dots, dashes "
                           "or underscores, such as games.Catch. Avoid device names and a final dot.");
    else if (!valid)
        ImGui::TextWrapped("Choose project-relative assets, startup scene "
                           "and intended script assembly, "
                           "and a valid script build identifier.");
    valid = valid && ApplicationValid();
    const auto draft = [&]
    {
        auto config = Project::GetActive()->GetConfig();
        if (m_RenderingAuthored)
            config.Rendering = m_RenderingDraft;
        config.SceneDefaults = m_SceneDefaultsDraft;
        config.UIBindings = m_UIBindings.Values;
        config.Application = m_ApplicationDraft;
        if (config.Application.Splash != SplashMode::Custom)
            config.Application.SplashImage.clear();
        config.Name = m_ProjectName;
        config.ScriptProject = m_ScriptProject;
        config.SaveNamespace = m_SaveNamespace;
        config.CollisionLayers = m_CollisionLayers;
        config.StartScene = Path(m_Startup);
        config.AssetDirectory = Path(m_AssetDirectory);
        config.ScriptModulePath = Path(m_Module);
        return config;
    };
    ImGui::Separator();
    ImGui::BeginDisabled(!valid || !Availability(EditorAction::EditAsset));
    if (EditorBrand::Action("Save"))
    {
        Guard(OperationIntent::OpenProject,
              [this, config = draft()]
              {
                  try
                  {
                      auto root = m_Editor.m_ProjectPath.parent_path() / config.AssetDirectory;
                      if (!Contained(m_Editor.m_ProjectPath.parent_path(), root) ||
                          !Contained(root, root / config.StartScene) ||
                          !Contained(root, root / config.ScriptModulePath))
                          throw std::runtime_error("Project paths must remain within the project asset root");
                      const auto& app = config.Application;
                      if (!app.Icon.empty())
                          ReadApplicationImage(root, app.Icon, true);
                      if (app.Splash == SplashMode::Custom)
                          ReadApplicationImage(root, app.SplashImage, false);
                      EditorLayer::ProjectOpenOptions options;
                      options.Config = config;
                      options.SaveDescriptor = true;
                      if (!m_Editor.OpenProject(m_Editor.m_ProjectPath, options))
                          return false;
                      const auto reason = RenderingRestartReason();
                      Notify(reason.empty() ? "Project settings saved." : "Project settings saved. " + reason);
                      return true;
                  }
                  catch (const std::exception& error)
                  {
                      return m_Editor.ActionFailed(error.what());
                  }
              });
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Revert"))
        OpenProjectSettings();
    ImGui::SameLine();
    ImGui::TextDisabled("Save reopens the project");
    if (m_Editor.m_ActionError.find("changed on disk") != std::string::npos)
    {
        ImGui::TextWrapped("Descriptor changed externally. Keep both versions: save this form to a new "
                           "descriptor, or cancel the pending operation and reopen normally.");
        ImGui::BeginDisabled(!valid || !Availability(EditorAction::SaveAsset));
        if (ImGui::Button("Save descriptor draft copy"))
        {
            const auto path = FileDialogs::SaveFile("Hazel project\0*.hproj\0");
            if (!path.empty() && Require(EditorAction::SaveAsset))
                try
                {
                    auto candidate = CreateRef<Project>();
                    candidate->GetConfig() = draft();
                    const auto text = ProjectSerializer(candidate).SerializeText();
                    FileSystem::WriteFileAtomically(
                        Path(path), [&](auto& out) { out << text; }, WriteMode::CreateNew);
                    Notify("Saved descriptor copy: " + path +
                           ". Session/form/original retained; relative paths are interpreted beside the copied "
                           "descriptor.");
                }
                catch (const std::exception& error)
                {
                    m_Editor.ActionFailed(error.what());
                }
        }
        ImGui::EndDisabled();
    }
    ImGui::PopID();
    ImGui::End();
}
void AuthoringPanel::ProjectOptions()
{
    if (m_ProjectCategory == 1)
    {
        PropertyUI::Text("Project name", "Project name", m_ProjectName);
        PropertyUI::Text("Save namespace", "Save namespace", m_SaveNamespace);
        PropertyUI::Help("Stable game identity for durable player saves; blank disables SaveData. Editor Play "
                         "uses isolated memory. Renaming starts a separate save history.");
        PropertyUI::Text("Assets folder", "Assets folder", m_AssetDirectory);
    }
    if (m_ProjectCategory == 1 || m_ProjectCategory == 6)
    {
        if (m_ProjectChoiceRoot != m_Editor.m_ProjectPath.parent_path() / Path(m_AssetDirectory))
            m_ProjectChoicesLoaded = false;
        if (ImGui::Button("Refresh choices"))
            RefreshProjectChoices();
    }
    if (m_ProjectCategory == 1)
    {
        {
            PropertyUI::Row row("startup", "Startup scene");
            if (ImGui::BeginCombo("##value", m_Startup.c_str()))
            {
                if (!m_ProjectChoicesLoaded)
                    RefreshProjectChoices();
                for (const auto& choice : m_SceneChoices)
                    if (ImGui::Selectable(choice.c_str(), choice == m_Startup))
                        m_Startup = choice;
                ImGui::EndCombo();
            }
        }
        if (ImGui::Button("Export Game..."))
            ShowSetupOperation(SetupOperation::Export);
    }
    if (m_ProjectCategory == 6)
    {
        PropertyUI::ReadOnly("script-build", "Script identifier", m_ScriptProject.c_str());
        PropertyUI::Help("Set at creation to match the Premake workspace and "
                         "assembly. Renaming requires SDK changes.");
        PropertyUI::Row row("module", "Script assembly");
        if (ImGui::BeginCombo("##value", m_Module.c_str()))
        {
            if (!m_ProjectChoicesLoaded)
                RefreshProjectChoices();
            for (const auto& choice : m_ModuleChoices)
                if (ImGui::Selectable(choice.c_str(), choice == m_Module))
                    m_Module = choice;
            ImGui::EndCombo();
        }
    }
    if (m_ProjectCategory == 2)
    {
        ImGui::TextWrapped("Defaults for new scenes only.");
        int projection = m_SceneDefaultsDraft.Perspective ? 1 : 0;
        if (PropertyUI::Combo("initial-projection", "Camera projection", projection,
                              "Orthographic\0Perspective\0"))
            m_SceneDefaultsDraft.Perspective = projection == 1;
        int navigation = int(m_SceneDefaultsDraft.Navigation);
        if (PropertyUI::Combo("initial-navigation", "Editor navigation", navigation, "Planar\0Orbit\0"))
            m_SceneDefaultsDraft.Navigation = EditorNavigation(navigation);
        int content = m_SceneDefaultsDraft.DirectStarter ? 1 : 0;
        if (PropertyUI::Combo("initial-content", "Starter content", content,
                              "Unlit 2D\0Native PBR cube + neutral environment\0"))
        {
            m_SceneDefaultsDraft.DirectStarter = content == 1;
            if (content == 1)
            {
                if (!m_SceneDefaultsDraft.Presentation.SceneReferred)
                    m_SceneDefaultsDraft.Presentation.Exposure.Mode = ExposureMode::Automatic;
                m_SceneDefaultsDraft.Presentation.SceneReferred = true;
                if (m_SceneDefaultsDraft.Presentation.Environment.Asset.empty())
                    m_SceneDefaultsDraft.Presentation.Environment.Asset = "Native/Environment_v1/Neutral.henv";
            }
        }
        int mode = m_SceneDefaultsDraft.Presentation.SceneReferred ? 1 : 0;
        const bool requiresHDR = m_SceneDefaultsDraft.DirectStarter ||
                                 !m_SceneDefaultsDraft.Presentation.Environment.Asset.empty();
        ImGui::BeginDisabled(requiresHDR);
        if (PropertyUI::Combo("initial-presentation", "Presentation", mode,
                              "Display-referred\0Scene-referred (Neutral)\0"))
        {
            m_SceneDefaultsDraft.Presentation.SceneReferred = mode == 1;
            m_SceneDefaultsDraft.Presentation.Exposure = {};
            if (mode)
                m_SceneDefaultsDraft.Presentation.Exposure.Mode = ExposureMode::Automatic;
            if (!mode)
            {
                m_SceneDefaultsDraft.Presentation.TemporalAA = false;
                m_SceneDefaultsDraft.Presentation.Reconstruction = ReconstructionMode::Basic;
                m_SceneDefaultsDraft.Presentation.OpaqueSamples = 1;
                m_SceneDefaultsDraft.Presentation.ScreenReflections.Enabled = false;
                m_SceneDefaultsDraft.Presentation.Bloom.Enabled = false;
            }
        }
        ImGui::EndDisabled();
        if (requiresHDR)
            PropertyUI::Help("For display-referred rendering, choose Unlit 2D and clear the environment.");
        if (mode)
            DrawCameraExposure(m_SceneDefaultsDraft.Presentation.Exposure);
        if (mode)
            DrawSceneReconstruction(m_SceneDefaultsDraft.Presentation);
        if (mode)
            PropertyUI::Checkbox("initial-bloom", "Bloom", m_SceneDefaultsDraft.Presentation.Bloom.Enabled);
        if (mode)
            PropertyUI::Checkbox("initial-ssr", "Screen reflections",
                                 m_SceneDefaultsDraft.Presentation.ScreenReflections.Enabled);
        if (mode)
        {
            auto& environment = m_SceneDefaultsDraft.Presentation.Environment;
            auto prior = environment.Asset;
            AssetPicker("initial-environment", "Initial environment", environment.Asset, ".henv",
                        Project::GetActive()->GetAssets(), m_DefaultEnvironmentPicker);
            if (environment.Asset.empty() && !prior.empty())
                environment = SceneEnvironment{};
            PropertyUI::Help("New PBR scenes include a neutral environment.");
        }
        if (!mode && !m_SceneDefaultsDraft.Presentation.Environment.Asset.empty() &&
            ImGui::Button("Clear initial environment"))
            m_SceneDefaultsDraft.Presentation.Environment = {};
        PropertyUI::Color("initial-background", "Background", &m_SceneDefaultsDraft.Presentation.Background.x, {},
                          false);
    }
    if (m_ProjectCategory == 3)
        ProjectRendering();
    if (m_ProjectCategory == 4)
    {
        ImGui::TextWrapped("These bindings control menu navigation. Gameplay controls come from scripts.");
        m_UIBindings.Draw(bool(Availability(EditorAction::EditAsset)));
    }
    if (m_ProjectCategory == 5)
    {
        ImGui::SeparatorText("3D collision layers");
        for (size_t index = 0; index < m_CollisionLayers.size(); ++index)
        {
            const std::string label = "Bit " + std::to_string(index);
            PropertyUI::Text(label.c_str(), label.c_str(), m_CollisionLayers[index]);
        }
        if (m_CollisionLayers.size() < 32 && ImGui::Button("Add collision layer"))
            m_CollisionLayers.emplace_back("Layer " + std::to_string(m_CollisionLayers.size()));
        if (!ProjectConfig::ValidCollisionLayers(m_CollisionLayers))
            ImGui::TextWrapped("Use a unique name of 1–64 bytes for each bit.");
    }
}
void AuthoringPanel::NewProject()
{
    if (!m_ShowNew)
        return;
    SetupWindow({528, 390});
    if (!ImGui::Begin("New Project", &m_ShowNew))
    {
        ImGui::End();
        return;
    }
    EditorBrand::Image(m_Mark, "Brand/mark.png", 28);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Choose a starter");
    ImGui::Spacing();
    if (ImGui::RadioButton("2D Sprite Scene", &m_NewStarter, 0))
        m_NewProjectError.clear();
    PropertyUI::WrapButton("3D Lit Scene");
    if (ImGui::RadioButton("3D Lit Scene", &m_NewStarter, 1))
        m_NewProjectError.clear();
    ImGui::TextWrapped("%s", m_NewStarter == 1 ? "A lit PBR scene with a neutral environment, camera and UI." :
                                                "A sprite scene with an orthographic camera, world text and UI.");
    ImGui::Spacing();

    ImGui::TextUnformatted("Project name");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##project-name", &m_Name))
    {
        m_NewProjectError.clear();
        if (!m_IdentifierEdited) m_Identifier = SceneDefaults::SuggestIdentifier(m_Name);
    }
    if (SetupPathField("Location", m_NewProjectParent, "Choose a parent folder")) m_NewProjectError.clear();

    const auto parent = Path(m_NewProjectParent);
    const auto destination = parent / m_Identifier;
    ImGui::Spacing();
    ImGui::TextDisabled("Project destination");
    ImGui::TextWrapped("%s", parent.empty() ? "Choose a location to see the project folder." :
                       (destination / (m_Identifier + ".hproj")).generic_u8string().c_str());
    if (ImGui::TreeNode("Advanced identity"))
    {
        if (PropertyUI::Text("identifier", "Technical identifier", m_Identifier)) m_IdentifierEdited = true;
        if (ImGui::SmallButton("Use suggested identifier"))
        {
            m_Identifier = SceneDefaults::SuggestIdentifier(m_Name);
            m_IdentifierEdited = false;
        }
        ImGui::TextWrapped("Used for the folder, project file, assembly and C# namespace.");
        ImGui::TreePop();
    }

    bool valid = false;
    std::error_code error;
    if (m_Name.size() > 480 || m_Name.find_first_not_of(" \t\r\n") == std::string::npos)
        PropertyUI::Validation("Enter a project name of up to 480 UTF-8 bytes.");
    else if (!ScriptSource::ValidIdentifier(m_Identifier))
        PropertyUI::Validation("Choose a valid C# identifier under Advanced identity.");
    else if (!parent.empty() && (!parent.is_absolute() || !std::filesystem::is_directory(parent, error)))
        PropertyUI::Validation("Choose an existing folder for the project location.");
    else if (!parent.empty() && std::filesystem::exists(std::filesystem::symlink_status(destination, error)))
        PropertyUI::Validation("This project folder already exists. Change the name or location.");
    else
        valid = !parent.empty();
    if (!m_NewProjectError.empty())
        PropertyUI::Validation(m_NewProjectError.c_str());

    ImGui::Spacing();
    if (!m_CreatedProject.empty())
    {
        ImGui::TextWrapped("Created project · %s", m_CreatedProject.generic_u8string().c_str());
        ImGui::BeginDisabled(!Availability(EditorAction::ReplaceProject));
        if (PropertyUI::PrimaryButton("Open Created Project"))
        {
            const auto path = m_CreatedProject;
            Guard(OperationIntent::OpenProject, [this, path]
            {
                if (!m_Editor.OpenProject(path)) return false;
                m_ShowNew = false;
                m_CreatedProject.clear();
                m_NewProjectError.clear();
                return true;
            });
        }
        ImGui::EndDisabled();
        if (ImGui::Button("Create another project"))
        {
            m_CreatedProject.clear();
            m_NewProjectError.clear();
        }
    }
    else
    {
        const auto canCreate = Availability(EditorAction::CreateProject);
        ImGui::BeginDisabled(!valid || !canCreate);
        if (EditorBrand::Action("Create and Open"))
        {
            const auto name = m_Name;
            const auto identifier = m_Identifier;
            Guard(OperationIntent::OpenProject, [this, name, identifier, destination]
            {
                return CreateProject(name, identifier, destination);
            });
        }
        ImGui::EndDisabled();
        PropertyUI::Help(canCreate.Reason);
    }
    ImGui::End();
}
void AuthoringPanel::Scripts()
{
    if (m_ShowScripts)
    {
        ImGui::SetNextWindowPos(
            ImVec2(ImGui::GetMainViewport()->WorkPos.x + 40, ImGui::GetMainViewport()->WorkPos.y + 40),
            ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({570, 330}, ImGuiCond_FirstUseEver);
        ImGui::Begin("Create Script", &m_ShowScripts);
        PropertyUI::Text("Class name", "Class name", m_ScriptName);
        PropertyUI::Text("Namespace", "Namespace", m_Namespace);
        ImGui::TextDisabled("Assets/Scripts/Source/%s.cs",m_ScriptName.c_str());
        PropertyUI::Help("Build Scripts to make the new class available in Properties.");
        bool valid =
            ScriptSource::ValidIdentifier(m_ScriptName) && ScriptSource::ValidNamespace(m_Namespace);
        if (!valid)
            ImGui::TextWrapped("Use valid C# identifiers and a class filename that does not exist.");
        ImGui::BeginDisabled(!valid || !Availability(EditorAction::EditAsset));
        if (ImGui::Button("Create and Open Script") && Require(EditorAction::EditAsset))
            try
            {
                auto path =
                    ScriptSource::Create(Project::GetAssetDirectory(), m_ScriptName, m_Namespace);
                Notify("Created " + path.generic_u8string() + ". Build Scripts, then assign its class in Properties.");
                OpenScript(path);
                m_ShowScripts = false;
                if (m_Editor.m_ContentBrowserPanel)
                    m_Editor.m_ContentBrowserPanel->Refresh();
            }
            catch (const std::exception &error)
            {
                m_Editor.ActionFailed(error.what());
            }
        ImGui::EndDisabled();
        ImGui::End();
    }
    if (m_ShowBuild && Project::GetActive())
    {
        SetupWindow({496, 295});
        if (ImGui::Begin("Build Scripts", &m_ShowBuild))
        {
            ImGui::TextUnformatted(Project::GetActive()->GetConfig().Name.c_str());
            ImGui::TextWrapped("Compile and reload the project's scripts in this editor.");
            const auto *report = SetupReport(SetupOperation::BuildScripts);
            ImGui::Spacing();
            const bool recoveryPrimary = ToolStatus(SetupOperation::BuildScripts);
            if (!(m_Tools.Busy() && m_Tools.Request().Setup == SetupOperation::BuildScripts))
            {
                ImGui::BeginDisabled(!Availability(EditorAction::StartTool));
                const char *action = report && !report->Success ? "Retry" : "Build Scripts";
                if (recoveryPrimary ? ImGui::Button(action) : PropertyUI::PrimaryButton(action))
                    StartSetup(SetupOperation::BuildScripts);
                ImGui::EndDisabled();
            }
        }
        ImGui::End();
    }
}
void AuthoringPanel::Export()
{
    if (!m_ShowExport || !Project::GetActive())
        return;
    SetupWindow({780, 730});
    if (!ImGui::Begin("Build Settings", &m_ShowExport))
    {
        ImGui::End();
        return;
    }

    auto &settings = m_BuildSettings;
    const auto *plan = settings.Review.get();
    const auto &config = Project::GetActive()->GetConfig();
    const auto &identity = BuildIdentity::Current();
    const auto *target = identity.System == "macos" ? "macOS" : identity.System == "windows" ? "Windows" : "Linux";
    const bool active = m_Tools.Busy() && m_Tools.Request().Setup == SetupOperation::Export;
    const bool narrow = ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 32;
    if (plan && (settings.Epoch != Project::GetActive()->GetAssets()->Epoch() ||
                 settings.Descriptor != m_Editor.m_ProjectFile.Original() ||
                 settings.SDK != m_Preferences.SDK || settings.Python != m_Preferences.Python))
        settings.Stale = true;

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(PropertyUI::Emerald, "%s  /  %s  /  Release", target, identity.Architecture.c_str());
    if (!narrow) ImGui::SameLine();
    if (ImGui::Button("Project Settings..."))
    {
        if (!m_ShowProject) OpenProjectSettings();
        ImGui::SetWindowFocus("Project Settings");
    }
    ImGui::TextWrapped("%s   ·   %s", config.DisplayName().c_str(), m_Editor.m_ProjectPath.filename().generic_u8string().c_str());
    ImGui::TextWrapped("Startup   %s", config.StartScene.generic_u8string().c_str());
    ImGui::BeginDisabled(active);
    const bool columns = !narrow && ImGui::BeginTable("package", 2, ImGuiTableFlags_NoSavedSettings);
    if (columns)
    {
        ImGui::TableSetupColumn("Archive", ImGuiTableColumnFlags_WidthStretch, 0.28f);
        ImGui::TableSetupColumn("Destination", ImGuiTableColumnFlags_WidthStretch, 0.72f);
        ImGui::TableNextColumn();
    }
    ImGui::TextUnformatted("Package name");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##package-name", &m_PackageName);
    if (columns) ImGui::TableNextColumn();
    SetupPathField("Destination", m_ExportPath, "Choose a folder outside the project");
    if (columns) ImGui::EndTable();
    ImGui::EndDisabled();

    const auto alphanumeric = [](char c)
    {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    const bool name = !m_PackageName.empty() && alphanumeric(m_PackageName.front()) &&
                      std::all_of(m_PackageName.begin(), m_PackageName.end(),
                                  [&](char c) { return alphanumeric(c) || c == '_' || c == '-'; });
    const auto destination = Path(m_ExportPath);
    const bool migration = RendererPolicy::RequiresMigration(Project::GetActive()->GetRendererRequests());
    if (migration)
        PropertyUI::Validation("Migrate retired OpenGL settings in Project Settings before exporting.");
    else if (!identity.ExportSupported)
        PropertyUI::Validation("Standalone export is unavailable on this target.");
    else if (!name)
        PropertyUI::Validation("Start with a letter or digit. Use letters, digits, hyphens or underscores.");
    else if (!destination.is_absolute() && !m_ExportPath.empty())
        PropertyUI::Validation("Choose an absolute destination.");

    ImGui::Separator();
    ImGui::TextWrapped("Saved files only. Export rebuilds assigned scripts. Declare paths loaded by script below.");
    if (plan)
    {
        ImGui::TextWrapped("%zu files  /  ~%.2f MiB unpacked  /  %zu blockers", plan->Included,
                           double(plan->Bytes) / 1048576.0, std::max(plan->Blockers.size(), plan->Ambiguous));
        if (!settings.Stale && !plan->Blockers.empty())
            PropertyUI::Validation(plan->Blockers.front().c_str());
        if (plan->Blockers.size() > 1 && ImGui::TreeNode("All blockers"))
        {
            for (const auto &message : plan->Blockers) ImGui::TextWrapped("%s", message.c_str());
            ImGui::TreePop();
        }
        if (settings.Stale) PropertyUI::Validation("Review is stale. Refresh before saving or exporting.");
        else if (!plan->Ambiguous && plan->Blockers.empty())
            ImGui::TextWrapped("%s", plan->Saved ? "Selection saved. Inputs are verified again on export." :
                                                  "Review the changes and save this selection to export.");
    }
    const auto *report = SetupReport(SetupOperation::Export);
    const bool sameInputs = report && report->Request.Review == ReviewAction::None &&
                            report->Request.PackageName == m_PackageName &&
                            report->Request.Artifact.parent_path() == destination;
    const bool ready = plan && !settings.Stale && !plan->Ambiguous && plan->Blockers.empty();
    if (!active)
    {
        const bool canStart = identity.ExportSupported && name && !migration && Availability(EditorAction::StartTool);
        ImGui::BeginDisabled(!canStart);
        const char *refresh = !plan ? "Review files" : "Refresh";
        if (!ready ? PropertyUI::PrimaryButton(refresh) : ImGui::Button(refresh))
            StartSetup(SetupOperation::Export, m_PackageName, destination, ReviewAction::Refresh);
        PropertyUI::WrapButton("Save selection");
        const bool save = ready && !plan->Saved;
        ImGui::BeginDisabled(!save);
        if (save ? PropertyUI::PrimaryButton("Save selection") : ImGui::Button("Save selection"))
            StartSetup(SetupOperation::Export, m_PackageName, destination, ReviewAction::Save);
        ImGui::EndDisabled();
        if (settings.Editing)
        {
            PropertyUI::WrapButton("Revert");
            if (ImGui::Button("Revert"))
            {
                settings.Editing = false;
                settings.Stale = true;
                StartSetup(SetupOperation::Export, m_PackageName, destination, ReviewAction::Refresh);
            }
        }
        const char *action = sameInputs && !report->Success ? "Retry" : "Export";
        PropertyUI::WrapButton(action);
        const bool canExport = ready && plan->Saved && destination.is_absolute() && !(sameInputs && report->Success);
        ImGui::BeginDisabled(!canExport);
        if (canExport ? PropertyUI::PrimaryButton(action) : ImGui::Button(action))
        {
            const auto packageName = m_PackageName;
            Guard(OperationIntent::Export, [this, packageName, destination]
            {
                // A guard save changes the bytes the user just reviewed.
                if (!m_Documents.Results().empty())
                    return StartSetup(SetupOperation::Export, packageName, destination, ReviewAction::Refresh);
                return StartSetup(SetupOperation::Export, packageName, destination);
            });
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
    }
    ToolStatus(SetupOperation::Export, sameInputs);
    if (!active && report && !sameInputs && report->Request.Review == ReviewAction::None &&
        report->Operation == m_PinnedSetupOperation && ImGui::Button("Use attempted inputs"))
    {
        m_PackageName = report->Request.PackageName;
        m_ExportPath = report->Request.Artifact.parent_path().generic_u8string();
    }
    if (!active && report && !report->Success && m_Report.Operation == report->Operation &&
        report->Outcome == ToolOutcome::Failed && report->Recovery == ToolRecovery::Retry)
    {
        const auto start = m_Report.Output.rfind("Hazel: ");
        if (start != std::string::npos) PropertyUI::Validation(m_Report.Output.c_str() + start);
    }
    BuildContents();
    ImGui::End();
}
void AuthoringPanel::BuildContents()
{
    auto &settings = m_BuildSettings;
    const auto *plan = settings.Review.get();
    const bool busy = m_Tools.Busy();
    ImGui::Separator();
    if (!plan)
    {
        ImGui::TextWrapped("Review files to inspect dependencies and choose additional scenes or files. "
                           "Review does not build scripts or save documents.");
        if (settings.Stale && !busy && ImGui::Button("Review without saved choices"))
        {
            settings.Include.clear();
            settings.Exclude.clear();
            settings.Editing = true;
            StartSetup(SetupOperation::Export, m_PackageName, Path(m_ExportPath), ReviewAction::Refresh);
        }
        return;
    }
    ImGui::BeginDisabled(busy);
    ImGui::TextUnformatted("Dynamic content");
    const float width = ImGui::GetContentRegionAvail().x;
    const float includeWidth = ImGui::CalcTextSize("Include").x + ImGui::GetStyle().FramePadding.x * 2;
    const bool stack = width < ImGui::GetFontSize() * 19;
    ImGui::SetNextItemWidth(stack ? -1.f : width - includeWidth - ImGui::GetStyle().ItemSpacing.x);
    const bool submit = ImGui::InputTextWithHint("##dynamic", "Assets/Scenes/Level.hazel", &settings.Path,
                                                 ImGuiInputTextFlags_EnterReturnsTrue);
    if (!stack) ImGui::SameLine();
    ImGui::BeginDisabled(settings.Path.empty());
    if ((ImGui::Button("Include") || submit) && !settings.Path.empty())
    {
        settings.Choose(settings.Path, true);
        settings.Path.clear();
    }
    ImGui::EndDisabled();
    if (!settings.Include.empty() || !settings.Exclude.empty())
    {
        const auto count = settings.Include.size() + settings.Exclude.size();
        if (ImGui::TreeNode("dynamic-choices", "%zu choices%s", count, settings.Editing ? " (draft)" : ""))
        {
            for (auto *choices : {&settings.Include, &settings.Exclude})
            {
                for (auto it = choices->begin(); it != choices->end();)
                {
                    ImGui::PushID(it->c_str());
                    const bool reset = ImGui::SmallButton("Remove");
                    ImGui::SameLine();
                    ImGui::TextWrapped("%s   %s", choices == &settings.Include ? "Include" : "Exclude", it->c_str());
                    ImGui::PopID();
                    if (reset)
                    {
                        it = choices->erase(it);
                        settings.Stale = settings.Editing = true;
                    }
                    else ++it;
                }
            }
            if (ImGui::Button("Clear choices"))
            {
                settings.Include.clear();
                settings.Exclude.clear();
                settings.Stale = settings.Editing = true;
            }
            ImGui::TreePop();
        }
    }
    ImGui::EndDisabled();

    const float comboWidth = ImGui::GetFontSize() * 9;
    ImGui::SetNextItemWidth(stack ? -1.f : comboWidth);
    settings.Refilter |= ImGui::Combo("##filter", &settings.Filter,
                                      "Included\0Decide\0Changes\0Excluded\0All files\0");
    if (!stack) ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    settings.Refilter |= ImGui::InputTextWithHint("##search", "Search path or reason", &settings.Search);
    if (settings.Refilter)
    {
        settings.Matches.clear();
        const auto matches = [&](const std::string &text) {
            return ImStristr(text.c_str(), nullptr, settings.Search.c_str(), nullptr) != nullptr;
        };
        for (size_t index = 0; index < plan->Files.size(); ++index)
        {
            const auto &file = plan->Files[index];
            if ((settings.Filter == 0 && index >= plan->Included) ||
                (settings.Filter == 1 && !file.Ambiguous) ||
                (settings.Filter == 2 && file.Change.empty()) ||
                (settings.Filter == 3 && file.Kind != "excluded" && !file.Ambiguous))
                continue;
            if (settings.Search.empty() || matches(file.Source) || matches(file.Destination) || matches(file.Reason))
                settings.Matches.push_back(static_cast<int>(index));
        }
        settings.Selected = settings.Matches.empty() ? -1 : settings.Matches.front();
        settings.Refilter = false;
    }
    const float line = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("Game files", {0, std::max(line * 4, ImGui::GetContentRegionAvail().y - line * 5)}, true))
    {
        if (settings.Matches.empty()) ImGui::TextWrapped("No matching files");
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(settings.Matches.size()), line);
        while (clipper.Step())
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            {
                const int id = settings.Matches[row];
                const auto &file = plan->Files[id];
                ImGui::PushID(id);
                if (ImGui::Selectable("##entry", settings.Selected == id)) settings.Selected = id;
                ImGui::SameLine();
                const auto &label = file.Change.empty() ? file.Kind : file.Change;
                ImGui::TextColored(file.Ambiguous ? ImVec4{1.f,.7f,.4f,1.f} : PropertyUI::Emerald, "%s", label.c_str());
                ImGui::SameLine(ImGui::GetFontSize() * 5.2f);
                ImGui::TextUnformatted((file.Source.empty() ? file.Destination : file.Source).c_str());
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
    if (settings.Selected >= 0)
    {
        const auto &file = plan->Files[settings.Selected];
        if (file.Ambiguous)
        {
            ImGui::BeginDisabled(busy);
            if (ImGui::Button("Include file")) settings.Choose(file.Source, true);
            PropertyUI::WrapButton("Exclude file");
            if (ImGui::Button("Exclude file")) settings.Choose(file.Source, false);
            if (settings.Include.count(file.Source)) ImGui::TextUnformatted("Marked for inclusion");
            if (settings.Exclude.count(file.Source)) ImGui::TextUnformatted("Marked for exclusion");
            ImGui::EndDisabled();
        }
        if (!file.Source.empty())
            ImGui::TextWrapped("%s   %s", file.Root.empty() ? "Project" : file.Root.c_str(), file.Source.c_str());
        if (file.Kind == "removed")
            ImGui::TextWrapped("Removed   %s", file.Destination.c_str());
        else if (!file.Destination.empty())
            ImGui::TextWrapped("%s   %llu bytes   %s", file.Kind.c_str(),
                               static_cast<unsigned long long>(file.Bytes), file.Destination.c_str());
        ImGui::TextWrapped("%s", file.Reason.c_str());
    }
    if (ImGui::TreeNode("Details"))
    {
        ImGui::TextWrapped("Plan   %s", plan->ID.c_str());
        if (settings.Selected >= 0 && !plan->Files[settings.Selected].Digest.empty())
            ImGui::TextWrapped("Input SHA-256   %s", plan->Files[settings.Selected].Digest.c_str());
        ImGui::TreePop();
    }
}
void AuthoringPanel::OpenScript(const std::filesystem::path &path)
{
    if (!Require(EditorAction::EditAsset))
        return;
    bool launched = m_Preferences.ScriptEditor.empty()
                        ? FileDialogs::OpenPath(path.generic_u8string())
                        : Process::Launch(Path(m_Preferences.ScriptEditor), {path.generic_u8string()});
    if (!launched)
        m_Editor.ActionFailed("Cannot open script. Configure an external editor in Edit > Editor "
                              "Preferences; source was preserved.");
}
void AuthoringPanel::OpenSkeletalGraph(const std::filesystem::path& path)
{
    Guard(OperationIntent::OpenSkeletalGraph, [this, path] {
        m_SkeletalGraph.Open(Project::GetActive()->GetAssets(), path);
        m_DocumentFocus = m_ActiveDocument = EditorDocument::SkeletalGraph;
        return true;
    });
}
void AuthoringPanel::SelectAsset(const std::filesystem::path &path)
{
    if (!Require(EditorAction::OpenAsset))
        return;
    if (path.extension() == ".cs")
    {
        OpenScript(path);
        return;
    }
    if(path.extension()==".ttf" || path.extension()==".otf") {
        if(Require(EditorAction::EditAsset))m_Fonts.BeginCreate(path);return;
    }
    if (path.extension() == ".glb" || path.extension() == ".gltf" || path.extension() == ".hdr")
    {
        const auto reference = Project::MakeAssetReference(Project::GetAssetDirectory(), path);
        if (reference.is_absolute())
        {
            ImportDroppedSource(path);
            return;
        }
        if (path.extension() == ".hdr")
        {
            if (Require(EditorAction::EditAsset))
                m_Environments.BeginCreate(reference.parent_path(), false, reference, true);
        }
        else
            BeginImport(reference.parent_path(), path);
        return;
    }
    if(path.extension()==".himport"){m_MeshReference=Project::MakeAssetReference(Project::GetAssetDirectory(),path);m_ShowMesh=true;return;}
    if(path.extension()==".hmesh"){m_MeshReference=Project::MakeAssetReference(Project::GetAssetDirectory(),path);m_ShowMesh=true;return;}
    if(path.extension()==".henv"){Guard(OperationIntent::OpenEnvironment,[this,path]{if(!m_Environments.Open(path))return false;m_ActiveDocument=EditorDocument::Environment;return true;});return;}
    if (path.extension() == ".hmat")
    {
        auto assets = Project::GetActive()->GetAssets();
        const auto reference = path.is_absolute() ? path.lexically_relative(assets->Root()) : path;
        if (m_Materials.HasDocument() && std::filesystem::u8path(m_Materials.Name()) == reference)
        {
            m_Materials.Show();
            m_DocumentFocus = m_ActiveDocument = EditorDocument::Material;
            return;
        }
        Guard(OperationIntent::OpenMaterial, [this, path] {
            if (!m_Materials.Open(path))
                return false;
            m_ActiveDocument = EditorDocument::Material;
            return true;
        });
        return;
    }
    if(path.extension()==".hstyle") {Guard(OperationIntent::OpenUIStyle,[this,path]{if(!m_Styles.Open(path))return false;m_ActiveDocument=EditorDocument::UIStyle;return true;});return;}
    if(path.extension()==".hfont") {
        Guard(OperationIntent::OpenFontFamily,[this,path]{if(!m_Fonts.Open(path))return false;m_ActiveDocument=EditorDocument::FontFamily;return true;});return;
    }
    if (path.extension() == ".hskgraph")
    {
        const auto reference = path.is_absolute() ? path.lexically_relative(Project::GetAssetDirectory()) : path;
        if (m_SkeletalGraph.HasDocument() && reference == m_SkeletalGraph.Reference())
        {
            m_DocumentFocus = m_ActiveDocument = EditorDocument::SkeletalGraph;
            return;
        }
        OpenSkeletalGraph(path);
        return;
    }
    if (path.extension() == ".hsgraph")
    {
        Guard(OperationIntent::OpenSpriteGraph, [this, path] {
            m_SpriteGraph.Open(path);
            m_ActiveDocument = EditorDocument::SpriteGraph;
            return true;
        });
        return;
    }
    if (path.extension() == ".hsprites")
    {
        Guard(OperationIntent::OpenSheet,
              [this, path]
              {
                  if (!m_Sprites.Open(path))
                      return false;
                  m_ActiveDocument = EditorDocument::Sheet;
                  return true;
              });
        return;
    }
    if (path.extension() == ".hazel")
    {
        Guard(OperationIntent::OpenScene, [this, path] { return m_Editor.OpenScene(path); });
        return;
    }
    if (path.extension() != ".hprefab")
        return;
    Guard(OperationIntent::OpenPrefab,
          [this, path]
          {
              try
              {
                  auto relative = Project::MakeAssetReference(Project::GetAssetDirectory(), path);
                  FileDocument file;file.Open(path,true);
                  auto scene = Prefab::Load(Project::GetAssetDirectory(), relative, true);
                  file.Check();
                  auto saved = SceneSerializer(scene).CaptureAuthoredState();
                  auto transform = Prefab::GetEntity(scene).GetComponent<TransformComponent>();
                  transform.Translation.x = transform.Translation.y = 0;
                  m_PrefabScene = scene;
                  m_PrefabFile=std::move(file);
                  m_PrefabReference = relative.generic_u8string();
                  m_InitialTransform = transform;
                  m_PrefabInspector.FinishUIEdit();
                  m_PrefabHistory.Bind(scene->GetIdentity());
                  m_PrefabHistory.MarkSaved(std::move(saved));
                  m_PrefabInspector.BindHistory(&m_PrefabHistory);
                  m_PrefabInspector.SetContext(scene);
                  m_PrefabInspector.PrefabDocument=true;
                  m_PrefabFit=true;
                  m_PrefabInspector.SetSelectedEntity(Prefab::GetEntity(scene));
                  m_PrefabInspector.EditScript = m_Editor.m_SceneHierarchyPanel.EditScript;
                  m_PrefabInspector.ReportError = [this](const auto &error)
                  { m_Editor.ActionFailed(error); };
                  m_ShowPrefab = true;
                  m_ActiveDocument = EditorDocument::Prefab;
                  return true;
              }
              catch (const std::exception &error)
              {
                  return m_Editor.ActionFailed(error.what());
              }
          });
}
void AuthoringPanel::CreatePrefab(Entity entity)
{
    if (!Require(EditorAction::EditAsset) || !entity || !entity.BelongsTo(m_Editor.m_EditorScene.get()))
        return;
    m_PrefabSourceID = entity.GetUUID();
    m_PrefabSourceScene = m_Editor.m_EditorScene->GetIdentity();
    m_PrefabName = "Prefabs/" + entity.GetName() + ".hprefab";
    m_CreatePrefab = true;
}
void AuthoringPanel::InstantiatePrefab(const std::filesystem::path &path, bool useInspectorTransform)
{
    if (!Require(EditorAction::EditScene))
        return;
    try
    {
        auto& panel=m_Editor.m_SceneHierarchyPanel;
        if(!panel.Structural("Instantiate prefab",[&]{
            auto parent=panel.GetSelectedEntity();
            // The operation runs in the panel's disposable Edit scene.
            auto destination=panel.AuthoringScene();
            for(size_t depth=0;parent&&parent.HasComponent<UIButtonComponent>()&&depth<Scene::MaxDepth;++depth)parent=destination->GetEntityByUUID(destination->GetRelationship(parent).Parent);
            auto relative=Project::MakeAssetReference(Project::GetAssetDirectory(),path);
            auto entity=useInspectorTransform?Prefab::Instantiate(Project::GetAssetDirectory(),relative,*destination,m_InitialTransform):Prefab::Instantiate(Project::GetAssetDirectory(),relative,*destination);
            if(entity.HasComponent<UIRectComponent>()&&parent&&(parent.HasComponent<UIRectComponent>()||parent.HasComponent<UICanvasComponent>()))destination->Reparent(entity,parent,TransformPolicy::KeepLocal);
            return panel.SetSelectedEntity(entity);
        }))m_Editor.ActionFailed("Prefab instantiation rejected; inspect hierarchy diagnostics");
        else {
            m_ActiveDocument=EditorDocument::Scene;
            m_Editor.m_ActionError.clear();
            if(ImGui::GetCurrentContext())ImGui::SetWindowFocus(m_Editor.m_SceneHierarchyPanel.HierarchyVisible?"Scene Hierarchy":"Viewport");
        }
    }
    catch (const std::exception &error)
    {
        m_Editor.ActionFailed(error.what());
    }
}
void AuthoringPanel::Prefabs()
{
    if (m_CreatePrefab)
    {
        ImGui::SetNextWindowPos(
            ImVec2(ImGui::GetMainViewport()->WorkPos.x + 40, ImGui::GetMainViewport()->WorkPos.y + 40),
            ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({560, 340}, ImGuiCond_FirstUseEver);
        ImGui::Begin("Create Prefab", &m_CreatePrefab);
        ImGui::TextWrapped("Include all referenced entities. Native scripts are unsupported.");
        PropertyUI::Text("Asset path inside Assets", "Asset path inside Assets", m_PrefabName);
        if (ImGui::Button("Browse asset folder"))
        {
            auto folder = FileDialogs::SelectFolder();
            if (!folder.empty())
            {
                m_PrefabName = Project::MakeAssetReference(Project::GetAssetDirectory(),
                                                           Path(folder) / Path(m_PrefabName).filename())
                                   .generic_u8string();
            }
        }
        auto source = m_Editor.m_EditorScene->GetIdentity() == m_PrefabSourceScene
                          ? m_Editor.m_EditorScene->GetEntityByUUID(m_PrefabSourceID)
                          : Entity{};
        bool valid = false;
        try
        {
            auto path = Path(m_PrefabName);
            valid = source && Portable(m_PrefabName) && path.extension() == ".hprefab";
        }
        catch (const std::exception &error)
        {
            ImGui::TextWrapped("%s", error.what());
        }
        if (!valid)
            ImGui::TextWrapped("Choose a new .hprefab path inside this project's "
                               "Assets and a valid authored entity.");
        ImGui::BeginDisabled(!valid || !Availability(EditorAction::EditAsset));
        if (ImGui::Button("Create Prefab Asset") && Require(EditorAction::EditAsset))
            try
            {
                if (std::filesystem::exists(
                        Prefab::Resolve(Project::GetAssetDirectory(), Path(m_PrefabName))))
                    throw std::runtime_error(
                        "Prefab destination already exists; choose a new asset path");
                Prefab::Save(Project::GetAssetDirectory(), Path(m_PrefabName), m_Editor.m_EditorScene,
                             source,false,WriteMode::CreateNew);
                m_CreatePrefab = false;
                if (m_Editor.m_ContentBrowserPanel)
                    m_Editor.m_ContentBrowserPanel->Refresh();
                Notify("Prefab created: " + m_PrefabName);
                SelectAsset(Project::GetAssetDirectory() / Path(m_PrefabName));
            }
            catch (const std::exception &error)
            {
                m_Editor.ActionFailed(error.what());
            }
        ImGui::EndDisabled();
        ImGui::End();
    }
    if (!m_ShowPrefab || !m_PrefabScene)
        return;
    ImGui::SetNextWindowPos(
        ImVec2(ImGui::GetMainViewport()->WorkPos.x + 40, ImGui::GetMainViewport()->WorkPos.y + 40),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({570, 590}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Prefab Inspector");
    m_PrefabFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (m_PrefabFocused) {
        if(m_ActiveDocument!=EditorDocument::Prefab){m_Editor.m_UIEdit.Finish(true);m_Editor.m_SceneHierarchyPanel.FinishUIEdit();}
        m_ActiveDocument = EditorDocument::Prefab;
    }
    bool dirty = m_PrefabHistory.Dirty(SceneSerializer(m_PrefabScene).CaptureAuthoredState());
    ImGui::TextWrapped("%s%s", m_PrefabReference.c_str(), dirty ? " * Unsaved" : "");
    if(m_PrefabFile.NeedsBackup())ImGui::TextWrapped("First Save preserves the opened original before writing supported content/defaults. Unresolved references remain authored values.");
    ImGui::TextDisabled("Changes affect new instances only.");
    const auto saveAvailable = Availability(EditorAction::SaveAsset);
    ImGui::BeginDisabled(!saveAvailable);
    if (ImGui::Button("Save Prefab"))
        SaveDocument(
            {EditorDocument::Prefab, m_PrefabScene->GetIdentity(), m_PrefabReference, dirty, {}});
    ImGui::EndDisabled();
    PropertyUI::Help(saveAvailable.Reason);
    ImGui::SameLine();
    if (ImGui::Button("Close Document"))
        Guard(OperationIntent::ClosePrefab,
              [this]
              {
                  ClosePrefab();
                  return true;
              });
    if (!m_PrefabScene)
    {
        ImGui::End();
        return;
    }
    if(ImGui::CollapsingHeader("Prefab hierarchy",ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginChild("Prefab hierarchy view",{0,ImGui::GetFontSize()*12},true);
        m_PrefabInspector.DrawHierarchy();ImGui::EndChild();
    }
    PrefabPreview();
    if(auto selected=m_PrefabInspector.GetSelectedEntity())m_PrefabInspector.DrawAssetProperties(selected);
    else ImGui::TextWrapped("Select an entity in this asset's hierarchy to edit its local properties.");
    ImGui::Separator();
    ImGui::TextUnformatted("Initial instance transform");
    const TransformComponent defaults;
    PropertyUI::Vector("position", "Position", glm::value_ptr(m_InitialTransform.Translation), 3, .1f,
                       glm::value_ptr(defaults.Translation));
    auto rotation = glm::degrees(m_InitialTransform.Rotation);
    if (PropertyUI::Vector("rotation", "Rotation (deg)", glm::value_ptr(rotation), 3, .5f,
                           glm::value_ptr(defaults.Rotation)))
        m_InitialTransform.Rotation = glm::radians(rotation);
    PropertyUI::Vector("scale", "Scale", glm::value_ptr(m_InitialTransform.Scale), 3, .1f,
                       glm::value_ptr(defaults.Scale), "%.2f", {}, .001f, 1000);
    ImGui::BeginDisabled(dirty || !Availability(EditorAction::EditScene));
    PropertyUI::Help("For UI templates, select a Canvas or container. Viewport drops use the saved transform.");
    if (ImGui::Button("Instantiate and Select"))
        InstantiatePrefab(Project::GetAssetDirectory() / Path(m_PrefabReference), true);
    ImGui::EndDisabled();
    if (dirty)
        ImGui::TextWrapped("Save the prefab before instantiating its edits.");
    ImGui::End();
}
void AuthoringPanel::Render()
{
    const bool reviewingAnimation = m_ShowSaveConflict && m_ConflictDocument == EditorDocument::SkeletalGraph;
    SaveConflictControls();
    Preferences();
    Diagnostics();
    About();
    ProjectSettings();
    SceneSettings();
    if (m_Editor.m_EditorScene && dynamic_cast<ScenePresentationCommand*>(m_SceneHistory.Transaction())) {
        auto& scene=*m_Editor.m_EditorScene;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape,false)) m_SceneHistory.Cancel(scene);
        else if (!ImGui::IsAnyItemActive() && !m_SceneHistory.Commit(scene))
            m_Editor.ActionFailed(m_SceneHistory.TakeDiagnostic());
    }
    NewProject();
    Scripts();
    Export();
    Prefabs();
    ImportAssets();
    m_Environments.Render(bool(Availability(EditorAction::EditAsset)));
    if(m_Environments.Focused()){if(m_ActiveDocument!=EditorDocument::Environment)CancelEdits();m_ActiveDocument=EditorDocument::Environment;}
    m_Materials.Render(bool(Availability(EditorAction::EditAsset)));
    if(m_Materials.Focused()){if(m_ActiveDocument!=EditorDocument::Material)CancelEdits();m_ActiveDocument=EditorDocument::Material;}
    m_Styles.Render(bool(Availability(EditorAction::EditAsset)));
    if(m_Styles.Focused()){if(m_ActiveDocument!=EditorDocument::UIStyle)CancelEdits();m_ActiveDocument=EditorDocument::UIStyle;}
    m_Fonts.Render(bool(Availability(EditorAction::EditAsset)));
    if(m_Fonts.Focused()){if(m_ActiveDocument!=EditorDocument::FontFamily)CancelEdits();m_ActiveDocument=EditorDocument::FontFamily;}
    m_Sprites.Render(bool(Availability(EditorAction::EditAsset)));
    if (m_Sprites.Focused()) {if(m_ActiveDocument!=EditorDocument::Sheet)CancelEdits();m_ActiveDocument=EditorDocument::Sheet;}
    else if (!m_Sprites.Visible() && m_ActiveDocument == EditorDocument::Sheet)
        m_DocumentFocus = m_ActiveDocument = EditorDocument::Scene;
    std::optional<SpriteGraphPanel::RunningSample> graphSample;
    auto selected = m_Editor.m_SceneHierarchyPanel.GetSelectedEntity();
    if (m_Editor.m_SceneState == EditorLayer::SceneState::Play && selected &&
        selected.BelongsTo(m_Editor.m_ActiveScene.get()) && selected.HasComponent<SpriteAnimationComponent>())
    {
        const auto& animation = selected.GetComponent<SpriteAnimationComponent>();
        if (animation.ResolvedGraph && animation.Graph == m_SpriteGraph.Reference())
            graphSample = SpriteGraphPanel::RunningSample{selected.GetName(), animation.GraphInstance.Active,
                                                          animation.Resolved, animation.Playback.Frame};
    }
    const auto target = AssignmentTarget();
    const std::string graphTarget = target.Lifetime && selected
        ? selected.GetName() + " (#" + std::to_string(target.Entity) + ")" : "";
    m_SpriteGraph.Render(bool(Availability(EditorAction::EditAsset)), bool(Availability(EditorAction::SaveAsset)),
                         graphTarget, graphSample);
    if (m_SkeletalGraph.HasDocument())
    {
        m_SkeletalGraph.Render(m_Editor.m_ActiveScene.get(), selected, bool(Availability(EditorAction::EditAsset)));
        if (m_SkeletalGraph.Focused()) {
            if (m_ActiveDocument!=EditorDocument::SkeletalGraph) {
                m_Editor.m_SceneHierarchyPanel.FinishUIEdit();
                m_PrefabInspector.FinishUIEdit();
            }
            m_ActiveDocument = EditorDocument::SkeletalGraph;
        }
    }
    if (m_SpriteGraph.Focused())
    {
        if (m_ActiveDocument != EditorDocument::SpriteGraph) CancelEdits();
        m_ActiveDocument = EditorDocument::SpriteGraph;
    }
    HistoryFeedback(m_SceneHistory);HistoryFeedback(m_PrefabHistory);
    // Keep Save All or a deferred transition pending behind its conflict.
    // One Escape must never resolve both modals.
    if (!reviewingAnimation) DocumentGuard();
    ApplyDocumentFocus();
    m_Console.ExitRequested = m_ExitAfterJob;
    m_Console.CapturePreferenceAvailable = m_PreferenceRecovery.empty();
    DrawProblems();
    m_Console.Render();
    if (m_Editor.m_Console->CaptureLevel != m_Console.CaptureLevel)
    {
        m_Editor.m_Console->CaptureLevel = m_Console.CaptureLevel;
        m_Draft.ConsoleCapture = m_Console.CaptureLevel;
        Log::SetObserverLevel(m_Editor.m_Console.get(),
                              static_cast<spdlog::level::level_enum>(m_Console.CaptureLevel));
    }
    if (m_Console.CancelExit)
    {
        m_ExitAfterJob = false;
        m_Console.CancelExit = false;
    }
    if (m_Console.SaveCapture)
    {
        m_Console.SaveCapture = false;
        if (!m_PreferenceRecovery.empty())
        {
            m_Editor.ActionFailed("Resolve recovered preferences in Edit > Preferences before "
                                  "saving Console capture.");
            return;
        }
        try
        {
            auto preferences = m_Preferences;
            preferences.ConsoleCapture = m_Console.CaptureLevel;
            preferences.Save();
            m_Preferences = preferences;
            m_Draft.ConsoleCapture = preferences.ConsoleCapture;
            Notify("Console capture preference saved.");
        }
        catch (const std::exception &error)
        {
            m_Editor.ActionFailed(error.what());
        }
    }
}
} // namespace Hazel
