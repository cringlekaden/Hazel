#include "UI/CameraExposureUI.h"
#include "AuthoringPanel.h"
#include "AuthoringReadiness.h"
#include "EditorLayer.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Core/BuildIdentity.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Project/ProjectCreation.h"
#include "Hazel/Project/ProjectSerializer.h"
#include "Hazel/Project/ScriptSource.h"
#include "Hazel/Renderer/Renderer.h"
#include "Hazel/Scene/Prefab.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "Hazel/Utils/Process.h"
#include "LoadingUI.h"
#include "UI/PropertyUI.h"
#include <ImGuizmo.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <limits>
#include <misc/cpp/imgui_stdlib.h>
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
AuthoringPanel::AuthoringPanel(EditorLayer &editor) : m_Editor(editor), m_Console(editor.m_Console)
{
    m_Console.DocumentProblems=[this]{RecoveryControls();};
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
    Application::Get().GetWindow().SetVSync(m_Preferences.VSync);
    if(!m_State->Diagnostic.empty())Notify(m_State->Diagnostic,spdlog::level::warn);
    RefreshSDK();
    RefreshSDK(true);
    ImGui::GetIO().FontGlobalScale = m_Preferences.UIScale*std::clamp(Application::Get().GetWindow().GetContentScale(),.75f,2.f);
    m_Editor.m_ShowPhysicsColliders = m_Preferences.ShowColliders;
    auto &style = ImGui::GetStyle();
    style.FramePadding = {6, 4};
    style.ItemSpacing = {6, 6};
    style.CellPadding = {4, 3};
    style.FrameRounding = 2;
    style.GrabRounding = 2;
    style.Colors[ImGuiCol_HeaderActive] = {.20f, .30f, .38f, 1};
    if (!m_PreferenceRecovery.empty())
        Notify(m_PreferenceRecovery,spdlog::level::warn);
}
ActionAvailability AuthoringPanel::Availability(EditorAction action) const
{
    if(m_Editor.m_Loading && m_Editor.m_Loading->Busy() && !m_Editor.m_Loading->Running() && action!=EditorAction::Browse)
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
    m_SceneHistory.MarkSaved(SceneText());
    m_Editor.m_SceneHierarchyPanel.BindHistory(&m_SceneHistory);
    m_Editor.m_SceneHierarchyPanel.BeforeStructure=[this]{m_Editor.m_UIEdit.Finish(true);m_Editor.m_HoveredEntity={};};
    m_PrefabInspector.BeforeStructure=[this]{m_Editor.m_UIEdit.Finish(true);m_Editor.m_HoveredEntity={};};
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
void AuthoringPanel::BindProject()
{
    ++m_ProjectGeneration;
    m_UIBindings.Values=Project::GetActive()?Project::GetActive()->GetUIBindings():GameUI::UIBindings::Defaults();m_UIBindings.CancelCapture();
    m_RenderingDraft=Project::GetActive()?Project::GetActive()->GetRendererRequests():RuntimeRendererRequests{};
    m_RenderingAuthored=Project::GetActive()&&Project::GetActive()->GetConfig().Rendering.has_value();
    if(!RenderingRestartReason().empty())Notify(RenderingRestartReason(),spdlog::level::info);
    auto availability = [this](EditorAction action) { return Availability(action); };
    m_Editor.m_SceneHierarchyPanel.Availability = availability;
    m_PrefabInspector.Availability = availability;
    m_PrefabInspector.EditOperation = EditorAction::EditAsset;
    if (m_Editor.m_ContentBrowserPanel)
        m_Editor.m_ContentBrowserPanel->Availability = availability;
    m_Editor.m_SceneHierarchyPanel.OpenAsset = [this](const auto &path) { SelectAsset(path); };
    m_PrefabInspector.OpenAsset = m_Editor.m_SceneHierarchyPanel.OpenAsset;
    if (m_Editor.m_ContentBrowserPanel)
        m_Editor.m_ContentBrowserPanel->SelectAsset = [this](auto &path) { SelectAsset(path); };
    if (Project::GetActive())
        m_Sprites.Bind(Project::GetActive()->GetAssets());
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
    m_Environments.Prepare=[this](const auto &r){PrepareEnvironment(r);};
    m_Environments.Busy=[this]{return m_Tools.Busy();};m_Environments.Cancel=[this]{m_Tools.Cancel();};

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
    m_Sprites.TargetName = [this]
    {
        const auto target = AssignmentTarget();
        auto entity = target.Entity ? m_Editor.m_EditorScene->GetEntityByUUID(target.Entity) : Entity{};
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
        m_Editor.m_ContentBrowserPanel->ImportTexture = [this]
        {
            if (Require(EditorAction::EditAsset))
                m_Sprites.BeginImport();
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
            if (!entity.HasComponent<SpriteRendererComponent>())
                entity.AddComponent<SpriteRendererComponent>();
            if (!entity.HasComponent<SpriteAnimationComponent>())
                entity.AddComponent<SpriteAnimationComponent>();
            entity.GetComponent<SpriteAnimationComponent>().DefaultClip = reference;
            entity.GetComponent<SpriteAnimationComponent>().ResetRuntime();
            m_Editor.m_ActionError.clear();
            return true;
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
    m_PrefabHistory.Bind(0);
    m_ShowPrefab = false;
    m_CreatePrefab = false;
    m_PrefabSourceID = m_PrefabSourceScene = 0;
    m_ActiveDocument = EditorDocument::Scene;
    if (m_ShowProject)
    {
        const auto &config = Project::GetActive()->GetConfig();
        m_ProjectName = config.Name;
        m_SceneDefaultsDraft=config.SceneDefaults;
        m_ScriptProject = config.ScriptProject;
        m_SaveNamespace = config.SaveNamespace;
        m_Startup = config.StartScene.generic_u8string();
        m_AssetDirectory = config.AssetDirectory.generic_u8string();
        m_Module = config.ScriptModulePath.generic_u8string();
    }
    MarkSceneSaved();
    RememberProject();
    if(!m_MissingProject.empty()){m_PreviousWorkspace=m_MissingProject;m_MissingProject.clear();}
    m_WorkspaceProject=m_Editor.m_ProjectPath;
    m_Workspace=m_State->LoadWorkspace(m_WorkspaceProject);
    if(!m_Workspace.HasNavigation)m_Workspace.Navigation=Project::GetActive()->GetConfig().SceneDefaults.Navigation;
    if(m_Workspace.Scene.empty() && !m_Editor.m_EditorScenePath.empty())SceneOpened();
    if(m_Editor.m_ContentBrowserPanel)m_Editor.m_ContentBrowserPanel->Visible=(m_State->Session.Panels&4)!=0;
    RestoreWorkspace(false);
    m_State->Session.LastProject=m_WorkspaceProject.generic_u8string();
    try{m_State->SaveSession();}catch(const std::exception& error){m_PersistenceError=error.what();Notify(m_PersistenceError,spdlog::level::warn);}
}
void AuthoringPanel::ValidatePython()
{
    if (m_Tools.Busy())
        return;
    Start("Validate Python", {});
}
void AuthoringPanel::RefreshSDK(bool draft)
{
    if (draft)
    {
        m_DraftSDK = HazelSDK::Discover(Path(m_Draft.SDK));
        m_CheckedDraftSDK = m_Draft.SDK;
    }
    else
        m_SDK = HazelSDK::Discover(Path(m_Preferences.SDK));
}
void AuthoringPanel::UseAutomaticSDK()
{
    m_Draft.SDK.clear();
    RefreshSDK(true); // Draft only; Apply and Save is the explicit persistence boundary.
}
void AuthoringPanel::Preflight(bool exporting)
{
    if (!m_Tools.Busy())
        Start("Toolchain readiness",
              {"authoring-preflight", "--config", BuildIdentity::Current().ToolConfiguration(), "--operation", exporting ? "export" : "scripts"});
}
void AuthoringPanel::Notify(const std::string &message, spdlog::level::level_enum level)
{
    Log::GetClientLogger()->log(spdlog::source_loc{"Authoring", 0, ""}, level, "{}", message);
}
void AuthoringPanel::Start(std::string label, std::vector<std::string> args,
                           ToolCompletion completion, std::filesystem::path target)
{
    if (!args.empty() && (args[0] == "script-build" || args[0] == "editor-export") &&
        !Require(EditorAction::StartTool))
        return;
    if (!args.empty() && args[0] == "new-project" && !Require(EditorAction::CreateProject))
        return;
    if(!args.empty() && (args[0]=="script-build" || args[0]=="editor-export" || args[0]=="authoring-preflight")) {
        try { m_Editor.m_ProjectFile.Check(); }
        catch(const std::exception& error){m_Editor.ActionFailed(error.what());return;}
    }
    RefreshSDK();
    if (!args.empty() && !m_SDK)
    {
        m_Editor.ActionFailed(m_SDK.Diagnostic + " Edit > Editor Preferences > Hazel source SDK. " +
                              HazelSDK::SetupInstructions());
        return;
    }
    ToolRequest request{Path(m_Preferences.Python),
                        m_SDK.Root.is_absolute() ? m_SDK.Root : std::filesystem::path{},
                        m_Editor.m_ProjectPath, std::move(args), std::move(label)};
    request.Generation = m_ProjectGeneration;
    request.Completion = completion;
    request.Target = std::move(target);
    if (!request.Arguments.empty() && request.Arguments[0] == "script-build" &&
        Project::GetActive())
        request.Artifact = std::filesystem::absolute(
            Project::GetAssetFileSystemPath(Project::GetActive()->GetConfig().ScriptModulePath));
    else if (completion == ToolCompletion::OpenCreatedProject)
        request.Artifact = request.Target;
    if (!m_Tools.Start(std::move(request)))
        m_Editor.ActionFailed("A tool operation is already running");
}
void AuthoringPanel::Tick(double timestep)
{
    if(m_RestoreAssetsPending && !m_Documents.Pending() && !m_Tools.Busy())RestoreWorkspace(false);
    AdvanceProbeBake();
    m_Sprites.Tick(timestep);
    m_StateClock+=std::isfinite(timestep)?std::clamp(timestep,0.,1.):0.;
    if(m_StateClock-m_StatePolled<.5)return;
    m_StatePolled=m_StateClock;
    CaptureWorkspace();
    const auto snapshot=EditorState::Encode(m_State->Session)+EditorState::Encode(m_Workspace);
    if(snapshot!=m_PendingState){m_PendingState=snapshot;m_StateChanged=m_StateClock;}
    else if(snapshot!=m_WrittenState && m_StateClock-m_StateChanged>=1){FlushWorkspace();m_WrittenState=snapshot;}
    ImGui::GetIO().FontGlobalScale=m_Preferences.UIScale*std::clamp(Application::Get().GetWindow().GetContentScale(),.75f,2.f);
}
void AuthoringPanel::PollTools()
{
    m_Editor.m_Console->Pump();
    const ToolOwner owner{m_ProjectGeneration, m_Editor.m_ProjectPath};
    if (!m_Tools.Poll(m_Report, &owner))
        return;
    if (m_Report.Request.Completion == ToolCompletion::ApplyReflectionBake && !m_Report.Success)
        FinishProbeBake(false);
    if (m_Report.Success)
    {
        try
        {
            if(!m_Report.Request.Arguments.empty() && (m_Report.Request.Arguments[0]=="script-build" || m_Report.Request.Arguments[0]=="editor-export"))
                m_Editor.m_ProjectFile.Check();
            if (m_Report.Request.Completion == ToolCompletion::ReloadScripts) {
                if(!Require(EditorAction::ReloadScripts))throw std::runtime_error("Assembly follow-up is unavailable; previous domain retained");
                ScriptEngine::Init(Project::GetAssetFileSystemPath(Project::GetActive()->GetConfig().ScriptModulePath));
            }
            else if (m_Report.Request.Completion == ToolCompletion::ApplyReflectionBake)
                FinishProbeBake(true);
            else if(m_Report.Request.Completion==ToolCompletion::RefreshImportedAssets){
                if(Project::GetActive())Project::GetActive()->GetAssets()->Refresh();
                if(m_Editor.m_ContentBrowserPanel){m_Editor.m_ContentBrowserPanel->Refresh();m_Editor.m_ContentBrowserPanel->Reveal(m_Report.Request.Artifact);}
                m_ImportError.clear();m_ShowImport=false;
            }
            else if (m_Report.Request.Completion == ToolCompletion::OpenCreatedProject)
            {
                m_ShowNew = false;
                if (!m_Editor.OpenProject(m_Report.Request.Target))
                    throw std::runtime_error("Project created, but opening failed: " +
                                             m_Editor.m_ActionError);
            }
        }
        catch (const std::exception &error)
        {
            m_Report.Success = false;
            m_Report.Outcome = ToolOutcome::Failed;
            m_Report.Output += "\nEditor follow-up failed: " + std::string(error.what());
            m_Editor.m_Console->Finish(m_Report.Operation, m_Report.Outcome, m_Report.ExitCode,
                                       m_Report.Output);
            m_Editor.ActionFailed(error.what());
        }
    }
    if(!m_Report.Request.NativeExecutable.empty()&&!m_Report.Success)m_ImportError=m_Report.Output;
    if (m_ExitAfterJob)
    {
        m_ExitAfterJob = false;
        RequestClose();
    }
}
bool AuthoringPanel::Ready(bool exporting) const
{
    if (exporting && !BuildIdentity::Current().ExportSupported) return false;
    return !m_Tools.Busy() && m_Report.Success && !m_Tools.Request().Arguments.empty() &&
           m_Tools.Request().Arguments[0] == "authoring-preflight" &&
           (!exporting || m_Tools.Request().Arguments.back() == "export") &&
           m_Tools.Request().Python == Path(m_Preferences.Python) &&
           m_Tools.Request().SDK == m_SDK.Root && m_Report.Python && bool(m_SDK);
}
void AuthoringPanel::ToolStatus(bool exporting)
{
    ImGui::TextWrapped("Python: %s", m_Report.Python.Executable.empty()
                                         ? "Not validated"
                                         : m_Report.Python.Executable.generic_u8string().c_str());
    if (m_Report.Python)
        ImGui::TextWrapped("%s | %s", m_Report.Python.Version.c_str(), m_Report.Python.Source.c_str());
    else
        ImGui::TextWrapped("%s", m_Report.Python.Error.empty()
                                     ? "Python 3.9+ is required for tooling. Editing and "
                                       "precompiled Play remain available."
                                     : m_Report.Python.Error.c_str());
    PropertyUI::ReadOnly("sdk-state", "Source SDK", m_SDK.Status());
    PropertyUI::ReadOnly("sdk-effective", "Effective location", m_SDK.Root.empty() ? "None" : m_SDK.Root.generic_u8string().c_str());
    PropertyUI::ReadOnly("sdk-source", "Discovery source", m_SDK.Source.c_str());
    ImGui::TextWrapped("%s", m_SDK.Diagnostic.c_str());
    if (!m_SDK)
        ImGui::TextWrapped("%s", HazelSDK::SetupInstructions());
    ImGui::TextWrapped("Script authoring also needs the SDK's built ScriptCore "
                       "and Mono/.NET targeting pack. "
                       "Export builds Release with the host C++ compiler. "
                       "Failures appear in Console.");
    if (ImGui::Button("Configure Python / SDK"))
    {
        m_Draft = m_Preferences;
        RefreshSDK(true);
        m_ShowPreferences = true;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(m_Tools.Busy());
    if (ImGui::Button("Check readiness"))
        Preflight(exporting);
    ImGui::EndDisabled();
}
void AuthoringPanel::RequestClose()
{
    if (m_Documents.Pending())
        return;
    if (m_Tools.Busy())
    {
        m_ExitAfterJob = true;
        m_Console.Show();
        return;
    }
    Guard(OperationIntent::CloseEditor,
          []
          {
              Application::Get().Close();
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
        if(ImGui::IsKeyPressed(ImGuiKey_Z,false)){if(viewportFocused||sceneFocused)m_ActiveDocument=EditorDocument::Scene;else if(prefabFocused)m_ActiveDocument=EditorDocument::Prefab;UndoRedo(io.KeyShift);return;}
        if(ImGui::IsKeyPressed(ImGuiKey_Y,false)){if(viewportFocused||sceneFocused)m_ActiveDocument=EditorDocument::Scene;else if(prefabFocused)m_ActiveDocument=EditorDocument::Prefab;UndoRedo(true);return;}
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
void AuthoringPanel::FileMenu()
{
    if (ImGui::MenuItem("New Project...", nullptr, false,
                        bool(Availability(EditorAction::CreateProject))))
    {
        m_ShowNew = true;
        if(m_Destination.empty()&&!m_Editor.m_ProjectPath.empty())m_Destination=(m_Editor.m_ProjectPath.parent_path().parent_path()/m_Identifier).generic_u8string();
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
        ImGui::TextDisabled("Prefab/sheet: Save in place; Save As needs new identity");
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
        if(ImGui::BeginMenu("Authoring readiness")){Readiness();ImGui::EndMenu();}
        bool project = bool(Project::GetActive());
        if(ImGui::MenuItem("Scene Settings...",nullptr,false,bool(Availability(EditorAction::EditScene)))) {
            m_ShowSceneSettings=true;m_PresentationScene=0;
        }
        if (ImGui::MenuItem("Project Settings...", nullptr, false, project))
        {
            auto &config = Project::GetActive()->GetConfig();
            m_ProjectName = config.Name;
        m_SceneDefaultsDraft=config.SceneDefaults;
            m_ScriptProject = config.ScriptProject;
        m_SaveNamespace = config.SaveNamespace;
            m_Startup = config.StartScene.generic_u8string();
            m_AssetDirectory = config.AssetDirectory.generic_u8string();
            m_Module = config.ScriptModulePath.generic_u8string();
            m_UIBindings.Values=Project::GetActive()->GetUIBindings();m_UIBindings.CancelCapture();
            m_ShowProject = true;
            m_ProjectChoicesLoaded = false;
        }
        if (ImGui::MenuItem("Create Script...", nullptr, false,
                            bool(Availability(EditorAction::EditAsset))))
            m_ShowScripts = true;
        if (ImGui::MenuItem("Build Scripts...", nullptr, false,
                            bool(Availability(EditorAction::StartTool))))
        {
            m_ShowBuild = true;
            Preflight();
        }
        if (ImGui::MenuItem("Reload Scripts", "Ctrl+R", false,
                            ScriptEngine::IsInitialized() &&
                                bool(Availability(EditorAction::ReloadScripts))))
            m_Editor.ReloadScripts();
        if (ImGui::MenuItem("Export Game...", nullptr, false,
                            bool(Availability(EditorAction::StartTool))))
        {
            m_ShowExport = true;
            Preflight(true);
        }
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
        if (ImGui::MenuItem("Add Point Light",nullptr,false,bool(Availability(EditorAction::EditScene))))
            m_Editor.m_SceneHierarchyPanel.AddLocalLight(false);
        if (ImGui::MenuItem("Add Spot Light",nullptr,false,bool(Availability(EditorAction::EditScene))))
            m_Editor.m_SceneHierarchyPanel.AddLocalLight(true);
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
            RefreshSDK(true);
            m_ShowPreferences = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View"))
    {
        ImGui::MenuItem("Scene Hierarchy",nullptr,&m_Editor.m_SceneHierarchyPanel.HierarchyVisible);
        ImGui::MenuItem("Properties",nullptr,&m_Editor.m_SceneHierarchyPanel.PropertiesVisible);
        if(m_Editor.m_ContentBrowserPanel)ImGui::MenuItem("Content Browser",nullptr,&m_Editor.m_ContentBrowserPanel->Visible);
        ImGui::MenuItem("Statistics",nullptr,&m_Editor.m_ShowStats);
        ImGui::MenuItem("Runtime UI Debugger",nullptr,&m_Editor.m_ShowUIDebugger);
        if(ImGui::MenuItem("Environment",nullptr,m_Environments.Visible(),m_Environments.HasDocument()))m_Environments.Show();
        if(ImGui::MenuItem("Material",nullptr,m_Materials.Visible(),m_Materials.HasDocument()))m_Materials.Show();
        if(ImGui::MenuItem("Mesh metadata",nullptr,m_ShowMesh,!m_MeshReference.empty()))m_ShowMesh=true;
        if(ImGui::MenuItem("UI Style",nullptr,m_Styles.Visible(),m_Styles.HasDocument()))m_Styles.Show();
        if(ImGui::MenuItem("Font Family",nullptr,m_Fonts.Visible(),m_Fonts.HasDocument()))m_Fonts.Show();
        if (ImGui::MenuItem("Sprite Sheet", nullptr, m_Sprites.Visible(), m_Sprites.HasDocument()))
            m_Sprites.Show();
        if (ImGui::MenuItem("Prefab Inspector", nullptr, m_ShowPrefab, bool(m_PrefabScene)))
            m_ShowPrefab = !m_ShowPrefab;
        if (ImGui::MenuItem("Console", nullptr, m_Console.Visible))
            {if(m_Console.Visible)m_Console.Visible=false;else m_Console.Show();}
        ImGui::EndMenu();
    }
}
void AuthoringPanel::Preferences()
{
    if (!m_ShowPreferences)
        return;
    ImGui::SetNextWindowPos(
        ImVec2(ImGui::GetMainViewport()->WorkPos.x + 40, ImGui::GetMainViewport()->WorkPos.y + 40),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({580, 500}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Editor Preferences", &m_ShowPreferences);
    if (!m_PreferenceRecovery.empty())
    {
        ImGui::TextWrapped("%s", m_PreferenceRecovery.c_str());
        ImGui::TextWrapped("Recent projects stay in memory until recovery. Apply "
                           "and Save explicitly "
                           "replaces the preserved file with these preferences.");
        ImGui::Separator();
    }
    ImGui::TextDisabled("User preferences: Apply and Save persists this draft");
    if (ImGui::CollapsingHeader("Storage"))
        PropertyUI::ReadOnly("location", "Settings file",
                             EditorPreferences::Location().generic_u8string().c_str());
    PropertyUI::Text("preference-search","Find settings",m_PreferenceSearch);
    if(!m_PreferenceSearch.empty() && ImGui::SmallButton("Clear search"))m_PreferenceSearch.clear();
    for(int category=0;category<3;++category){const char* names[]={"General","Tools","Graphics"};if(category)PropertyUI::WrapButton(names[category]);if(ImGui::Button(names[category]))m_PreferenceCategory=category;}
    auto matches=[&](const char* names,int category){if(m_PreferenceSearch.empty())return m_PreferenceCategory==category;std::string query=m_PreferenceSearch;std::transform(query.begin(),query.end(),query.begin(),[](unsigned char c){return char(std::tolower(c));});return std::string(names).find(query)!=std::string::npos;};
    const bool general=matches("general startup workspace project scene layout ui scale colliders caption native window",0);
    const bool tools=matches("tools python sdk script editor executable compiler",1);
    const bool graphics=matches("graphics renderer api version vendor device driver texture samples debug shader capabilities vsync swap interval diagnostics",2);
    if(!general&&!tools&&!graphics)ImGui::TextWrapped("No matching settings. Clear search to choose a category.");
    if(general) {
    PropertyUI::SliderFloat("ui-scale", "UI scale", m_Draft.UIScale, .8f, 2, "%.2f");
    PropertyUI::Checkbox("colliders", "Collider overlay", m_Draft.ShowColliders);
    if(ImGui::CollapsingHeader("Workspace / startup",ImGuiTreeNodeFlags_DefaultOpen)) {
        PropertyUI::Checkbox("restore-session","Reopen last project / scene",m_Draft.RestoreSession);

        WorkspaceControls();
    }
    }
    if(tools) {
    PathInput("Python executable", m_Draft.Python, false);
    PropertyUI::Help("Blank selects deterministic discovery. An explicit invalid "
                     "path is an error.");
    ImGui::BeginDisabled(m_Tools.Busy());
    if (ImGui::Button("Auto-detect"))
    {
        m_Draft.Python.clear();
        RefreshSDK(true);
        ToolRequest r{{}, m_DraftSDK.Root.is_absolute() ? m_DraftSDK.Root : std::filesystem::path{}, {}, {}, "Detect Python"};
        r.Generation=m_ProjectGeneration;r.Project=m_Editor.m_ProjectPath;
        m_Tools.Start(std::move(r));
        m_Console.Show();
    }
    ImGui::SameLine();
    if (ImGui::Button("Validate"))
    {
        RefreshSDK(true);
        ToolRequest r{Path(m_Draft.Python), m_DraftSDK.Root.is_absolute() ? m_DraftSDK.Root : std::filesystem::path{}, {}, {}, "Validate Python"};
        r.Generation=m_ProjectGeneration;r.Project=m_Editor.m_ProjectPath;
        m_Tools.Start(std::move(r));
        m_Console.Show();
    }
    ImGui::EndDisabled();
    ImGui::TextWrapped("Selected: %s\n%s %s\n%s", m_Report.Python.Executable.generic_u8string().c_str(),
                       m_Report.Python.Source.c_str(), m_Report.Python.Version.c_str(),
                       m_Report.Python.Error.c_str());
    ImGui::Separator();
    ImGui::TextUnformatted("Hazel source SDK");
    ImGui::TextWrapped("A prepared source checkout supplies Hazel's project templates, build tools "
                       "and ScriptCore for Build Scripts and Export. Native New Project uses the editor's bundled templates. Editing, saving "
                       "and running a prepared project do not require a source SDK.");
    {
        PropertyUI::Row row("sdk-override", "SDK override",
                            {"Blank uses automatic discovery. An invalid explicit choice is retained until corrected or reset."});
        ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 5));
        const auto edit = row.Result(ImGui::InputText("##path", &m_Draft.SDK));
        const auto beforeBrowse = m_Draft.SDK;
        Browse(m_Draft.SDK, true);
        if (edit.Committed || beforeBrowse != m_Draft.SDK)
            RefreshSDK(true);
    }
    if (ImGui::Button("Validate / Refresh SDK"))
        RefreshSDK(true);
    PropertyUI::WrapButton("Use Automatic");
    if (ImGui::Button("Use Automatic"))
        UseAutomaticSDK();
    PropertyUI::Help("Clears only this draft override; Apply and Save persists automatic selection.");
    if (m_CheckedDraftSDK != m_Draft.SDK)
        ImGui::TextWrapped("SDK text draft changed; finish editing or Validate to check it.");
    else
    {
        PropertyUI::ReadOnly("sdk-ready", "SDK status", m_DraftSDK.Status());
        PropertyUI::ReadOnly("sdk-root", "Effective location", m_DraftSDK.Root.empty() ? "None" : m_DraftSDK.Root.generic_u8string().c_str());
        PropertyUI::ReadOnly("sdk-origin", "Discovery source", m_DraftSDK.Source.c_str());
        ImGui::TextWrapped("%s", m_DraftSDK.Diagnostic.c_str());
        if (!m_DraftSDK || ImGui::CollapsingHeader("SDK setup instructions"))
            ImGui::TextWrapped("%s", HazelSDK::SetupInstructions());
    }
    PathInput("Script editor executable", m_Draft.ScriptEditor, false);
    PropertyUI::Help("Blank uses the OS default for .cs files; a configured "
                     "editor receives one source-file argument.");
    }
    if(general) {
        PropertyUI::Checkbox("custom-caption","Custom editor caption",m_Draft.CustomCaption);
        PropertyUI::Help("Opt-in Windows frame integration. Unsupported platforms keep native decorations; detached windows always retain their own native frame.");
        const auto& caption=Application::Get().GetWindow().GetCaptionState();
        PropertyUI::ReadOnly("caption-effective","Effective caption",caption.Custom?"Custom":"Native");
        ImGui::TextWrapped("%s",caption.Reason.c_str());
    }
    if(graphics) {
    EditorRendering();
    auto &caps = Renderer::GetCapabilities();
    if (ImGui::CollapsingHeader("Detected renderer (read-only)",ImGuiTreeNodeFlags_DefaultOpen)) {
        PropertyUI::ReadOnly("api","Graphics API",Renderer::GetAPI()==RendererAPI::API::OpenGL?"OpenGL":"Metal 4");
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
        PropertyUI::ReadOnly("shader-binaries","GL SPIR-V specialization",caps.ShaderBinaries?"Supported":"Unavailable");
        PropertyUI::ReadOnly("debug-output","GL debug callback",caps.DebugOutput?"Supported":"Unavailable");
        PropertyUI::ReadOnly("line-range","Line width range",(std::to_string(caps.MinLineWidth)+" to "+std::to_string(caps.MaxLineWidth)).c_str());
        if(ImGui::Button("Copy device report"))CopyDeviceReport();
        ImGui::TextWrapped("Device facts do not enable MSAA or change project settings. This editor's target remains single-sampled.");
    }
    }
    bool paths = (m_Draft.Python.empty() || Path(m_Draft.Python).is_absolute()) &&
                 (m_Draft.SDK.empty() || Path(m_Draft.SDK).is_absolute()) &&
                 (m_Draft.ScriptEditor.empty() || Path(m_Draft.ScriptEditor).is_absolute());
    if (!paths)
        ImGui::TextWrapped("Tool locations must be absolute paths.");
    ImGui::BeginDisabled(!paths || m_Tools.Busy());
    if (ImGui::Button("Apply and Save"))
        try
        {
            const bool toolsChanged=m_Draft.Python!=m_Preferences.Python || m_Draft.SDK!=m_Preferences.SDK;
            m_Draft.RecentProjects = m_Preferences.RecentProjects;
            m_Draft.Save(true);
            m_PreferenceRecovery.clear();
            m_Preferences = m_Draft;
            Application::Get().GetWindow().SetCustomCaption(m_Preferences.CustomCaption);
            RefreshSDK();
            ImGui::GetIO().FontGlobalScale = m_Preferences.UIScale*std::clamp(Application::Get().GetWindow().GetContentScale(),.75f,2.f);
            m_Editor.m_ShowPhysicsColliders = m_Preferences.ShowColliders;
            if(m_Editor.m_SceneState==EditorLayer::SceneState::Edit)RestoreEditorVSync();
            else ApplyRuntimeVSync();
            Notify("Preferences saved.");
            m_Console.CaptureLevel=m_Preferences.ConsoleCapture;
            if(toolsChanged)ValidatePython();
        }
        catch (const std::exception &error)
        {
            m_Editor.ActionFailed(error.what());
        }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if(ImGui::Button("Revert draft")){m_Draft=m_Preferences;RefreshSDK(true);}
    PropertyUI::WrapButton("Reset to defaults");
    if (ImGui::Button("Reset to defaults"))
    {
        auto recent = m_Draft.RecentProjects;
        m_Draft.ResetValues();
        m_Draft.RecentProjects = recent;
        RefreshSDK(true);
    }
    ImGui::End();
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
    if (!m_ShowProject || !Project::GetActive()){m_UIBindings.CancelCapture();return;}
    ImGui::SetNextWindowPos(
        ImVec2(ImGui::GetMainViewport()->WorkPos.x + 40, ImGui::GetMainViewport()->WorkPos.y + 40),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({580, 500}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Project Settings", &m_ShowProject);
    ImGui::PushID(m_Editor.m_ProjectPath.generic_u8string().c_str());
    ImGui::TextWrapped("Project scope. Saved in the portable .hproj. Changes apply on the next "
                       "open/Play. "
                       "Machine SDK and Python paths belong in Editor Preferences.");
    PropertyUI::Text("Display name", "Display name", m_ProjectName);
    PropertyUI::ReadOnly("script-build", "Script identifier", m_ScriptProject.c_str());
    PropertyUI::Help("Set at creation to match the Premake workspace and "
                     "assembly. Renaming requires SDK changes.");
    PropertyUI::Text("Save namespace", "Save namespace", m_SaveNamespace);
    PropertyUI::Help("Stable game identity for durable player saves; blank disables SaveData. Editor Play uses isolated memory. Renaming starts a separate save history.");
    PropertyUI::Text("Assets folder", "Assets folder", m_AssetDirectory);
    auto root = m_Editor.m_ProjectPath.parent_path() / Path(m_AssetDirectory);
    if (!m_ProjectChoicesLoaded || m_ProjectChoiceRoot != root)
    {
        m_ProjectChoiceRoot = root;
        m_ProjectChoicesLoaded = false;
        // Typing a path invalidates choices, but never scans on every keystroke.
        if (ImGui::Button("Load scene / assembly choices"))
            RefreshProjectChoices();
    }
    else if (ImGui::Button("Refresh scene / assembly choices"))
        RefreshProjectChoices();
    {
        PropertyUI::Row row("startup", "Startup scene");
        if (ImGui::BeginCombo("##value", m_Startup.c_str()))
        {
            if (!m_ProjectChoicesLoaded)
                RefreshProjectChoices();
            for (const auto &choice : m_SceneChoices)
                if (ImGui::Selectable(choice.c_str(), choice == m_Startup))
                    m_Startup = choice;
            ImGui::EndCombo();
        }
    }
    {
        PropertyUI::Row row("module", "Script assembly");
        if (ImGui::BeginCombo("##value", m_Module.c_str()))
        {
            if (!m_ProjectChoicesLoaded)
                RefreshProjectChoices();
            for (const auto &choice : m_ModuleChoices)
                if (ImGui::Selectable(choice.c_str(), choice == m_Module))
                    m_Module = choice;
            ImGui::EndCombo();
        }
    }
    if(ImGui::CollapsingHeader("New scene defaults",ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextWrapped("Seeds future scenes and fresh workspaces. Existing scenes, cameras and editor views keep their own values.");
        int projection=m_SceneDefaultsDraft.Perspective?1:0;
        if (PropertyUI::Combo("initial-projection", "Camera projection", projection,
                              "Orthographic\0Perspective\0"))
            m_SceneDefaultsDraft.Perspective = projection == 1;
        int navigation=int(m_SceneDefaultsDraft.Navigation);
        if(PropertyUI::Combo("initial-navigation","Editor navigation",navigation,"Planar\0Orbit\0"))m_SceneDefaultsDraft.Navigation=EditorNavigation(navigation);
        int content = m_SceneDefaultsDraft.DirectStarter ? 1 : 0;
        if (PropertyUI::Combo("initial-content", "Starter content", content,
                              "Unlit 2D\0Native PBR cube + neutral environment\0"))
        {
            m_SceneDefaultsDraft.DirectStarter = content == 1;
            if (content == 1) {
                if (!m_SceneDefaultsDraft.Presentation.SceneReferred)
                    m_SceneDefaultsDraft.Presentation.Exposure.Mode = ExposureMode::Automatic;
                m_SceneDefaultsDraft.Presentation.SceneReferred = true;
                if(m_SceneDefaultsDraft.Presentation.Environment.Asset.empty())m_SceneDefaultsDraft.Presentation.Environment.Asset="Native/Environment_v1/Neutral.henv";
            }
        }
        int mode = m_SceneDefaultsDraft.Presentation.SceneReferred ? 1 : 0;
        if (PropertyUI::Combo("initial-presentation", "World presentation", mode,
                              "Display-referred\0Scene-referred (Neutral)\0"))
        {
            m_SceneDefaultsDraft.Presentation.SceneReferred = mode == 1;
            m_SceneDefaultsDraft.Presentation.Exposure = {};
            if (mode) m_SceneDefaultsDraft.Presentation.Exposure.Mode = ExposureMode::Automatic;
            if (!mode) {
                m_SceneDefaultsDraft.Presentation.TemporalAA=false;
                m_SceneDefaultsDraft.Presentation.ScreenReflections.Enabled=false;
                m_SceneDefaultsDraft.Presentation.Bloom.Enabled = false;
            }
        }
        if (mode) DrawCameraExposure(m_SceneDefaultsDraft.Presentation.Exposure);
        if(mode)PropertyUI::Checkbox("initial-taa","HDR TAA (Metal 4)",m_SceneDefaultsDraft.Presentation.TemporalAA);
        if (mode) PropertyUI::Checkbox("initial-bloom", "HDR bloom", m_SceneDefaultsDraft.Presentation.Bloom.Enabled);
        if (mode) PropertyUI::Checkbox("initial-ssr","Screen-space reflections",m_SceneDefaultsDraft.Presentation.ScreenReflections.Enabled);
        if(mode){auto &environment=m_SceneDefaultsDraft.Presentation.Environment;auto prior=environment.Asset;
            AssetPicker("initial-environment","Initial environment",environment.Asset,".henv",Project::GetActive()->GetAssets(),m_DefaultEnvironmentPicker);
            if(environment.Asset.empty()&&!prior.empty())environment=SceneEnvironment{};
            ImGui::TextWrapped("The bundled neutral environment is copied when creating native PBR content. Existing scenes retain their own environment.");}
        if(!mode&&!m_SceneDefaultsDraft.Presentation.Environment.Asset.empty()&&ImGui::Button("Clear initial environment"))m_SceneDefaultsDraft.Presentation.Environment={};
        PropertyUI::Color("initial-background","Background",&m_SceneDefaultsDraft.Presentation.Background.x,{},false);
        ImGui::TextWrapped("Picker displays sRGB; stored linear RGB. New cameras use size 10 or 45 degrees and near .1/far 100. Native cube content is framed at z=3; 2D uses z=10.");
        ImGui::BeginDisabled(!Availability(EditorAction::EditAsset));
        if(ImGui::Button("Save new-scene defaults"))SaveNewSceneDefaults();
        ImGui::EndDisabled();
    }
    ProjectRendering();
    if(ImGui::CollapsingHeader("UI / input")){
        ImGui::TextWrapped("Project defaults for Play and Nutella. Player overrides use project-scoped user data. Ctrl/Alt/Super chords remain editor-owned.");
        m_UIBindings.Draw(bool(Availability(EditorAction::EditAsset)));
        if(ImGui::Button("Revert binding form")){m_UIBindings.Values=Project::GetActive()->GetUIBindings();m_UIBindings.CancelCapture();}
    }else m_UIBindings.CancelCapture();
    bool renderingValid=true;try{RendererPolicy::Validate(m_RenderingDraft);}catch(const std::exception&){renderingValid=false;}
    bool valid = m_UIBindings.Valid() && renderingValid && (m_SaveNamespace.empty() || RuntimeStorage::ValidName(m_SaveNamespace)) && !m_ProjectName.empty() && Portable(m_AssetDirectory) && Portable(m_Startup) &&
                 Portable(m_Module);
    if (!valid)
        ImGui::TextWrapped("Choose project-relative assets, startup scene "
                           "and intended script assembly, "
                           "and a valid script build identifier.");
    ImGui::BeginDisabled(!valid || !Availability(EditorAction::EditAsset));
    if (ImGui::Button("Save Project Settings"))
    {
        auto config = Project::GetActive()->GetConfig();
        if(m_RenderingAuthored)config.Rendering=m_RenderingDraft;
        config.SceneDefaults=m_SceneDefaultsDraft;
        config.UIBindings=m_UIBindings.Values;
        config.Name = m_ProjectName;
        config.ScriptProject = m_ScriptProject;
        config.SaveNamespace = m_SaveNamespace;
        config.StartScene = Path(m_Startup);
        config.AssetDirectory = Path(m_AssetDirectory);
        config.ScriptModulePath = Path(m_Module);
        Guard(OperationIntent::OpenProject,
              [this, config]
              {
                  try
                  {
                      auto root = m_Editor.m_ProjectPath.parent_path() / config.AssetDirectory;
                      if (!Contained(m_Editor.m_ProjectPath.parent_path(), root) ||
                          !Contained(root, root / config.StartScene) ||
                          !Contained(root, root / config.ScriptModulePath))
                          throw std::runtime_error(
                              "Project paths must remain within the project asset root");
                      EditorLayer::ProjectOpenOptions options;
                      options.Config=config;options.SaveDescriptor=true;
                      if(!m_Editor.OpenProject(m_Editor.m_ProjectPath,options))return false;
                      const auto reason=RenderingRestartReason();
                      Notify(reason.empty()?"Project settings saved; staged content opened and current GPU policy matches.":"Project settings saved; staged content opened. "+reason);
                      return true;
                  }
                  catch (const std::exception &error)
                  {
                      return m_Editor.ActionFailed(error.what());
                  }
              });
    }
    ImGui::EndDisabled();
    if(m_Editor.m_ActionError.find("changed on disk")!=std::string::npos) {
        ImGui::TextWrapped("Descriptor changed externally. Keep both versions: save this form to a new descriptor, or cancel the pending operation and reopen normally.");
        ImGui::BeginDisabled(!valid || !Availability(EditorAction::SaveAsset));
        if(ImGui::Button("Save descriptor draft copy")) {
            const auto path=FileDialogs::SaveFile("Hazel project\0*.hproj\0");
            if(!path.empty() && Require(EditorAction::SaveAsset))try {
                auto candidate=CreateRef<Project>();auto& config=candidate->GetConfig();
                config=Project::GetActive()->GetConfig();if(m_RenderingAuthored)config.Rendering=m_RenderingDraft;
        config.SceneDefaults=m_SceneDefaultsDraft;
        config.UIBindings=m_UIBindings.Values;config.Name=m_ProjectName;config.ScriptProject=m_ScriptProject;config.SaveNamespace=m_SaveNamespace;
                config.StartScene=Path(m_Startup);config.AssetDirectory=Path(m_AssetDirectory);config.ScriptModulePath=Path(m_Module);
                const auto text=ProjectSerializer(candidate).SerializeText();
                FileSystem::WriteFileAtomically(Path(path),[&](auto& out){out<<text;},WriteMode::CreateNew);
                Notify("Saved descriptor copy: "+path+". Session/form/original retained; relative paths are interpreted beside the copied descriptor.");
            }catch(const std::exception& error){m_Editor.ActionFailed(error.what());}
        }
        ImGui::EndDisabled();
    }
    ImGui::PopID();
    ImGui::End();
}
void AuthoringPanel::NewProject()
{
    if (!m_ShowNew)
        return;
    ImGui::SetNextWindowPos(
        ImVec2(ImGui::GetMainViewport()->WorkPos.x + 40, ImGui::GetMainViewport()->WorkPos.y + 40),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({570, 440}, ImGuiCond_FirstUseEver);
    ImGui::Begin("New Project", &m_ShowNew);
    if(PropertyUI::Text("project-name","Name",m_Name) && !m_IdentifierEdited)m_Identifier=SceneDefaults::SuggestIdentifier(m_Name);
    PropertyUI::Text("project-location","Location",m_Destination);
    if(ImGui::Button("Browse parent folder")) {
        const auto dir=FileDialogs::SelectFolder();if(!dir.empty())m_Destination=(Path(dir)/m_Identifier).generic_u8string();
    }
    PropertyUI::Combo(
        "starter", "Starter preset", m_NewStarter,
        "2D — sprite, world text and UI\03D — PBR cube, light, neutral environment and UI\0");
    ImGui::TextWrapped("Both starters are native content and support script-free Play. PBR "
                       "uses a directional key, prepared neutral IBL, HDR/exposure and Neutral tone mapping. "
                       "No Python, importer, baker or script SDK is needed.");
    if(ImGui::CollapsingHeader("Advanced identity")) {
        if(PropertyUI::Text("identifier","Technical identifier",m_Identifier))m_IdentifierEdited=true;
        if(ImGui::SmallButton("Use suggested identifier")){m_Identifier=SceneDefaults::SuggestIdentifier(m_Name);m_IdentifierEdited=false;}
        ImGui::TextWrapped("Used for the descriptor, assembly and C# namespace.");
    }
    bool valid=true;
    if(m_Name.empty()||m_Name.size()>480||m_Name.find_first_not_of(" \t\r\n")==std::string::npos){PropertyUI::Validation("Enter a name (up to 480 UTF-8 bytes).");valid=false;}
    if(!ScriptSource::ValidIdentifier(m_Identifier)){PropertyUI::Validation("Advanced identifier: start with a letter or underscore; avoid reserved C# names.");valid=false;}
    const auto destination=Path(m_Destination);
    std::error_code destinationError;
    if(!destination.is_absolute()||destination.filename().empty()||!std::filesystem::is_directory(destination.parent_path(),destinationError)||std::filesystem::exists(destination,destinationError)) {
        PropertyUI::Validation("Choose a new project folder beneath an existing parent. Existing folders are preserved.");valid=false;
    }
    const auto canCreate = Availability(EditorAction::CreateProject);
    ImGui::BeginDisabled(!valid || !canCreate);
    if (ImGui::Button("Create and Open"))
    {
        const auto name=m_Name, identifier=m_Identifier;const auto destination=Path(m_Destination);
        Guard(OperationIntent::OpenProject,[this,name,identifier,destination]{return CreateProject(name,identifier,destination);});
    }
    ImGui::EndDisabled();
    PropertyUI::Help(canCreate.Reason);
    if(!m_CreatedProject.empty()) {
        ImGui::TextWrapped("Created files retained: %s",m_CreatedProject.generic_u8string().c_str());
        const auto can=Availability(EditorAction::ReplaceProject);ImGui::BeginDisabled(!can);
        if(ImGui::Button("Open created project")){const auto path=m_CreatedProject;Guard(OperationIntent::OpenProject,[this,path]{if(!m_Editor.OpenProject(path))return false;m_ShowNew=false;m_CreatedProject.clear();return true;});}
        ImGui::EndDisabled();PropertyUI::Help(can.Reason);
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
        ImGui::TextWrapped("Creates Assets/Scripts/Source/<class>.cs with startup/update/cleanup "
                           "and a "
                           "prefab Instantiate/Destroy sample. Write gameplay C# in your external "
                           "editor, "
                           "then Build Scripts and select the compiled class in Properties.");
        ImGui::TextWrapped("Instantiate returns a valid entity with physics ready. Its script "
                           "starts at "
                           "the next safe boundary; use As<T>() after startup. Destroy "
                           "invalidates the "
                           "handle immediately and runs cleanup outside callbacks.");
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
    if (m_ShowBuild)
    {
        ImGui::SetNextWindowPos(
            ImVec2(ImGui::GetMainViewport()->WorkPos.x + 40, ImGui::GetMainViewport()->WorkPos.y + 40),
            ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({570, 360}, ImGuiCond_FirstUseEver);
        ImGui::Begin("Build Scripts", &m_ShowBuild);
        Readiness();
        ToolStatus();
        ImGui::TextWrapped("Builds the active project's %s assembly through the "
                           "configured SDK. Stop Play first. "
                           "Successful compilation reloads the assembly; authored "
                           "fields remain in the scene.", BuildIdentity::Current().ToolConfiguration().c_str());
        ImGui::BeginDisabled(!Ready() || !Availability(EditorAction::StartTool));
        if (ImGui::Button("Build Scripts"))
        {
            auto project = m_Editor.m_ProjectPath;
            Start("Build Scripts", {"script-build", project.generic_u8string(), "--config", BuildIdentity::Current().ToolConfiguration()},
                  ToolCompletion::ReloadScripts);
        }
        ImGui::EndDisabled();
        ImGui::End();
    }
}
void AuthoringPanel::Export()
{
    if (!m_ShowExport)
        return;
    ImGui::SetNextWindowPos(
        ImVec2(ImGui::GetMainViewport()->WorkPos.x + 40, ImGui::GetMainViewport()->WorkPos.y + 40),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({580, 520}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Export Game", &m_ShowExport);
    ImGui::TextWrapped("Active project: %s", m_Editor.m_ProjectPath.generic_u8string().c_str());
    const auto identity = BuildIdentity::Current();
    ImGui::Text("Target: %s %s | Release", identity.System.c_str(), identity.Architecture.c_str());
    if (!identity.ExportSupported) ImGui::TextWrapped("Export/package support is not yet implemented for this target. Script readiness and Build Scripts remain available.");
    ImGui::TextWrapped("Other targets require building on that platform; "
                       "cross-compilation is unavailable. "
                       "Export builds Release engine/runtime and scripts before "
                       "packaging, using the "
                       "canonical SDK service and two compiler jobs.");
    PathInput("Output folder", m_ExportPath, true);
    PropertyUI::Text("Package name", "Package name", m_PackageName);
    Readiness();
    ImGui::TextWrapped("Export uses the saved descriptor startup scene and saved referenced assets. Unsaved drafts are retained unless you explicitly Save and Continue.");
    ToolStatus(true);
    bool name = !m_PackageName.empty() &&
                std::all_of(m_PackageName.begin(), m_PackageName.end(),
                            [](char c)
                            {
                                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                       (c >= '0' && c <= '9') || c == '_' || c == '-';
                            }) &&
                std::isalnum(static_cast<unsigned char>(m_PackageName[0]));
    bool valid = Path(m_ExportPath).is_absolute() && name;
    if (!valid)
        ImGui::TextWrapped("Select an absolute output folder and a portable "
                           "package name (letters, digits, "
                           "underscore or hyphen; start with a letter/digit).");
    ImGui::BeginDisabled(!valid || !Ready(true) || !Availability(EditorAction::StartTool));
    if (ImGui::Button("Export Release Game"))
    {
        auto project = m_Editor.m_ProjectPath;
        Guard(OperationIntent::Export,
              [this, project]
              {
                  Start("Export Game", {"editor-export", project.generic_u8string(), "--name",
                                        m_PackageName, "--output", m_ExportPath});
                  return m_Tools.Busy();
              });
    }
    ImGui::EndDisabled();
    if (ImGui::Button("Open Output Folder"))
        FileDialogs::OpenPath(m_ExportPath);
    ImGui::End();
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
    if(path.extension()==".glb"||path.extension()==".gltf"){BeginImport(path.parent_path().lexically_relative(Project::GetAssetDirectory()),path);return;}
    if(path.extension()==".himport"){m_MeshReference=Project::MakeAssetReference(Project::GetAssetDirectory(),path);m_ShowMesh=true;return;}
    if(path.extension()==".hmesh"){m_MeshReference=Project::MakeAssetReference(Project::GetAssetDirectory(),path);m_ShowMesh=true;return;}
    if(path.extension()==".hdr"){if(Require(EditorAction::EditAsset))m_Environments.BeginCreate(path.parent_path().lexically_relative(Project::GetAssetDirectory()),false,Project::MakeAssetReference(Project::GetAssetDirectory(),path));return;}
    if(path.extension()==".henv"){Guard(OperationIntent::OpenEnvironment,[this,path]{if(!m_Environments.Open(path))return false;m_ActiveDocument=EditorDocument::Environment;return true;});return;}
    if(path.extension()==".hmat"){Guard(OperationIntent::OpenMaterial,[this,path]{if(!m_Materials.Open(path))return false;m_ActiveDocument=EditorDocument::Material;return true;});return;}
    if(path.extension()==".hstyle") {Guard(OperationIntent::OpenUIStyle,[this,path]{if(!m_Styles.Open(path))return false;m_ActiveDocument=EditorDocument::UIStyle;return true;});return;}
    if(path.extension()==".hfont") {
        Guard(OperationIntent::OpenFontFamily,[this,path]{if(!m_Fonts.Open(path))return false;m_ActiveDocument=EditorDocument::FontFamily;return true;});return;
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
        ImGui::TextWrapped("Detached subtree; internal entity references remap. "
                           "External entity references and native scripts "
                           "are rejected. Future instances inherit edits; existing "
                           "instances remain independent.");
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
    ImGui::TextWrapped("Detached instances. Saving affects future instances "
                       "only; no overrides or automatic propagation.");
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
    ImGui::TextWrapped("Viewport drops use the asset's authored transform. Set "
                       "placement below for Instantiate and Select. Instances are detached structures; style references stay shared.");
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
    ImGui::TextWrapped("UI templates: select a scene Canvas or container first. Rect roots instantiate there; selecting a control uses its parent. Instances are detached structures; style references continue to share appearance.");
    if (ImGui::Button("Instantiate and Select"))
        InstantiatePrefab(Project::GetAssetDirectory() / Path(m_PrefabReference), true);
    ImGui::EndDisabled();
    if (dirty)
        ImGui::TextWrapped("Save the prefab before instantiating its edits.");
    ImGui::End();
}
void AuthoringPanel::Render()
{
    SaveConflictControls();
    Preferences();
    ProjectSettings();
    SceneSettings();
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
    HistoryFeedback(m_SceneHistory);HistoryFeedback(m_PrefabHistory);
    DocumentGuard();
    m_Console.ExitRequested = m_ExitAfterJob;
    m_Console.CapturePreferenceAvailable = m_PreferenceRecovery.empty();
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
