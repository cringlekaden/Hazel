#include "AuthoringPanel.h"
#include "EditorLayer.h"
#include "Hazel/Assets/AssetRelocation.h"
#include "Hazel/Core/Application.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "UI/PropertyUI.h"
#include <imgui.h>
namespace Hazel {
    namespace {
        std::filesystem::path ScenePath(const std::string &value) {
            auto p = std::filesystem::u8path(value);
            return p.is_absolute() ? p : Project::GetAssetDirectory() / p;
        }
        std::string SceneReference(const std::filesystem::path &path) {
            auto relative = path.lexically_relative(Project::GetAssetDirectory());
            return !relative.empty() && *relative.begin() != ".." ? relative.generic_u8string()
                                                                  : path.generic_u8string();
        }
    } // namespace
    void AuthoringPanel::Startup(const std::vector<std::string> &arguments) {
        const auto launch = EditorLaunch::Parse(arguments);
        m_StartupRestore = launch.Restore && m_Preferences.RestoreSession;
        if (launch.Restore)
            Application::Get().GetWindow().RestorePlacement(m_State->Session.Window);
        else
            Application::Get().GetWindow().RestorePlacement({});
        if (!launch.Error.empty()) {
            m_Editor.ActionFailed(launch.Error);
            return;
        }
        m_Editor.m_PresentationViewport = launch.PresentationViewport;
        if (launch.PathTrace) {
            m_Editor.m_PathEnabled=true;
            m_Editor.m_PathView->Options=launch.Paths;
            m_Editor.m_PathDepth=launch.Paths.Depth;
        }
        const auto project =
            launch.ProjectToOpen(m_Preferences.RestoreSession, m_State->Session.LastProject);
        if (!project.empty()) {
            if (!m_Editor.OpenProject(project)) {
                if (!launch.Explicit)
                    m_MissingProject = project.generic_u8string();
                return; // Explicit failure must never fall back to remembered/bundled content.
            }
        } else if (!launch.Explicit && launch.Restore && m_State->Session.LastProject.empty()) {
            const auto bundled = EditorLaunch::DefaultProject();
            if (!bundled.empty() && !m_Editor.OpenProject(bundled))
                return;
        }
        if (!launch.Scene.empty()) {
            m_Editor.OpenScene(launch.Scene);
            RestoreWorkspace(false);
        } else if (Project::GetActive() && m_StartupRestore)
            RestoreWorkspace(true);
        if (launch.DaylightReview && !launch.PathTrace && m_Editor.m_EditorScene &&
            m_Editor.m_EditorScene->Presentation().Daylight.Linked) {
            if (auto camera=m_Editor.m_EditorScene->GetPrimaryCameraEntity())
                m_Editor.InspectCamera(camera.GetUUID(),false);
            m_SceneCategory=1;
            m_ShowSceneSettings=true;
            m_ArrangeDaylight=true;
        }
        if (launch.PathTrace) {
            auto& scene=*m_Editor.m_ActiveScene;
            if (auto entity=scene.GetPrimaryCameraEntity()) {
                const auto& camera=entity.GetComponent<CameraComponent>().Camera;
                if (camera.GetProjectionType()==SceneCamera::ProjectionType::Perspective) {
                    const auto world=scene.GetWorldTransform(entity);
                    auto& navigation=m_Editor.m_NavigationCamera;
                    navigation.SetNavigation(EditorNavigation::Orbit);
                    navigation.SetFieldOfView(glm::degrees(camera.GetEffectivePerspectiveVerticalFOV()));
                    navigation.RestoreWorldPose(glm::vec3(world[3]),glm::quat_cast(world));
                }
            }
        }
    }
    void AuthoringPanel::SceneOpened() {
        if (m_WorkspaceProject != m_Editor.m_ProjectPath)
            return;
        if (!m_Editor.m_EditorScenePath.empty()) {
            const auto scene=SceneReference(m_Editor.m_EditorScenePath);
            if(scene!=m_Workspace.Scene){m_Workspace.Entity=0;m_Workspace.Sections.clear();}
            m_Workspace.Scene=scene;
        }
        m_MissingScene.clear();
        try{m_State->SaveWorkspace(m_WorkspaceProject,m_Workspace);}catch(const std::exception& e){m_PersistenceError=e.what();Notify(m_PersistenceError,spdlog::level::warn);}
    }
    void AuthoringPanel::RestoreWorkspace(bool restoreScene) {
        if (!Project::GetActive() || !m_State)
            return;
        const auto saved = m_Workspace; // Successful Open updates the current workspace record.
        if (restoreScene && !saved.Scene.empty() &&
            ScenePath(saved.Scene) != m_Editor.m_EditorScenePath) {
            if (!m_Editor.OpenScene(ScenePath(saved.Scene))) {
                m_MissingScene = saved.Scene;
                m_Workspace.Scene = saved.Scene;
                Notify("Remembered scene could not open. Validated startup scene retained; Locate "
                       "or Forget in Editor Preferences.",
                       spdlog::level::warn);
            }
        }
        if (saved.Scene.empty() || ScenePath(saved.Scene) == m_Editor.m_EditorScenePath) {
            m_Editor.m_NavigationCamera.RestorePlanar(saved.PlanarFocus,saved.PlanarSize);
            m_Editor.m_NavigationCamera.SetNavigation(saved.Navigation);
            m_Editor.m_GizmoType = saved.Gizmo;
            m_Editor.m_WorldGizmo = saved.WorldGizmo;
            m_Editor.m_ShowGrid = saved.Grid;
            m_Editor.m_NavigationCamera.SetFieldOfView(saved.FieldOfView);
            m_Editor.m_CameraSpeed = saved.CameraSpeed;
            m_Editor.m_ObjectIcons = saved.ObjectIcons;
            m_Editor.m_SelectionDetails = saved.SelectionDetails;
            m_Editor.m_RenderView.Debug = SurfaceView(saved.SurfaceView);
            m_Editor.m_NavigationCamera.RestoreOrbit(saved.Focus, saved.Pitch, saved.Yaw,
                                                 saved.Distance);
            m_Editor.m_SceneHierarchyPanel.SetSelectedEntity(
                m_Editor.m_EditorScene->GetEntityByUUID(saved.Entity));
            m_Editor.m_SceneHierarchyPanel.RestoreSections(saved.Sections);
        }
        if (m_Editor.m_ContentBrowserPanel &&
            !m_Editor.m_ContentBrowserPanel->Restore(std::filesystem::u8path(saved.BrowserFolder),
                                                     saved.BrowserSearch, saved.BrowserType,
                                                     saved.Thumbnail,saved.BrowserList))
            Notify("Remembered browser folder is unavailable; Assets root retained",
                   spdlog::level::warn);
        if (m_Editor.m_ContentBrowserPanel) m_Editor.m_ContentBrowserPanel->RestoreFailures(saved.ImportFailures);
        m_ExportPath = saved.ExportFolder;
        m_PackageName = saved.ExportName;
        m_ShowExport = saved.BuildSettingsVisible;
        if (m_Documents.Pending()) {
            m_RestoreAssetsPending = true;
            return;
        }
        m_RestoreAssetsPending = false;
        if (!saved.Prefab.empty() && !m_PrefabScene) {
            try {
                auto path = Project::ResolveOwnedAsset(Project::GetAssetDirectory(),
                                                       std::filesystem::u8path(saved.Prefab));
                SelectAsset(path);
                m_ShowPrefab = saved.PrefabVisible;
            } catch (const std::exception &e) {
                Notify(std::string("Remembered prefab not restored: ") + e.what(),
                       spdlog::level::warn);
            }
        }
        if (!saved.Sheet.empty() && !m_Sprites.HasDocument()) {
            try {
                auto path = Project::ResolveOwnedAsset(Project::GetAssetDirectory(),
                                                       std::filesystem::u8path(saved.Sheet));
                if (m_Sprites.Open(path))
                    m_Sprites.RestoreSelection(saved.Region, saved.Clip, saved.SheetVisible);
            } catch (const std::exception &e) {
                Notify(std::string("Remembered sheet not restored: ") + e.what(),
                       spdlog::level::warn);
            }
        }
        if (!saved.SpriteGraph.empty() && !m_SpriteGraph.HasDocument()) {
            try {
                m_SpriteGraph.Open(std::filesystem::u8path(saved.SpriteGraph));
                if (saved.ActiveAsset == "SpriteGraph")
                    m_DocumentFocus = m_ActiveDocument = EditorDocument::SpriteGraph;
            } catch (const std::exception &error) {
                Notify(std::string("Remembered sprite graph could not open: ") + error.what(),
                       spdlog::level::warn);
            }
        }
        if (!saved.SkeletalGraph.empty() && !m_SkeletalGraph.HasDocument())
        {
            try
            {
                m_SkeletalGraph.Open(Project::GetActive()->GetAssets(), std::filesystem::u8path(saved.SkeletalGraph));
                if (saved.ActiveAsset == "SkeletalMachine") m_SkeletalGraph.OpenMachine();
                if (saved.ActiveAsset == "SkeletalGraph" || saved.ActiveAsset == "SkeletalMachine")
                    m_DocumentFocus = m_ActiveDocument = EditorDocument::SkeletalGraph;
            }
            catch (const std::exception &error)
            {
                Notify(std::string("Remembered skeletal graph could not open: ") + error.what(),
                       spdlog::level::warn);
            }
        }
        const auto restoreDocument = [&](auto &panel, const std::string &reference, const char *type,
                                         EditorDocument kind) {
            if (reference.empty() || panel.HasDocument())
                return;
            try {
                const auto path = Project::ResolveOwnedAsset(Project::GetAssetDirectory(),
                                                             std::filesystem::u8path(reference));
                if (panel.Open(path) && saved.ActiveAsset == type)
                    m_DocumentFocus = m_ActiveDocument = kind;
            } catch (const std::exception &e) {
                Notify(std::string("Remembered ") + type + " could not open: " + e.what(),
                       spdlog::level::warn);
            }
        };
        if (m_StartupRestore || m_RestoreRelocatedAssets) {
            restoreDocument(m_Materials, saved.Material, "Material", EditorDocument::Material);
            restoreDocument(m_Environments, saved.Environment, "Environment", EditorDocument::Environment);
            m_RestoreRelocatedAssets = false;
        }
    }
    void AuthoringPanel::CaptureWorkspace() {
        if (!m_State)
            return;
        auto &session = m_State->Session;
        session.Window = Application::Get().GetWindow().GetPlacement();
        session.Panels =
            (m_Editor.m_SceneHierarchyPanel.HierarchyVisible ? 1 : 0) |
            (m_Editor.m_SceneHierarchyPanel.PropertiesVisible ? 2 : 0) |
            (!m_Editor.m_ContentBrowserPanel || m_Editor.m_ContentBrowserPanel->Visible ? 4 : 0) |
            (m_Editor.m_ShowStats ? 8 : 0) | (m_Console.Visible ? 16 : 0) | (m_Editor.m_Studio.Visible ? 32 : 0);
        auto filter = m_Console.Filter();
        session.Severities = filter.Severities;
        session.Sources = filter.Sources;
        session.ConsoleSearch = filter.Search;
        session.Follow = m_Console.Follow();
        if (m_WorkspaceProject.empty() || m_WorkspaceProject != m_Editor.m_ProjectPath)
            return;
        session.LastProject = m_Editor.m_ProjectPath.generic_u8string();
        const bool sameScene =
            m_Workspace.Scene.empty() || ScenePath(m_Workspace.Scene) == m_Editor.m_EditorScenePath;
        if (sameScene && m_Editor.m_SceneState == EditorLayer::SceneState::Edit) {
            auto selected = m_Editor.m_SceneHierarchyPanel.GetSelectedEntity();
            m_Workspace.Entity = selected ? static_cast<uint64_t>(selected.GetUUID()) : 0;
            m_Workspace.Sections = m_Editor.m_SceneHierarchyPanel.Sections();
        }
        if (sameScene) {
            const auto &camera = m_Editor.m_NavigationCamera;
            m_Workspace.Navigation=camera.Navigation();m_Workspace.HasNavigation=true;
            m_Workspace.PlanarFocus=camera.PlanarFocus();m_Workspace.PlanarSize=camera.PlanarSize();
            m_Workspace.Gizmo = m_Editor.m_GizmoType;
            m_Workspace.WorldGizmo = m_Editor.m_WorldGizmo;
            m_Workspace.Grid = m_Editor.m_ShowGrid;
            m_Workspace.FieldOfView = std::clamp(camera.FieldOfView(),10.f,120.f);
            m_Workspace.CameraSpeed = m_Editor.m_CameraSpeed;
            m_Workspace.ObjectIcons = m_Editor.m_ObjectIcons;
            m_Workspace.SelectionDetails = m_Editor.m_SelectionDetails;
            m_Workspace.SurfaceView = int(m_Editor.m_RenderView.Debug);
            m_Workspace.Focus = camera.GetFocalPoint();
            m_Workspace.Pitch = camera.GetPitch();
            m_Workspace.Yaw = camera.GetYaw();
            m_Workspace.Distance = camera.GetDistance();
        }
        if (auto &browser = m_Editor.m_ContentBrowserPanel; browser) {
            m_Workspace.BrowserFolder = browser->Folder().generic_u8string();
            m_Workspace.BrowserSearch = browser->Search();
            m_Workspace.BrowserType = browser->TypeFilter();
            m_Workspace.Thumbnail = browser->Thumbnail();
            m_Workspace.BrowserList = browser->ListView();
            m_Workspace.ImportFailures = browser->ImportFailures();
        }
        m_Workspace.Prefab = m_PrefabScene ? m_PrefabReference : "";
        m_Workspace.PrefabVisible = m_ShowPrefab;
        m_Workspace.Material = m_Materials.HasDocument() ? m_Materials.Name() : "";
        m_Workspace.Environment = m_Environments.HasDocument() ? m_Environments.Name() : "";
        m_Workspace.ActiveAsset = m_ActiveDocument == EditorDocument::Material ? "Material" :
                                  m_ActiveDocument == EditorDocument::Environment ? "Environment" :
                                  m_ActiveDocument == EditorDocument::SpriteGraph ? "SpriteGraph" :
                                  m_ActiveDocument == EditorDocument::SkeletalGraph ? (m_SkeletalGraph.InMachine() ? "SkeletalMachine" : "SkeletalGraph") : "";
        m_Workspace.Sheet = m_Sprites.HasDocument() ? m_Sprites.Name() : "";
        m_Workspace.SheetVisible = m_Sprites.Visible();
        m_Workspace.SpriteGraph = m_SpriteGraph.HasDocument() ? m_SpriteGraph.Name() : "";
        m_Workspace.SkeletalGraph = m_SkeletalGraph.HasDocument() ? m_SkeletalGraph.Name() : "";
        m_Workspace.Region = m_Sprites.SelectedRegion();
        m_Workspace.Clip = m_Sprites.SelectedClip();
        m_Workspace.ExportFolder = m_ExportPath;
        m_Workspace.ExportName = m_PackageName;
        m_Workspace.BuildSettingsVisible = m_ShowExport;
    }
    void AuthoringPanel::RequestAssetRelocation(const std::filesystem::path& from, const std::filesystem::path& to)
    {
        Guard(OperationIntent::RelocateAsset, [this, from, to = to.lexically_normal()] {
            const auto root = Project::GetAssetDirectory();
            m_Editor.m_ProjectFile.Check();
            if (!m_Editor.m_SceneFile.Path().empty())
                m_Editor.m_SceneFile.Check();
            CaptureWorkspace();
            auto workspace = m_Workspace;
            workspace.Scene = m_Editor.m_EditorScenePath.empty() ? "" : SceneReference(m_Editor.m_EditorScenePath);
            const auto relocated = [&](const std::string& value) {
                if (value.empty()) return value;
                const auto path = std::filesystem::u8path(value);
                const auto suffix = path.lexically_relative(from);
                if (suffix.empty() || *suffix.begin() == "..") return value;
                return (suffix == "." ? to : to / suffix).generic_u8string();
            };
            for (auto* field : {&workspace.Scene, &workspace.Prefab, &workspace.Sheet,
                    &workspace.SpriteGraph, &workspace.SkeletalGraph, &workspace.Material, &workspace.Environment})
                *field = relocated(*field);
            workspace.BrowserFolder = to.parent_path().empty() ? "." : to.parent_path().generic_u8string();
            workspace.BrowserSearch.clear();
            workspace.BrowserType = 0;
            workspace.ImportFailures.clear();
            for (const auto& [asset, message] : m_Workspace.ImportFailures)
                workspace.ImportFailures.emplace(relocated(asset), message);
            try
            {
                RelocateAsset(root, from, to, m_Editor.m_ProjectPath);
            }
            catch (const std::exception& error)
            {
                if (std::filesystem::exists(root / ".hazel-relocation"))
                    m_RelocationNeedsReopen = true;
                m_Editor.m_ContentBrowserPanel->ReportRelocationError(error.what());
                return m_Editor.ActionFailed(error.what());
            }
            // Publish fresh path-keyed caches, scene, history and clean documents as one workspace.
            EditorLayer::ProjectOpenOptions options;
            options.RelocatedWorkspace = &workspace;
            options.WithoutScene = workspace.Scene.empty();
            const auto descriptor = m_Editor.m_ProjectPath;
            if (!m_Editor.OpenProject(descriptor, options))
            {
                m_RelocationNeedsReopen = true;
                m_Editor.m_ContentBrowserPanel->Refresh();
                m_Editor.m_ContentBrowserPanel->ReportRelocationError("Asset moved. Reopen the project to reload documents.");
                return m_Editor.ActionFailed("Asset moved on disk. Reopen the project: " + m_Editor.m_ActionError);
            }
            if (m_ShowProject)
            {
                m_Startup = relocated(m_Startup);
                for (auto* image : {&m_ApplicationDraft.Icon, &m_ApplicationDraft.SplashImage})
                    if (!image->empty()) *image = std::filesystem::u8path(relocated(image->generic_u8string()));
                m_Module = relocated(m_Module);
                auto& environment = m_SceneDefaultsDraft.Presentation.Environment.Asset;
                environment = std::filesystem::u8path(relocated(environment.generic_u8string()));
            }
            m_Editor.m_ContentBrowserPanel->Reveal(root / to, false);
            Notify("Moved " + from.generic_u8string() + " to " + to.generic_u8string());
            return true;
        });
    }

    void AuthoringPanel::FlushWorkspace() {
        if (!m_State)
            return;
        try {
            CaptureWorkspace();
            m_State->SaveSession();
            if (!m_WorkspaceProject.empty())
                m_State->SaveWorkspace(m_WorkspaceProject, m_Workspace);
            m_PersistenceError.clear();
        } catch (const std::exception &e) {
            m_PersistenceError = e.what();
            Notify("Editor state not saved: " + m_PersistenceError, spdlog::level::warn);
        }
    }
    void AuthoringPanel::WorkspaceControls() {
        if (!m_State)
            return;
        if (!m_State->Diagnostic.empty())
            ImGui::TextWrapped("%s", m_State->Diagnostic.c_str());
        if (!m_PersistenceError.empty())
            ImGui::TextWrapped("%s", m_PersistenceError.c_str());
        if (!Application::Get().GetImGuiLayer()->OwnsWorkspace())
            ImGui::TextWrapped("Another editor owns shared session/layout writes. This instance "
                               "saves separate snapshots under UserData/instances.");
        if (ImGui::Button("Open editor data folder"))
            FileDialogs::OpenPath(Resources::Get().UserData.generic_u8string());
        PropertyUI::Help("Contains machine-local settings, workspaces, instance snapshots and "
                         "original recovery copies.");
        if (ImGui::Button("Reload session baseline")) {
            auto *gui = Application::Get().GetImGuiLayer();
            m_State = std::make_unique<EditorState>(gui->OwnsWorkspace(), gui->InstanceToken());
            if (!m_WorkspaceProject.empty())
                m_State->LoadWorkspace(m_WorkspaceProject);
            m_WrittenState.clear();
            m_PersistenceError.clear();
        }
        if (ImGui::Button("Reload saved preferences")) {
            m_Preferences = EditorPreferences::Load(m_PreferenceRecovery);
            m_Draft = m_Preferences;
        }
        PropertyUI::WrapButton("Reset session settings");
        if (ImGui::Button("Reset session settings"))
            try {
                m_State->Session = {};
                CaptureWorkspace();
                m_State->SaveSession(true);
                m_State->Diagnostic.clear();
                m_PersistenceError.clear();
            } catch (const std::exception &e) {
                m_Editor.ActionFailed(e.what());
            }
        if (!m_MissingProject.empty()) {
            ImGui::TextWrapped("Remembered project unavailable: %s. File > Recent Projects / New "
                               "Project remain available.",
                               m_MissingProject.c_str());
            const auto can = Availability(EditorAction::ReplaceProject);
            ImGui::BeginDisabled(!can);
            if (ImGui::Button("Locate remembered project")) {
                const auto chosen = FileDialogs::OpenFile("Hazel project\0*.hproj\0");
                if (!chosen.empty()) {
                    const auto previous = m_MissingProject;
                    const auto path = std::filesystem::u8path(chosen);
                    Guard(OperationIntent::OpenProject, [this, previous, path] {
                        if (!m_Editor.OpenProject(path))
                            return false;
                        m_PreviousWorkspace = previous;
                        m_MissingProject.clear();
                        return true;
                    });
                }
            }
            ImGui::EndDisabled();
            PropertyUI::Help(can.Reason);
            PropertyUI::WrapButton("Forget remembered project");
            if (ImGui::Button("Forget remembered project")) {
                m_State->Session.LastProject.clear();
                m_MissingProject.clear();
                FlushWorkspace();
            }
        }
        if (!m_WorkspaceProject.empty()) {
            const auto can = Availability(EditorAction::ReplaceScene);
            ImGui::BeginDisabled(!can);
            if (!m_Workspace.Scene.empty()) {
                ImGui::TextWrapped("Remembered scene: %s", m_Workspace.Scene.c_str());
                if (ImGui::Button("Open remembered scene")) {
                    const auto path = ScenePath(m_Workspace.Scene);
                    Guard(OperationIntent::OpenScene,
                          [this, path] { return m_Editor.OpenScene(path); });
                }
            }
            if (!m_MissingScene.empty()) {
                PropertyUI::WrapButton("Locate scene");
                if (ImGui::Button("Locate scene")) {
                    auto path = FileDialogs::OpenFile("Hazel scene\0*.hazel\0");
                    if (!path.empty()) {
                        const auto file = std::filesystem::u8path(path);
                        Guard(OperationIntent::OpenScene,
                              [this, file] { return m_Editor.OpenScene(file); });
                    }
                }
                PropertyUI::WrapButton("Forget missing scene");
                if (ImGui::Button("Forget missing scene")) {
                    m_MissingScene.clear();
                    m_Workspace.Scene = SceneReference(m_Editor.m_EditorScenePath);
                    FlushWorkspace();
                }
            }
            ImGui::EndDisabled();
            PropertyUI::Help(can.Reason);
            const auto editable = Availability(EditorAction::EditAsset);
            ImGui::BeginDisabled(!editable);
            if (ImGui::Button("Forget workspace for this project") &&
                Require(EditorAction::EditAsset))
                try {
                    m_Workspace = {};
                    m_MissingScene.clear();
                    m_State->SaveWorkspace(m_WorkspaceProject, m_Workspace, true);
                    m_State->Diagnostic.clear();
                    Notify("Workspace reset; authored documents and dock layout retained");
                } catch (const std::exception &e) {
                    m_Editor.ActionFailed(e.what());
                }
            if (!m_PreviousWorkspace.empty() && ImGui::Button("Associate previous workspace") &&
                Require(EditorAction::EditAsset))
                try {
                    m_State->Associate(std::filesystem::u8path(m_PreviousWorkspace),
                                       m_WorkspaceProject);
                    m_Workspace = m_State->LoadWorkspace(m_WorkspaceProject);
                    RestoreWorkspace(false);
                    m_PreviousWorkspace.clear();
                } catch (const std::exception &e) {
                    m_Editor.ActionFailed(e.what());
                }
            ImGui::EndDisabled();
            PropertyUI::Help(editable.Reason);
        }
    }
} // namespace Hazel
