// Modified in this fork from TheCherno/Hazel 1feb705.
#pragma once
#include "Authoring/UIInspectorEditing.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Renderer/Scene/PathTrace.h"
#include <optional>
#include <deque>

#include "Hazel.h"
#include "Hazel/Events/KeyEvent.h"
#include "Hazel/Events/MouseEvent.h"
#include "Panels/SceneHierarchyPanel.h"
#include "Panels/RenderStudio.h"
#include "Panels/ContentBrowserPanel.h"
#include "Authoring/UIRectEditing.h"
#include "UI/UIBindingEditor.h"

#include "Hazel/Renderer/Cameras/NavigationCamera.h"
#include "Camera/ViewportNavigation.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Core/FileDocument.h"
#include "Hazel/Core/DocumentLoadReport.h"

#include <imgui.h>

namespace Hazel {

	class AuthoringPanel;
    struct ProjectWorkspace;
    class LoadingUI;
    class ConsoleModel;
    class ConsoleSession;

	class EditorLayer : public Layer
	{
        friend class EditorWorkflowSmoke;
        friend class AuthoringPanel;
        friend class RenderStudio;
        RenderStudio m_Studio;
        bool m_RetryCloseAfterStill=false;
	public:
		explicit EditorLayer(std::shared_ptr<ConsoleModel> console = {});
		virtual ~EditorLayer();

		virtual void OnAttach() override;
		virtual void OnDetach() override;

		void OnUpdate(Timestep ts) override;
		virtual void OnImGuiRender() override;
		void OnEvent(Event& e) override;
	private:
		bool OnKeyPressed(KeyPressedEvent& e);
		bool OnMouseButtonPressed(MouseButtonPressedEvent& e);

		void OnOverlayRender();
        void UpdateNavigation(Timestep ts);
        void FrameSelection();
        bool NavigationBlocked() const;
        bool RouteNavigationScroll(float steps,bool focused);
        bool CanFitRayPreview() const;
        void LayoutViewport();
        glm::vec2 ViewportMouse() const;
        glm::vec2 ViewportFramebufferPoint(glm::vec2 logical) const;
        glm::uvec2 ViewportFramebufferExtent() const;
        bool RuntimeUIWidgetBlocksInput() const;

		bool OpenProject();
        struct ProjectOpenOptions {
            bool WithoutScene=false,SaveDescriptor=false;
            std::filesystem::path Assets,Scene;
            // During relocation, preserve the currently edited scene independently of the startup scene.
            const ProjectWorkspace* RelocatedWorkspace = nullptr;
            std::optional<ProjectConfig> Config;
        };
		bool OpenProject(const std::filesystem::path& path);
        bool OpenProject(const std::filesystem::path& path,const ProjectOpenOptions& options);
		bool SaveProject();

		void NewScene(std::optional<NewSceneDefaults> overrideDefaults = {});
		bool OpenScene();
		bool OpenScene(const std::filesystem::path& path);
		bool SaveScene();
		bool SaveSceneAs();
        bool SaveSceneAs(const std::filesystem::path& path);

		bool SerializeScene(Ref<Scene> scene, const std::filesystem::path& path);
		bool ReloadScripts();
		bool ActionFailed(const std::string& message);
		void ClearSceneObservers();

        bool OnScenePlay(bool useSavedAssets = false);
        bool OnSceneSimulate(bool useSavedAssets = false);
		void OnSceneStop();
		void OnScenePause();

		void OnDuplicateEntity();

        std::unique_ptr<ConsoleSession> m_ConsoleSession;
        std::shared_ptr<ConsoleModel> m_Console;

		// UI Panels
		void UI_Toolbar();
        bool OverViewportControls(ImVec2 point) const;
	private:


        SceneRenderView m_RenderView;
        uint64_t m_LightingRevision = 0;
        Scope<SceneRenderView> m_ShotView;
        SceneCameraView m_LastShot;
        std::optional<NavigationCamera> m_BeforePilot;
        struct PilotStart
        {
            glm::mat4 View{1}, World{1};
            uint64_t Scene = 0, Lifetime = 0, Component = 0;
        } m_PilotStart;
        struct Inset;
        Ref<Inset> m_Inset;
        bool m_InsetVisible = false, m_InsetControl = false;
        float m_PrePilotSpeed = 3;
        void UpdateInset(Timestep dt);
        void InsetInput();
        void DrawInset();
        bool ArmInsetFocus(Entity camera);
        void RetireInset();
        std::string m_InsetHint;
        uint64_t m_PreviewID = 0;
        bool m_Thirds = false, m_PickingFocus = false;
        std::string m_ShotHint;
        void ExitCamera();
        void InspectCamera(uint64_t id, bool pilot);
        bool WriteCamera(uint64_t id, float focus = 0);
        void CameraMenu();
        void DrawCameraGate();
        void PickCameraFocus(glm::vec2 pixel);
        void DrawPathView(glm::uvec2 pixels);
        void ReleasePathView();
        Ref<PathView> m_PathView=CreateRef<PathView>();
        bool m_PathEnabled=false, m_PathPaused=false, m_PathActive=false;
        int m_PathResolution=320, m_PathTarget=256, m_PathDepth=4;
        std::string m_PathError, m_PathStatus;
        Ref<Framebuffer> m_Framebuffer;
        std::string m_ViewportMemoryError;
        Ref<Framebuffer> m_ViewportOutput, m_OutputComposition;

		Ref<Scene> m_ActiveScene;
		Ref<Scene> m_EditorScene;
        RuntimeSession m_RuntimeSession;
		std::filesystem::path m_EditorScenePath;
		std::filesystem::path m_ProjectPath;
		std::string m_ActionError;
        FileDocument m_SceneFile,m_ProjectFile;
        DocumentLoadReport m_SceneLoad,m_ProjectLoad,m_OpenLoad;
        std::filesystem::path m_OpenPath;
        bool m_OpenIsProject=false;
        Ref<Font> m_Font;

		Entity m_HoveredEntity;
        uint64_t m_PickingScene = 0, m_PickingEpoch = 0;


		NavigationCamera m_NavigationCamera;
        ViewportNavigation m_Navigation;


		bool m_ViewportFocused = false, m_ViewportHovered = false;
		bool m_PresentationViewport = false;
        ViewportRayRequest m_RayRequest;
        std::deque<Ref<ViewportRayFrame>> m_RayFrames;
        Ref<ViewportRayFrame> m_DisplayedRays, m_RaySample;
        double m_NextRaySample=0;
        void ResetRayEvidence();
        void BeginViewportRays(glm::uvec2 extent);
        void RayMenu();
        bool m_RayPreview = false;
        // Zero keeps the docked viewport's ordinary gate and native display density.
        glm::uvec2 m_RayExtent{}, m_FittedExtent{};
        glm::vec2 m_ViewportPanelSize{}, m_ViewportPanelOrigin{};
        glm::vec2 m_ViewportImageSize{}, m_ViewportImageOrigin{};
        glm::vec2 m_ViewportSize = { 0.0f, 0.0f };
        glm::vec2 m_ViewportPixelScale{1.0f};
		glm::vec2 m_ViewportBounds[2] = {};


		int m_GizmoType = -1;
        bool m_WorldGizmo = false;
        UIRectEditSession m_UIEdit;
        UIInspectorEditing m_GizmoEdit;
        glm::vec2 m_UIGestureStart{};
        bool m_ShowUIDebugger=false,m_UIBoundsOverlay=false,m_UIClipOverlay=false,m_UIHitOverlay=false;
        void UI_RectEditing();
        UIBindingEditor m_UIOverride;
        uint64_t m_UIOverrideSession=0;
        void UI_Debugger();
        void UI_DebugOverlay();
        int m_UIPreview=0;
        std::string m_GizmoError;

		Ref<Texture2D> m_GridTexture;
        bool m_CheckedLegacyToolbar = false;
        bool m_ShowGrid = true, m_ObjectIcons = true, m_SelectionDetails = true, m_GameView = false;
        float m_CameraSpeed = 3;
        int m_ViewportPage = 0;
        int m_CameraGuide = 0;
        void ViewportMenu();
        void DrawObjectIcons();
        uint32_t m_LightGrip = 0;
        void CancelLightGrip();
        bool DrawLightGizmos();
        bool DrawRectLight();
        void ViewportStatus(ImVec2 at, float width);
        ImVec2 m_ToolbarMin{}, m_ToolbarMax{};
        bool m_ShowPhysicsColliders = false;
        bool m_ShowStats = true;
        bool m_ResetWorkspaceLayout = false;
        uint64_t m_EditorSelection = 0;

		enum class SceneState
		{
			Edit = 0, Play = 1, Simulate = 2
		};
		SceneState m_SceneState = SceneState::Edit;

		// Panels
		SceneHierarchyPanel m_SceneHierarchyPanel;
		Scope<ContentBrowserPanel> m_ContentBrowserPanel;
        Scope<AuthoringPanel> m_Authoring;
        Scope<LoadingUI> m_Loading;
        bool m_CloseAfterLoading=false;

		// Editor resources
		Ref<Texture2D> m_IconAtlas;
	};

}
