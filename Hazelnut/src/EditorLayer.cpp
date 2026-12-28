// Modified from TheCherno/Hazel for this fork’s editor and rendering workflows.
#include "Hazel/Core/FileDocument.h"
#include "UI/EditorIcons.h"
#include <Hazel/Renderer/Scene/PresentationResolution.h>
#include "UI/MaterialPreview.h"
#include "Hazel/ImGui/ImGuiLayer.h"
#include "Hazel/Renderer/Color.h"
#include "EditorLayer.h"
#include "Authoring/LightEditing.h"
#include "Camera/CameraGuide.h"
#include "Hazel/Scene/RuntimeReadiness.h"
#include "Hazel/Scripting/ScriptInitializationError.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Assets/AssetRelocation.h"
#include "Authoring/AuthoringPanel.h"
#include "Authoring/LoadingUI.h"
#include "ContentBrowserPayload.h"
#include "Hazel/Assets/NativeStarter.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/OperationProgress.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Events/ApplicationEvent.h"
#include "Hazel/Math/Math.h"
#include "Hazel/Project/ProjectSerializer.h"
#include "Hazel/Renderer/Text/Font.h"
#include "Hazel/Scene/SceneSerializer.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include "Hazel/Utils/PlatformUtils.h"
#include "UI/PropertyUI.h"
#include "Platform/macOS/Metal/MetalMemoryAdmissionError.h"

#include <imgui.h>
#include <array>
#include <cstdio>
#include <imgui_internal.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "ImGuizmo.h"

namespace Hazel {


	EditorLayer::EditorLayer(std::shared_ptr<ConsoleModel> console)
		: Layer("EditorLayer")
	{
        if(!console){m_ConsoleSession=std::make_unique<ConsoleSession>();console=m_ConsoleSession->Model;}
        m_Console=std::move(console);
		m_Font = Font::GetDefault();
	}

	EditorLayer::~EditorLayer() = default;

	void EditorLayer::OnAttach()
	{
		HZ_PROFILE_FUNCTION();


        PropertyUI::ApplyEditorStyle();
        auto icons = TextureSpecification::ImGuiFile();
        icons.MagFilter = icons.MinFilter = TextureFilter::Linear;
        m_IconAtlas = Texture2D::Create(Resources::Resolve("Icons/Lucide.png").generic_u8string(),icons);
		FramebufferSpecification fbSpec;
		fbSpec.Attachments = { FramebufferTextureFormat::RGBA16F, FramebufferTextureFormat::RED_INTEGER, FramebufferTextureFormat::Depth };
		fbSpec.Width = 1280;
		fbSpec.Height = 720;
		m_Framebuffer = Framebuffer::CreateEditor(fbSpec);
        m_Framebuffer->ConfigureSceneReconstruction();
        fbSpec.Attachments={FramebufferTextureFormat::RGBA8};m_ViewportOutput=Framebuffer::CreateEditor(fbSpec);

		m_EditorScene = CreateRef<Scene>();
		m_ActiveScene = m_EditorScene;
        m_NavigationCamera = NavigationCamera(30.0f,1.778f,.1f,1000.f);
        m_Authoring=CreateScope<AuthoringPanel>(*this);
        m_Loading=CreateScope<LoadingUI>();
        m_Authoring->MarkSceneSaved();
        Application::Get().SetCloseRequest([this] {
            if (m_Loading && m_Loading->Busy()) {
                m_CloseAfterLoading = true;
                m_Loading->Cancel();
            } else m_Authoring->RequestClose();
        });
        Application::Get().SetBackgroundTick([this] {
            if (m_CloseAfterLoading && !m_Loading->Busy()) {
                m_CloseAfterLoading = false;
                m_Authoring->RequestClose();
                return;
            }
            // A watched assembly can fail recreation even with a minimized viewport.
            if (m_SceneState == SceneState::Play && m_RuntimeSession.HasScriptFault()) {
                OnSceneStop();
                m_Authoring->Report(AuthoringPanel::Issue::Play, "Play stopped · Script initialization failed", m_RuntimeSession.GetError());
                ActionFailed(m_RuntimeSession.GetError());
            }
            if (m_Authoring) m_Authoring->PollTools();
            m_Studio.Tick(m_ActiveScene);
            // The editor may have accepted new edits while Studio was draining.
            if (m_RetryCloseAfterStill && !m_Studio.Busy())
                m_Authoring->RequestClose();
        });

        std::vector<std::string> arguments;
        const auto args=Application::Get().GetSpecification().CommandLineArgs;
        for(int i=0;i<args.Count;++i)arguments.emplace_back(args[i]);
        m_Authoring->Startup(arguments);
        if (!m_OpenLoad.Error.empty()) {
            Application::Get().SetSmokeReadiness([reason=m_OpenLoad.Error]() -> std::string {
                throw std::runtime_error(reason);
            });
        } else if (m_PathEnabled) {
            Application::Get().SetSmokeReadiness([this, guided=m_PathView->Options.Denoised]() -> std::string {
                if (!m_PathError.empty()) throw std::runtime_error(m_PathError);
                if (guided != m_PathView->Options.Denoised)
                    throw std::runtime_error("Requested MetalFX preview fell back to Reference");
                return m_PathView->StartupWait();
            });
        }
        if (m_PresentationViewport) {
            if (auto size = ReadPresentationExtent("HAZEL_OUTPUT_RESOLUTION"))
                Application::Get().GetWindow().SetFramebufferSize(size->x, size->y);
        }

		Renderer2D::SetLineWidth(4.0f);
	}

	void EditorLayer::OnDetach()
    {
        RetireInset();
		HZ_PROFILE_FUNCTION();
        Application::Get().SetSmokeReadiness({});
        Application::Get().SetCloseRequest({});
        Application::Get().SetBackgroundTick({});
        if(m_Authoring) {
            m_Authoring->CancelEdits();
            m_Authoring->FlushWorkspace();
        }
        m_Studio={};
        m_SceneHierarchyPanel.BindHistory(nullptr);
        MaterialPreview::Bind(nullptr);
        m_Authoring.reset();
        m_Loading.reset();
        if (m_SceneState != SceneState::Edit) OnSceneStop();
        ClearSceneObservers();
        m_ActiveScene.reset(); m_EditorScene.reset(); m_Font.reset();
        m_RenderView.Reset();
        m_Framebuffer.reset();
        m_ViewportOutput.reset();
        m_IconAtlas.reset();
        Icons::Atlas=nullptr;
        m_OutputComposition.reset();
    }

	void EditorLayer::OnUpdate(Timestep ts)
    try
	{
		HZ_PROFILE_FUNCTION();
        if(m_Authoring) m_Authoring->Tick(ts);
        m_RenderView.ShadowMaps = {};
        if (m_ShotView) m_ShotView->ShadowMaps = {};
        if (m_Authoring) m_LightingRevision = m_Authoring->SceneHistory().Revision();
        // The still owns transport, not the runtime clock. Continue simulation
        // without recording viewport work against its frozen scene.
        const bool suspended=RenderCommand::IsConfigured() && RenderCommand::Backend().ViewportSuspended();
        if (suspended) ResetRayEvidence();
        if (suspended && m_SceneState==SceneState::Edit) return;
        if (!suspended) MaterialPreview::RenderNext();

        // Change target, projection and mouse mapping together at the next render.
        // The menu can change the request after this frame has already been drawn.
        const bool fit = m_RayPreview && CanFitRayPreview();
        const auto fixed = fit && m_RayExtent.x && m_RayExtent.y ? m_RayExtent : glm::uvec2(0);
        if (fit != m_RenderView.CompatiblePreview || fixed != m_FittedExtent) {
            m_RenderView.CompatiblePreview = fit;
            m_FittedExtent = fixed;
            LayoutViewport();
            m_HoveredEntity = {};
            m_ViewportHovered = false;
            m_Framebuffer->ResetEditorReadback();
            if (m_OutputComposition) m_OutputComposition->ResetEditorReadback();
        }

        if (m_SceneState != SceneState::Play)
            m_ActiveScene->OnViewportResize((uint32_t)m_ViewportSize.x, (uint32_t)m_ViewportSize.y);

        m_NavigationCamera.SetViewportSize(m_ViewportSize.x,m_ViewportSize.y);
        const auto pixels=ViewportFramebufferExtent();
        if (!pixels.x || !pixels.y) {
            ResetRayEvidence();
            RetireInset();
            ReleasePathView();
            m_RenderView.Suspend();
            if (m_SceneState == SceneState::Play) m_RuntimeSession.ResizeFramebuffer(0,0);
            if (m_ShotView) m_ShotView->Suspend();
            m_HoveredEntity = {};
            return;
        }
        // One edit tick before choosing a viewport. Projecting another view
        // or sealing a still must never advance the scene clock.
        if (m_SceneState==SceneState::Edit) m_ActiveScene->AdvanceDaylight(ts.GetSeconds());
        const bool path=m_PathEnabled;
        const auto internal = (path || fit) ? pixels :
            SceneRenderExtent(pixels,m_ActiveScene->Presentation().RenderScalePercent);
        auto resize = [](const Ref<Framebuffer>& surface, glm::uvec2 size) {
            const auto& spec = surface->GetSpecification();
            if (spec.Width != size.x || spec.Height != size.y) surface->Resize(size.x, size.y);
        };
        if (m_PreviewID) {
            auto camera = m_EditorScene->GetEntityByUUID(m_PreviewID);
            if (!camera || !camera.HasComponent<CameraComponent>() || path || m_GameView) ExitCamera();
        }
        if (!m_PreviewID || m_BeforePilot) UpdateNavigation(ts);
        if (!suspended) BeginViewportRays(internal);
        Renderer2D::ResetStats();
        if (!suspended) {
            resize(m_Framebuffer, internal);
            resize(m_ViewportOutput, pixels);
            m_Framebuffer->SetOutputSize(pixels);
            if (path && m_SceneState==SceneState::Edit) {
                auto before = m_ActiveScene->PublishedRenderScene();
                DrawPathView(pixels);
                if (before != m_ActiveScene->PublishedRenderScene() && m_PathError.empty())
                    UpdateInset(ts);
                else RetireInset();
                return;
            }
            if (!path) ReleasePathView();
            else {
                if (!m_PathActive) {
                    m_Framebuffer->ResetEditorReadback();
                    m_RenderView.Suspend();
                    m_RuntimeSession.ResetCameraHistory();
                    m_PathActive=true;
                }
                m_PathView->Options.Depth=m_PathDepth;
                m_PathView->ReferenceEdge=m_PathResolution;
                m_PathView->ReferenceTarget=unsigned(m_PathTarget);
                m_PathView->Paused=m_PathPaused;
                if (m_SceneState==SceneState::Play) m_RuntimeSession.SetPathView(m_PathView);
                else m_RenderView.Paths=m_PathView;
            }
            m_Framebuffer->Bind();
            auto extent=m_Framebuffer->PresentationResolution().Output.Extent;
            m_ActiveScene->SetUIFramebufferSize({extent.x,extent.y});
            if (m_SceneState==SceneState::Play) m_RuntimeSession.ResizeFramebuffer(extent.x,extent.y);
            m_Framebuffer->ClearEditor(m_ActiveScene->Presentation().Background);
            m_Framebuffer->ClearAttachment(1,-1);
        }

		switch (m_SceneState)
		{
			case SceneState::Edit:
			{
                auto selected=m_SceneHierarchyPanel.GetSelectedEntity();
                m_ActiveScene->SetUIPreviewTarget(selected&&selected.BelongsTo(m_ActiveScene.get())?uint64_t(selected.GetUUID()):0);
                if (m_PreviewID) {
                    auto shot = m_ActiveScene->PreviewShot(m_PreviewID,*m_ShotView,m_Framebuffer,ts,
                        m_BeforePilot ? &m_NavigationCamera : nullptr);
                    if (m_LastShot.ViewProjection != shot.ViewProjection || !(m_LastShot.Output == shot.Output)) {
                        m_Framebuffer->ResetEditorReadback();
                        if (m_OutputComposition) m_OutputComposition->ResetEditorReadback();
                    }
                    m_LastShot = shot;
                } else m_ActiveScene->OnUpdateEditor(ts, m_NavigationCamera, &m_RenderView, m_Framebuffer);
                break;
			}
			case SceneState::Simulate:
			{
                try { m_ActiveScene->OnUpdateSimulation(ts, m_NavigationCamera, &m_RenderView, m_Framebuffer); }
                catch (const ReadinessError& error) {
                    if (!suspended) m_Framebuffer->Cancel();
                    OnSceneStop();
                    m_Authoring->Report(AuthoringPanel::Issue::Simulation, "Simulation stopped", error.what());
                    ActionFailed(error.what());
                    return;
                }
                break;
			}
			case SceneState::Play:
			{
                m_RuntimeSession.Resize(static_cast<uint32_t>(m_ViewportSize.x), static_cast<uint32_t>(m_ViewportSize.y));
                const bool uiInput=m_ViewportFocused && Input::IsFocused() && !RuntimeUIWidgetBlocksInput();
                m_RuntimeSession.SetInput(ViewportMouse(),uiInput);
                m_RuntimeSession.SetGameplayInputEnabled(uiInput && (m_ViewportHovered || m_RuntimeSession.GameplayPointerCaptured()));
                m_RuntimeSession.UpdateCameraInspection(ts,uiInput,m_ViewportHovered);
                m_RuntimeSession.SetRenderTarget(m_Framebuffer);
                try { m_RuntimeSession.Update(ts); }
                catch (const std::invalid_argument& error) {
                    if (!path) throw;
                    m_Framebuffer->Cancel();
                    m_PathError=error.what();
                    m_PathStatus="Path tracing unavailable";
                    m_PathView->Reset();
                    return;
                }
                if (m_RuntimeSession.HasScriptFault() || !m_RuntimeSession.GetScene()) {
                    if (!suspended) m_Framebuffer->Cancel();
                    OnSceneStop();
                    m_Authoring->Report(AuthoringPanel::Issue::Play, m_RuntimeSession.HasScriptFault() ?
                        "Play stopped · Script initialization failed" : "Play stopped · Physics registration failed",
                        m_RuntimeSession.GetError());
                    ActionFailed(m_RuntimeSession.GetError());
                    return;
                }
                if (m_RuntimeSession.ConsumeExitRequest()) {
                    // Never tag the last runtime pick plane with the restored Edit epoch.
                    if (!suspended) m_Framebuffer->Cancel();
                    OnSceneStop();
                    return;
                }
                if (m_ActiveScene != m_RuntimeSession.GetScene()) {
                    ClearSceneObservers();
                    m_ActiveScene = m_RuntimeSession.GetScene();
                    m_SceneHierarchyPanel.SetContext(m_ActiveScene);
                    m_ActionError.clear();
                }
                if (!m_RuntimeSession.GetError().empty()) m_ActionError = m_RuntimeSession.GetError();
				break;
			}
		}

        if (suspended) return;
        if (path) {
            m_HoveredEntity={};
            m_PathError=m_ActiveScene->RenderError();
            m_PathStatus=m_PathView->Options.Denoised ? "MetalFX / "+std::to_string(m_PathView->Displayed())+" displayed" :
                m_PathView->Completed ? std::to_string(m_PathView->Displayed())+" spp displayed" : "Changing scene / Reference preview";
            m_Framebuffer->Unbind();
            m_Framebuffer->EncodeOutput(m_ViewportOutput,false);
            return;
        }
        auto composed = m_Framebuffer;
        if (m_Framebuffer->NeedsOutputComposition()) {
            composed = m_Framebuffer->BeginOutputComposition(m_OutputComposition);
            m_ActiveScene->RenderUI();
        } else m_OutputComposition.reset();
        auto pointer=ViewportFramebufferPoint(ViewportMouse());float mx=pointer.x,my=pointer.y;
        m_HoveredEntity = {};
        // Reject outstanding signed readbacks across structural changes, including undo.
        if (m_PickingScene != m_ActiveScene->RenderEpoch() || m_PickingEpoch != m_ActiveScene->PickingEpoch()) {
            m_PickingScene = m_ActiveScene->RenderEpoch();
            m_PickingEpoch = m_ActiveScene->PickingEpoch();
            m_Framebuffer->ResetEditorReadback();
            if (m_OutputComposition) m_OutputComposition->ResetEditorReadback();
        }
        const auto geometry = composed->PresentationResolution();
        if (const auto texel = geometry.OutputToScene({mx,my}))
        {
            const int row = int(geometry.Scene.Allocation.y) - 1 - int(texel->y);
            const int pixelData = composed->ReadEditorEntity(int(texel->x), row);
            if (pixelData != -1) m_HoveredEntity = Entity(static_cast<entt::entity>(pixelData), m_ActiveScene.get());
        }

        if (!m_PreviewID && !m_GameView) composed->BeginEditorOverlays();
        OnOverlayRender();

		composed->Unbind();
        composed->RequestFocusDepth(m_PickingFocus);
        composed->EncodeOutput(m_ViewportOutput);
        if (m_RenderView.Rays && m_ActiveScene->RenderError().empty()) {
            m_ViewportOutput->TrackViewportRays(m_RenderView.Rays);
            m_RayFrames.push_back(m_RenderView.Rays);
        } else if (m_RenderView.Rays) ResetRayEvidence();
        if(!m_PreviewID && !m_GameView && m_SceneState!=SceneState::Play){
            auto selected=m_SceneHierarchyPanel.GetSelectedEntity();
            if(selected&&selected.BelongsTo(m_ActiveScene.get())&&selected.HasComponent<MeshRendererComponent>()) {
                const auto scale = m_FittedExtent.x ? glm::vec2(pixels) / m_ViewportImageSize : m_ViewportPixelScale;
                const int width = std::clamp(int(std::ceil(2 * std::max(scale.x,scale.y))),1,8);
                composed->DrawEntityOutlineTo(m_ViewportOutput,int(entt::entity(selected)),width,ColorSpace::ToSRGB(glm::vec4(1,.5f,0,1)));
            }
        }
        if (m_SceneState == SceneState::Edit && m_ActiveScene->RenderError().empty())
            UpdateInset(ts);
        else RetireInset();
        m_ViewportMemoryError.clear();
	}
    catch (const MetalMemoryAdmissionError& error)
    {
        ResetRayEvidence();
        RetireInset();
        Renderer2D::CancelScene();
        if (m_OutputComposition) m_OutputComposition->Cancel();
        m_Framebuffer->Cancel();
        if (m_ViewportMemoryError != error.what()) HZ_CORE_WARN("Hazelnut viewport frame deferred: {}", error.what());
        m_ViewportMemoryError = error.what();
    }

	void EditorLayer::OnImGuiRender()
	{

		HZ_PROFILE_FUNCTION();
        ImGuizmo::BeginFrame();
        Icons::Atlas = ImGuiLayer::Texture(m_IconAtlas->GetEditorTexture());

		// Note: Switch this to true to enable dockspace
		static bool dockspaceOpen = true;
		static bool opt_fullscreen_persistant = true;
		bool opt_fullscreen = opt_fullscreen_persistant;
		static ImGuiDockNodeFlags dockspace_flags = ImGuiDockNodeFlags_None;

		// We are using the ImGuiWindowFlags_NoDocking flag to make the parent window not dockable into,
		// because it would be confusing to have two docking targets within each others.
		ImGuiWindowFlags window_flags = ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking;
		if (opt_fullscreen)
		{
			ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(viewport->Pos);
			ImGui::SetNextWindowSize(viewport->Size);
			ImGui::SetNextWindowViewport(viewport->ID);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
			window_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
			window_flags |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
		}

		// When using ImGuiDockNodeFlags_PassthruCentralNode, DockSpace() will render our background and handle the pass-thru hole, so we ask Begin() to not render a background.
		if (dockspace_flags & ImGuiDockNodeFlags_PassthruCentralNode)
			window_flags |= ImGuiWindowFlags_NoBackground;

		// Important: note that we proceed even if Begin() returns false (aka window is collapsed).
		// This is because we want to keep our DockSpace() active. If a DockSpace() is inactive,
		// all active windows docked into it will lose their parent and become undocked.
		// We cannot preserve the docking relationship between an active window and an inactive docking, otherwise
		// any change of dockspace/settings would lead to windows being stuck in limbo and never being visible.
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::Begin("DockSpace Demo", &dockspaceOpen, window_flags);
		ImGui::PopStyleVar();

		if (opt_fullscreen)
			ImGui::PopStyleVar(2);

		// DockSpace
		ImGuiIO& io = ImGui::GetIO();


		if (ImGui::BeginMenuBar())
		{
            if(!io.WantTextInput && !io.KeyShift && !io.KeyCtrl && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_F10))ImGui::SetKeyboardFocusHere();
			if (ImGui::BeginMenu("File"))
			{
                if(m_Authoring) { m_Authoring->FileMenu(); }

				ImGui::EndMenu();
			}

            if(m_Authoring) m_Authoring->Menus();

            if(m_Authoring)m_Authoring->Caption();
			ImGui::EndMenuBar();
		}

        if(m_Authoring)m_Authoring->Status();
        if (const char* warning = ScriptEngine::ReloadWarning()) {
            ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
            ImGui::TextColored(ImVec4(1.0f,0.72f,0.28f,1.0f), "%s", warning);
            ImGui::PopTextWrapPos();
        }
		if (io.ConfigFlags & ImGuiConfigFlags_DockingEnable)
		{
			ImGuiID dockspace_id = ImGui::GetID("MyDockSpace");
            if (m_ResetWorkspaceLayout)
            {
                m_ResetWorkspaceLayout = false;
                ImGui::DockBuilderRemoveNode(dockspace_id);
                ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
                ImGui::DockBuilderSetNodeSize(dockspace_id, ImGui::GetContentRegionAvail());
                ImGuiID center = dockspace_id;
                const auto hierarchy = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, .17f, nullptr, &center);
                const auto inspector = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, .26f, nullptr, &center);
                const auto assets = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, .32f, nullptr, &center);
                ImGui::DockBuilderDockWindow("Scene Hierarchy", hierarchy);
                ImGui::DockBuilderDockWindow("Properties", inspector);
                ImGui::DockBuilderDockWindow("Content Browser", assets);
                ImGui::DockBuilderDockWindow("Stats", assets);
                ImGui::DockBuilderDockWindow("Console", assets);
                ImGui::DockBuilderDockWindow("Problems", assets);
                ImGui::DockBuilderDockWindow("###Material", inspector);
                ImGui::DockBuilderDockWindow("Viewport", center);
                ImGui::DockBuilderDockWindow("Render Studio", center);
                ImGui::DockBuilderFinish(dockspace_id);
                ImGui::SetWindowFocus("Viewport");
            }
            if (!m_CheckedLegacyToolbar)
            {
                m_CheckedLegacyToolbar=true;
                auto* legacy=ImGui::FindWindowSettingsByID(ImHashStr("##toolbar"));
                auto* node=legacy && legacy->DockId ? ImGui::DockBuilderGetNode(legacy->DockId) : nullptr;
                if (node && node->ParentNode && node->IsLeafNode() && !node->IsCentralNode() &&
                    Application::Get().GetImGuiLayer()->OwnsWorkspace())
                {
                    auto& saved=ImGui::GetCurrentContext()->SettingsWindows;
                    bool shared=false;
                    for(auto* item=saved.begin();item;item=saved.next_chunk(item))
                        if(item!=legacy && item->DockId==legacy->DockId) shared=true;
                    const auto ini=Resources::Get().UserData/"imgui.ini";
                    const auto backup=Resources::Get().UserData/"imgui.before-gallery.ini";
                    std::error_code error;
                    if(!shared && std::filesystem::copy_file(ini,backup,std::filesystem::copy_options::skip_existing,error))
                    {
                        ImGui::DockBuilderRemoveNode(node->ID);
                        legacy->WantDelete=true;
                    }
                }
            }
			ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), dockspace_flags);
		}


		m_SceneHierarchyPanel.OnImGuiRender();
		if (m_ContentBrowserPanel) m_ContentBrowserPanel->OnImGuiRender();

        if(m_ShowStats) {
		ImGui::Begin("Stats",&m_ShowStats, ImGuiWindowFlags_NoFocusOnAppearing);

		auto stats = Renderer2D::GetStats();
		ImGui::Text("Renderer2D Stats:");
		ImGui::Text("Draw Calls: %d", stats.DrawCalls);
		ImGui::Text("Quads: %d", stats.QuadCount);
		ImGui::Text("Vertices: %d", stats.GetTotalVertexCount());
		ImGui::Text("Indices: %d", stats.GetTotalIndexCount());

		ImGui::End();
        }

		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{ 0, 0 });
		ImGuiWindowFlags viewportFlags=m_SceneState==SceneState::Play?ImGuiWindowFlags_NoNavInputs:0;
        if (m_PresentationViewport) {
            const auto* main=ImGui::GetMainViewport();
            ImGui::SetNextWindowViewport(main->ID);
            ImGui::SetNextWindowPos(main->Pos);
            ImGui::SetNextWindowSize(main->Size);
            viewportFlags |= ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoDecoration |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
        }
        m_InsetVisible = ImGui::Begin(m_PresentationViewport?"Presentation viewport":"Viewport",nullptr,viewportFlags);
        m_InsetControl = false;
		auto viewportMinRegion = ImGui::GetWindowContentRegionMin();
		auto viewportMaxRegion = ImGui::GetWindowContentRegionMax();
		auto viewportOffset = ImGui::GetWindowPos();
		m_ViewportBounds[0] = { viewportMinRegion.x + viewportOffset.x, viewportMinRegion.y + viewportOffset.y };
		m_ViewportBounds[1] = { viewportMaxRegion.x + viewportOffset.x, viewportMaxRegion.y + viewportOffset.y };

		m_ViewportFocused = ImGui::IsWindowFocused();
		m_ViewportHovered = ImGui::IsWindowHovered();

		const bool runtimePointer=m_SceneState==SceneState::Play&&m_ActiveScene->IsUICapturingPointer();
        Application::Get().GetImGuiLayer()->BlockEvents(m_SceneState==SceneState::Play
            ? (!m_ViewportFocused || RuntimeUIWidgetBlocksInput())
            : (!m_ViewportFocused || (!m_ViewportHovered&&!runtimePointer&&!m_Navigation.Active()) || io.WantTextInput || ImGui::IsAnyItemActive()));

        m_ToolbarMin = m_ToolbarMax = {};
        const bool chrome = !m_PresentationViewport && Project::GetActive() && !m_GameView;
        if (chrome) UI_Toolbar();
        ImVec2 viewportPanelSize=ImGui::GetContentRegionAvail();
        if (chrome && viewportPanelSize.y > ImGui::GetFontSize()*10 && viewportPanelSize.x > ImGui::GetFontSize()*15) {
            auto pos = ImGui::GetCursorScreenPos();
            viewportPanelSize.y -= ImGui::GetFrameHeight();
            ViewportStatus({pos.x,pos.y+viewportPanelSize.y},viewportPanelSize.x);
        }
        m_ViewportPanelSize = glm::max(glm::vec2(viewportPanelSize.x,viewportPanelSize.y),glm::vec2(0));
        const auto origin = ImGui::GetCursorScreenPos();
        m_ViewportPanelOrigin = {origin.x, origin.y};
        const auto pixelScale=Application::Get().GetImGuiLayer()->CurrentWindowFramebufferScale();
        m_ViewportPixelScale={pixelScale.first,pixelScale.second};
        LayoutViewport();
        const ImVec2 imageOrigin{m_ViewportImageOrigin.x,m_ViewportImageOrigin.y};
        ImGui::SetCursorScreenPos(imageOrigin);
        ImGuiLayer::Image(m_ViewportOutput->GetEditorTexture(),m_ViewportImageSize.x,m_ViewportImageSize.y);
        if (!m_GameView) m_Authoring->DrawAnimationOverlay(m_ViewportBounds[0],m_ViewportSize);
        m_ViewportHovered=ImGui::IsItemHovered() && !OverViewportControls(ImGui::GetMousePos());
        if (m_ActiveScene && !m_ActiveScene->RenderError().empty())
        {
            const ImVec2 at{imageOrigin.x + 8, imageOrigin.y + 8};
            const char *text = m_ActiveScene->RenderError().c_str();
            const auto extent=ImGui::CalcTextSize(text);ImGui::GetWindowDrawList()->AddRectFilled({at.x-4,at.y-3},{at.x+extent.x+4,at.y+extent.y+3},IM_COL32(25,25,25,235));ImGui::GetWindowDrawList()->AddText(at,IM_COL32(255,220,130,255),text);
        }

        if (!m_GameView && m_SceneState==SceneState::Edit) {
            DrawCameraGate();
            InsetInput();
        } else RetireInset();
        if(!m_PreviewID && m_ViewportFocused && !NavigationBlocked() && !m_Navigation.Active() &&
           ImGui::IsKeyPressed(ImGuiKey_Home,false)) m_NavigationCamera.Reset();
        if (!m_PreviewID && !m_GameView && !m_PresentationViewport && Project::GetActive()) DrawObjectIcons();
        const bool resizingPanel = !m_PreviewID && !m_GameView && !m_PresentationViewport &&
            m_SceneState == SceneState::Edit && DrawLightGizmos();
        // Missing handle, tool change, navigation or an invalid projection.
        // Mouse-up explicitly retires its grip after applying the last delta.
        if (!resizingPanel && m_LightGrip) CancelLightGrip();
        if (!m_PreviewID && !m_GameView) {
            UI_RectEditing();
            UI_DebugOverlay();
        }

		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_ITEM"))
			{
				auto path=ContentBrowserPath(payload->Data,payload->DataSize);
                if(path.extension()==".hprefab") m_Authoring->InstantiatePrefab(path);
                else if(path.extension()==".hsprites" || path.extension()==".hsgraph" || path.extension()==".hfont")m_Authoring->SelectAsset(path);
                else if(path.extension()==".hazel")m_Authoring->Guard(OperationIntent::OpenScene,[this,path]{return OpenScene(path);});
			}
			ImGui::EndDragDropTarget();
		}

        m_GizmoEdit.Poll(*m_EditorScene,&m_Authoring->SceneHistory(),
            m_SceneHierarchyPanel.GetSelectedEntity()?uint64_t(m_SceneHierarchyPanel.GetSelectedEntity().GetUUID()):0,
            m_SceneState==SceneState::Edit,Input::IsFocused() && !ImGui::GetIO().AppFocusLost,ImGui::IsKeyPressed(ImGuiKey_Escape,false),ImGuizmo::IsUsing() || resizingPanel ? 1 : 0);
		// Gizmos
		Entity selectedEntity = m_SceneHierarchyPanel.GetSelectedEntity();
		if (!m_PreviewID && !m_GameView && selectedEntity && !OverViewportControls(ImGui::GetMousePos()) && !m_Navigation.Active() && !ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeyShift && !Input::IsKeyPressed(Key::Space) && !selectedEntity.HasComponent<UIRectComponent>() && !selectedEntity.HasComponent<UICanvasComponent>() && m_GizmoType != -1 &&
            !(m_GizmoType == ImGuizmo::SCALE && (selectedEntity.HasComponent<RectLightComponent>() ||
                selectedEntity.HasComponent<PointLightComponent>() || selectedEntity.HasComponent<SpotLightComponent>())) && m_Authoring->Availability(EditorAction::EditScene))
		{
			ImGuizmo::SetOrthographic(m_NavigationCamera.Navigation()==EditorNavigation::Planar);
			ImGuizmo::SetDrawlist();

			ImGuizmo::SetRect(m_ViewportBounds[0].x, m_ViewportBounds[0].y, m_ViewportBounds[1].x - m_ViewportBounds[0].x, m_ViewportBounds[1].y - m_ViewportBounds[0].y);

			// Editor camera
			const glm::mat4& cameraProjection = m_NavigationCamera.GetProjection();
			glm::mat4 cameraView = m_NavigationCamera.GetViewMatrix();

			// Entity transform
			glm::mat4 transform = m_ActiveScene->GetWorldTransform(selectedEntity);
            const auto beforeGizmo=transform;
            const auto beforeValues=UIEditValues::Capture(selectedEntity);
            bool representable=true;
            try {Scene::ExactTRS(transform);}catch(const std::exception& e){representable=false;m_GizmoError=e.what();}
            if(representable) {
            if(!ImGuizmo::IsUsing())m_GizmoError.clear();

			// Snapping
			bool snap = Input::IsKeyPressed(Key::LeftControl);
			float snapValue = 0.5f; // Snap to 0.5m for translation/scale
			// Snap to 45 degrees for rotation
			if (m_GizmoType == ImGuizmo::OPERATION::ROTATE)
				snapValue = 45.0f;

			float snapValues[3] = { snapValue, snapValue, snapValue };

			ImGuizmo::Manipulate(glm::value_ptr(cameraView), glm::value_ptr(cameraProjection),
				(ImGuizmo::OPERATION)m_GizmoType, m_WorldGizmo && m_GizmoType != ImGuizmo::SCALE ? ImGuizmo::WORLD : ImGuizmo::LOCAL, glm::value_ptr(transform),
				nullptr, snap ? snapValues : nullptr);

            if(ImGuizmo::IsUsing() && m_Authoring->Availability(EditorAction::EditScene)) {
                try {
                    if(m_NavigationCamera.Navigation()==EditorNavigation::Planar) {
                        auto next=Scene::ExactTRS(transform);const auto previous=Scene::ExactTRS(beforeGizmo);
                        next.Translation.z=previous.Translation.z;next.Rotation.x=previous.Rotation.x;next.Rotation.y=previous.Rotation.y;next.Scale.z=previous.Scale.z;
                        transform=next.GetTransform();
                    }
                    auto proposed=beforeValues;auto parent=m_ActiveScene->GetRelationship(selectedEntity).Parent;
                    auto local=uint64_t(parent)?glm::inverse(m_ActiveScene->GetWorldTransform(m_ActiveScene->GetEntityByUUID(parent)))*transform:transform;
                    proposed.Transform=Scene::ExactTRS(local);
                    PropertyUI::EditActivity activity;activity.Changed=true;activity.Item=1;
                    if(!m_GizmoEdit.Edit(*m_ActiveScene,&m_Authoring->SceneHistory(),selectedEntity.GetUUID(),"Transform gizmo",beforeValues,proposed,activity,1))throw std::runtime_error(m_GizmoEdit.Error());
                    m_GizmoError.clear();
                }
                catch(const std::exception& error) {
                    if(m_GizmoError!=error.what())ActionFailed(error.what());
                    m_GizmoError=error.what();
                }
            }
            }
            if(!m_GizmoError.empty())ImGui::TextWrapped("Gizmo: %s. Edit local properties instead.",m_GizmoError.c_str());
		}

        if (!m_PresentationViewport)
        {
            if (m_Inset) DrawInset();
            if (!Project::GetActive()) m_Authoring->ProjectLauncher();
        }


		ImGui::End();
		ImGui::PopStyleVar();

        if (!m_PresentationViewport) m_Studio.Draw(*this);
        if(m_Authoring){m_Authoring->ObserveSceneFocus();m_Authoring->Render();m_Authoring->Shortcuts();}
        UI_Debugger();
		ImGui::End();
	}

    bool EditorLayer::OverViewportControls(ImVec2 point) const {
        // The bars must not start a pick or grab a handle. A running drag keeps capture.
        if (m_FittedExtent.x && ImGui::IsMouseClicked(0) &&
            !(point.x >= m_ViewportBounds[0].x && point.y >= m_ViewportBounds[0].y &&
              point.x < m_ViewportBounds[1].x && point.y < m_ViewportBounds[1].y)) return true;
        return m_InsetControl || (point.x >= m_ToolbarMin.x && point.x < m_ToolbarMax.x && point.y >= m_ToolbarMin.y &&
                point.y < m_ToolbarMax.y) ||
               ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    }

    void EditorLayer::UI_Toolbar() {
        const float side = Icons::ButtonSize(), gap = std::round(side * .08f), pad = gap * 2;
        const float group = side * 5 + gap * 4 + pad * 2;
        const auto start = ImGui::GetCursorScreenPos();
        const auto available = ImGui::GetContentRegionAvail();
        const bool full = available.x >= 3 * group + pad * 6;
        const bool split = available.x < group + 4 * side + pad * 4;
        const float height = side + 4 * pad;
        const float total = split ? height * 2 : height;
        if (available.x < group || available.y < total + side)
            return;
        m_ToolbarMin = start;
        m_ToolbarMax = {start.x + available.x, start.y + total};
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(start, m_ToolbarMax, ImGui::GetColorU32(PropertyUI::Surface));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
        const auto strip = [&](float x, float y, int buttons) {
            float width = buttons * side + (buttons - 1) * gap + pad * 2;
            ImGui::SetCursorScreenPos({x + pad, y + pad * 2});
            draw->AddRectFilled({x, y + pad}, {x + width, y + height - pad}, IM_COL32(43, 52, 56, 255),
                                pad * 2);
        };
        const bool edit = bool(m_Authoring->Availability(EditorAction::EditScene));
        const auto transforms = [&] {
            constexpr Icons::Icon icons[] = {Icons::Select, Icons::Move, Icons::Rotate, Icons::Scale};
            const char* tips[] = {"Select (Q)", "Move (W)", "Rotate (E)", "Scale (R)"};
            for (int i = 0; i < 4; ++i) {
                ImGui::PushID(i);
                if (Icons::Button("##tool", icons[i], tips[i], m_GizmoType == i - 1, edit))
                    m_GizmoType = i - 1;
                ImGui::PopID();
                ImGui::SameLine();
            }
            const bool axes = edit && (m_GizmoType == ImGuizmo::TRANSLATE || m_GizmoType == ImGuizmo::ROTATE);
            if (Icons::Button("##space", axes && m_WorldGizmo ? Icons::Globe : Icons::Axes,
                              axes ? (m_WorldGizmo ? "World axes" : "Local axes")
                                   : "Choose Move or Rotate to change axes",
                              false, axes))
                m_WorldGizmo = !m_WorldGizmo;
        };
        const float y = start.y + (split ? height : 0);
        strip(start.x + pad, y, full ? 5 : 1);
        if (full)
            transforms();
        else if (Icons::Button("##transforms", Icons::Icon(std::clamp(m_GizmoType + 1, 0, 3)),
                               "Transform tools", false, edit))
            ImGui::OpenPopup("Transform tools");
        strip(start.x + std::floor((available.x - group) * .5f), start.y, 5);
        m_Authoring->Toolbar();
        const int count = full && m_SceneState != SceneState::Play ? 4 : 1;
        strip(start.x + available.x - 3 * pad - count * side - (count - 1) * gap, y, count);
        const char* tips[] = {"Camera and navigation", "Rendering, shadows and reflections", "View modes", "Visibility"};
        const Icons::Icon buttons[] = {Icons::Camera, Icons::Quality, Icons::Layers, Icons::Eye};
        for (int i = 0; i < count; ++i) {
            if (i)
                ImGui::SameLine();
            const char* ids[] = {"##camera", "##quality", "##views", "##visibility"};
            if (Icons::Button(ids[i], full ? buttons[i] : Icons::Settings,
                              full ? tips[i] : "Viewport settings")) {
                if (full)
                    m_ViewportPage = i;
                ImGui::OpenPopup("Viewport options");
            }
        }
        ImGui::PopStyleVar();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {pad * 3, pad * 3});
        if (ImGui::BeginPopup("Transform tools")) {
            transforms();
            ImGui::EndPopup();
        }
        const float width = std::min(ImGui::GetFontSize() * 24, ImGui::GetMainViewport()->WorkSize.x);
        ImGui::SetNextWindowSizeConstraints({width, 0}, {width, ImGui::GetMainViewport()->WorkSize.y * .82f});
        ImGui::SetNextWindowPos({m_ToolbarMax.x - pad, m_ToolbarMax.y + pad}, ImGuiCond_Appearing, {1, 0});
        if (ImGui::BeginPopup("Viewport options")) {
            ViewportMenu();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
        ImGui::SetCursorScreenPos(start);
        ImGui::Dummy({available.x, total});
        ImGui::SetCursorScreenPos({start.x, start.y + total});
    }

    void EditorLayer::ReleasePathView()
    {
        if (!m_PathActive) return;
        m_RenderView.Paths.reset();
        m_RuntimeSession.SetPathView({});
        m_RuntimeSession.ResetCameraHistory();
        m_PathView->Suspend();
        m_PathActive=false;
        RenderCommand::Backend().ReleaseAcceleration();
        m_RenderView.Suspend();
    }

    void EditorLayer::DrawPathView(glm::uvec2 pixels)
    {
        if (!m_PathActive) {
            m_RenderView.Suspend();
            m_Framebuffer->ResetEditorReadback();
            m_PathActive=true;
        }
        m_HoveredEntity={};
        m_PathError.clear();
        auto& api=RenderCommand::Backend();
        try {
            if (m_NavigationCamera.Navigation()!=EditorNavigation::Orbit)
                throw std::invalid_argument("Select the perspective orbit camera for path tracing.");
            PathSettings settings;
            settings.Sampler=ProductionLightSampler;
            settings.View=m_NavigationCamera.GetViewMatrix();
            settings.Projection=m_NavigationCamera.GetProjection();
            settings.Depth=unsigned(m_PathDepth);
            const float scale=float(m_PathResolution)/std::max(pixels.x,pixels.y);
            settings.Extent=glm::max(glm::uvec2(1),glm::uvec2(glm::round(glm::vec2(pixels)*scale)));
            auto& options=m_PathView->Options;
            if (options.Denoised) {
                options.Depth=m_PathDepth;
                settings.Reconstruct(options,pixels);
            }
            if (!options.Denoised && !api.PreparePathTracing()) m_PathStatus="Preparing path tracer";
            else {
                std::string errors;
                auto root=m_ActiveScene->SealRenderScene(&errors);
                if (!errors.empty()) throw std::invalid_argument(errors);
                if (root->Instances.empty()) throw std::invalid_argument("Add a mesh to begin path tracing.");
                m_PathView->Advance(root,settings,m_PathPaused,options.Denoised ? 0u : unsigned(m_PathTarget));
                auto image=m_PathView->Completed;
                const auto shown=m_PathView->Selected;
                m_PathStatus=shown && !image ? "Changing view / Reference preview" : std::to_string(m_PathView->Displayed())+" spp displayed";
                if (options.Denoised) m_PathStatus=image ?
                    "MetalFX / "+std::to_string(m_PathView->Displayed())+" displayed" : "Preparing MetalFX";
                if (m_PathPaused) m_PathStatus+=" / Paused";
                else if (!options.Denoised && m_PathTarget && m_PathView->Displayed()>=unsigned(m_PathTarget)) m_PathStatus+=" / Complete";
                else if (!m_PathView->Pending) m_PathStatus+=image ? " / Presenting" : " / Preparing";
                if (shown && std::getenv("HAZEL_PATH_TRACE"))
                    std::printf("PATH editor submitted=%u completed=%u displayed=%u\n",m_PathView->Submitted(),
                                image ? image->Samples : 0u,m_PathView->Displayed());
            }
        } catch (const std::exception& error) {
            if (dynamic_cast<const std::invalid_argument*>(&error)) m_PathView->Reset();
            m_PathError=error.what();
            m_PathStatus="Path tracing unavailable";
            m_PathView->ClearSelection();
        }
        const float stops=m_ActiveScene->Presentation().Exposure.CompensationStops+m_NavigationCamera.ExposurePreviewStops;
        m_PathView->Composite(m_Framebuffer,stops);
        m_Framebuffer->Unbind();
        m_Framebuffer->EncodeOutput(m_ViewportOutput,false);
    }

    void EditorLayer::ResetRayEvidence() {
        m_RenderView.ResetViewportRays();
        m_RayFrames.clear();
        m_DisplayedRays.reset();
        m_RaySample.reset();
        m_NextRaySample=0;
    }

    void EditorLayer::BeginViewportRays(glm::uvec2 extent) {
        if (!m_RayRequest.Any() || !CanFitRayPreview() || !m_InsetVisible ||
            !RenderCommand::GetCapabilities().EditorRayQueries) {
            if (m_RenderView.Rays) ResetRayEvidence();
            return;
        }
        auto& ticket=m_RenderView.Rays;
        if (ticket && (ticket->Width!=extent.x || ticket->Height!=extent.y ||
            ticket->Scene!=m_ActiveScene->RenderEpoch())) ResetRayEvidence();

        // The last confirmed image may be several frames behind the pending
        // camera. Never re-label its evidence as the new submission.
        for (const auto& image:m_RayFrames) if (image->Visible() &&
            (!m_DisplayedRays || image->Completed>m_DisplayedRays->Completed)) {
            m_DisplayedRays=image;
            if (image->Counted) m_RaySample=image;
            else if (m_RaySample && (image->Sun.Active!=m_RaySample->Sun.Active ||
                image->Mirror.Active!=m_RaySample->Mirror.Active || image->Edit!=m_RaySample->Edit ||
                image->Camera!=m_RaySample->Camera)) m_RaySample.reset();
        }
        while (m_RayFrames.size()>=12) m_RayFrames.pop_front();
        const auto now=ImGui::GetTime();
        const auto retry=ticket && ticket->BudgetRefused ? now+.5 :
            ticket && ticket->RetryAt>now ? ticket->RetryAt : 0.;
        static std::atomic<uint64_t> nextView{0};
        const auto preceding=ticket;
        ticket=CreateRef<ViewportRayFrame>();
        ticket->SolarView=preceding ? preceding->SolarView : ++nextView;
        ticket->SolarTicket=preceding ? preceding->SolarTicket+1 : 1;
        ticket->RetryAt=retry;
        ticket->Request=m_RayRequest;
        ticket->Edit=m_LightingRevision;
        ticket->Width=extent.x;
        ticket->Height=extent.y;
        ticket->Sample=!retry && now>=m_NextRaySample;
        if (ticket->Sample) m_NextRaySample=now+.75;
    }

    void EditorLayer::RayMenu() {
        ImGui::SeparatorText("Shadows and reflections");
        const bool capable=RenderCommand::GetCapabilities().EditorRayQueries;
        const bool ready=capable && CanFitRayPreview() && !RenderCommand::Backend().ViewportSuspended();
        const auto& frame=m_DisplayedRays;
        if (!capable) ImGui::TextWrapped("Unavailable · Requires Metal 4 ray queries.");
        else if (!ready) ImGui::TextWrapped("Paused · Return to the Edit perspective viewport.");
        else {
            const auto& spec=m_Framebuffer->GetSpecification();
            ImGui::TextDisabled("Edit only   /   %u × %u   /   This session",spec.Width,spec.Height);
        }
        ImGui::BeginDisabled(!ready);
        auto status=[&](bool sun) {
            if (!ready) return;
            if (!frame) ImGui::TextDisabled("Preparing · Waiting for display");
            else {
                const auto& result=sun ? frame->Sun : frame->Mirror;
                const char* fallback=sun ? (frame->Cascades ? "Shadow maps" : "No sun shadows") : frame->Conventional;
                if (!result.Active) ImGui::TextWrapped("%s · %s",result.Reason.c_str(),fallback);
                else if (m_RaySample && !(sun ? m_RaySample->Sun : m_RaySample->Mirror).Eligible)
                    ImGui::TextWrapped("Last sample · No eligible pixels");
                else ImGui::TextColored(PropertyUI::Emerald,"%s",sun ?
                    (frame->Request.Soft ? "Active · Soft shadows" : "Active · Hard shadows") : "Active · One bounce");
            }
        };
        ImGui::TextUnformatted("Directional shadows");
        int method=m_RayRequest.Soft ? 2 : m_RayRequest.Shadows ? 1 : 0;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::Combo("##shadow-method",&method,"Shadow Maps (PCF)\0Ray Traced (Hard)\0Ray Traced (Soft)\0")) {
            m_RayRequest.Shadows=method!=0;
            m_RayRequest.Soft=method==2;
            ResetRayEvidence();
        }
        if (method==0) ImGui::TextWrapped("Filtered edges · Fastest. Enable shadows in scene settings.");
        else {
            ImGui::TextWrapped("%s",method==1 ? "Sharp edges · Faster than soft rays." :
                "Softer with distance · Highest GPU and memory cost. Grain can appear in motion.");
            if (method==2) {
                ImGui::TextUnformatted("Sun angular diameter");
                auto& angle=m_RayRequest.DiameterDegrees;
                ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Reset").x-2*ImGui::GetStyle().FramePadding.x-ImGui::GetStyle().ItemSpacing.x);
                if (ImGui::SliderFloat("##sun-angle",&angle,.05f,2.f,"%.4f°",ImGuiSliderFlags_AlwaysClamp))
                    ResetRayEvidence();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("A larger sun makes wider soft edges. Shadows only.");
                ImGui::SameLine();
                if (ImGui::Button("Reset##sun-angle")) {
                    angle=ViewportRayRequest::DefaultDiameter;
                    ResetRayEvidence();
                }
            }
            ImGui::TextDisabled("Requires a sun and enabled shadow maps");
            status(true);
        }
        ImGui::Spacing();
        if (ImGui::Checkbox("Mirror reflections",&m_RayRequest.Mirrors)) ResetRayEvidence();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Adds one ray bounce on simple opaque surfaces. Costs extra GPU time.");
        if (m_RayRequest.Mirrors) {
            ImGui::TextWrapped("Try a simple opaque material with roughness of 0.11 or less.");
            status(false);
        }
        ImGui::Spacing();
        ImGui::TextDisabled("Rays need native 1× · No TAA or upscaling");
        if (ImGui::Checkbox("Use compatible preview",&m_RayPreview)) ResetRayEvidence();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Overrides viewport sampling only. Scene settings stay intact.");
        if (m_RayPreview) {
            const glm::uvec2 sizes[]={{0,0},{1280,720},{1920,1080},{2560,1440},{3840,2160}};
            int choice=0;
            for (int i=0;i<IM_ARRAYSIZE(sizes);++i) if (sizes[i]==m_RayExtent) choice=i;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::Combo("##native-size",&choice,"Docked · Native pixels\0Fit 1280 × 720\0Fit 1920 × 1080\0Fit 2560 × 1440\0Fit 3840 × 2160 · High memory\0")) {
                m_RayExtent=sizes[choice];
                ResetRayEvidence();
            }
        }
        ImGui::EndDisabled();
        if (ImGui::SmallButton("Open Shadows") && m_SceneHierarchyPanel.OpenSceneSettings) {
            m_SceneHierarchyPanel.OpenSceneSettings(4);
            ImGui::CloseCurrentPopup();
        }
        if (m_RayRequest.Any() || m_RayPreview) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Restore viewport")) {
                m_RayRequest={}; m_RayPreview=false; m_RayExtent={};
                ResetRayEvidence();
            }
        }
        if (frame && ImGui::TreeNode("Ray diagnostics")) {
            ImGui::Text("Displayed frame %llu",(unsigned long long)frame->Completed);
            if (m_RaySample) {
                ImGui::Text("Sample %llu · %u × %u",(unsigned long long)m_RaySample->Completed,
                    m_RaySample->Width,m_RaySample->Height);
                const auto& sun=m_RaySample->Sun;
                if (sun.Active) ImGui::TextWrapped("Sun · %u eligible, %u queries, %u blocked",sun.Eligible,sun.Queries,sun.Hits);
                const auto& mirror=m_RaySample->Mirror;
                if (mirror.Active) ImGui::TextWrapped("Mirror · %u eligible, %u queries, %u hits, %u offscreen, %u misses, %u black hits, %u panel hits",
                    mirror.Eligible,mirror.Queries,mirror.Hits,m_RaySample->Offscreen,m_RaySample->Misses,m_RaySample->Black,m_RaySample->Panels);
            } else ImGui::TextDisabled("Coverage unknown");
            ImGui::TreePop();
        }
    }

    void EditorLayer::ViewportStatus(ImVec2 at, float width) {
        auto* draw = ImGui::GetWindowDrawList();
        const float unit = ImGui::GetFontSize();
        const auto color = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        draw->AddRectFilled(at, {at.x + width, at.y + ImGui::GetFrameHeight()},
                            ImGui::GetColorU32(PropertyUI::Surface));
        at.y += ImGui::GetStyle().FramePadding.y;
        draw->AddText({at.x + unit * .6f, at.y}, color,
                      Renderer::GetAPI() == RendererAPI::API::Metal ? "Metal 4" : "Unavailable");
        const char* active = RenderCommand::Backend().ViewportSuspended() ? "Paused for still render" :
                             m_PathActive ? m_PathStatus.c_str() : m_Authoring->EffectiveReconstruction();
        if (m_RayRequest.Any()) {
            const char* status=!CanFitRayPreview() || RenderCommand::Backend().ViewportSuspended() ?
                "Rays paused" : !m_DisplayedRays ? "Preparing rays" :
                m_DisplayedRays->Sun.Active && m_DisplayedRays->Mirror.Active ? "Shadows + mirrors" :
                m_DisplayedRays->Sun.Active ? (m_DisplayedRays->Request.Soft ? "Soft rays" : "Hard rays") :
                m_DisplayedRays->Mirror.Active ? "Ray mirrors" :
                m_DisplayedRays->Sun.Reason=="Preparing" || m_DisplayedRays->Mirror.Reason=="Preparing" ?
                    "Preparing rays" : "Ray fallback";
            if (width>unit*6.5f+ImGui::CalcTextSize(active).x+ImGui::CalcTextSize(status).x)
                draw->AddText({at.x+unit*5,at.y},color,status);
        }
        draw->AddText({at.x + width - unit * .6f - ImGui::CalcTextSize(active).x, at.y}, color, active);
    }

    void EditorLayer::ViewportMenu() {
        constexpr const char* pages[] = {"Camera", "Rendering", "View", "Visibility"};
        const bool play = m_SceneState == SceneState::Play;
        if (play)
            m_ViewportPage = 0;
        if (!play) {
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * .5f);
            for (int i = 0; i < 4; ++i) {
                if (i)
                    ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Button,
                                      i == m_ViewportPage ? PropertyUI::Selected : ImVec4(0, 0, 0, 0));
                if (ImGui::Button(pages[i]))
                    m_ViewportPage = i;
                ImGui::PopStyleColor();
            }
            ImGui::PopStyleVar();
            ImGui::Spacing();
        }
        if (m_ViewportPage == 0) {
            if (play) {
                bool inspect = m_RuntimeSession.IsCameraInspectionEnabled();
                if (ImGui::Checkbox("Inspect camera", &inspect))
                    try {
                        m_RuntimeSession.SetCameraInspection(inspect);
                    } catch (const std::exception& e) {
                        ActionFailed(e.what());
                    }
                if (inspect && ImGui::Button("Restore authored view"))
                    m_RuntimeSession.ResetCameraInspection();
            } else {
                if (m_SceneState==SceneState::Edit) {
                    if (!m_PathEnabled) CameraMenu();
                    else ImGui::TextWrapped("Turn off path tracing to preview or pilot a scene camera.");
                }
                if (!m_PreviewID) {
                    int mode = int(m_NavigationCamera.Navigation());
                    ImGui::TextDisabled("Projection");
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * .5f);
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##projection", &mode, "Orthographic\0Perspective\0")) {
                        m_Navigation.Cancel();
                        m_NavigationCamera.SetNavigation(EditorNavigation(mode));
                    }
                    ImGui::PopStyleVar();
                    auto slider = [&](const char* label, float& value, float lo, float hi, const char* format) {
                        ImGui::PushID(label);
                        ImGui::TextUnformatted(label);
                        char text[40];
                        std::snprintf(text, sizeof(text), format, double(value));
                        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(text).x);
                        ImGui::TextUnformatted(text);
                        ImGui::SetNextItemWidth(-1);
                        const float grip = ImGui::GetFrameHeight() - 4;
                        ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, grip);
                        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, grip * .5f);
                        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, grip * .5f);
                        bool changed =
                            ImGui::SliderFloat("##value", &value, lo, hi, "", ImGuiSliderFlags_AlwaysClamp);
                        ImGui::PopStyleVar(3);
                        ImGui::PopID();
                        return changed;
                    };
                    if (mode) {
                        auto fov = m_NavigationCamera.FieldOfView();
                        if (slider("Field of view", fov, 10, 120, "%.0f\xc2\xb0"))
                            m_NavigationCamera.SetFieldOfView(fov);
                        slider("Camera speed", m_CameraSpeed, .1f, 30, "%.1f");
                    } else {
                        auto size = m_NavigationCamera.PlanarSize();
                        if (slider("View height", size, .1f, 100, "%.1f"))
                            m_NavigationCamera.RestorePlanar(m_NavigationCamera.PlanarFocus(), size);
                    }
                    if (m_ActiveScene->Presentation().SceneReferred) {
                        ImGui::Separator();
                        slider("Exposure preview", m_NavigationCamera.ExposurePreviewStops, -8, 8, "%.1f EV");
                        if (ImGui::Button("Reset exposure"))
                            m_NavigationCamera.ExposurePreviewStops = 0;
                    }
                }
            }
            ImGui::Separator();
            if (m_FittedExtent.x)
                ImGui::TextWrapped("%u × %u preview · Rendering → Restore viewport returns to the output gate.",
                                   m_FittedExtent.x, m_FittedExtent.y);
            else PropertyUI::Combo("aspect", "Output gate", m_UIPreview,
                              "Window\0Small 1024 x 600\0Widescreen 16:9\0Classic 4:3\0Square 1:1\0Portrait 9:16\0Scope 2.39:1\0");
        } else if (m_ViewportPage == 1) {
            {
                if (m_SceneHierarchyPanel.OpenSceneSettings && ImGui::MenuItem("Environment..."))
                    m_SceneHierarchyPanel.OpenSceneSettings(1);
                if (ImGui::MenuItem("Render Studio...",nullptr,m_Studio.Visible)) {
                    m_Studio.Open();
                    ImGui::CloseCurrentPopup();
                }
                ImGui::Separator();
                auto& options=m_PathView->Options;
                int mode=m_PathEnabled ? options.Denoised ? 2 : 1 : 0;
                if (ImGui::Combo("Viewport",&mode,"Raster\0Path traced · Reference\0Path traced · MetalFX\0")) {
                    m_PathEnabled=mode!=0;
                    options.Denoised=mode==2;
                    m_PathPaused=false;
                    m_PathView->Reset();
                }
                if (m_PathEnabled) {
                    if (m_RayRequest.Any()) ImGui::TextDisabled("Shadows and mirrors paused · Return to Raster");
                    if (options.Denoised) {
                        ImGui::Combo("Render scale",&options.Scale,"50%\00067%\00075%\000100% (native)\0");
                        ImGui::Combo("Samples / frame",&options.Samples,"1\0002\0004\0");
                    } else {
                        ImGui::SliderInt("Long edge",&m_PathResolution,64,768,"%d px",ImGuiSliderFlags_AlwaysClamp);
                        ImGui::SliderInt("Sample target",&m_PathTarget,0,4096,m_PathTarget ? "%d" : "Continuous",ImGuiSliderFlags_AlwaysClamp);
                    }
                    ImGui::SliderInt("Scattering depth",&m_PathDepth,0,16,"%d",ImGuiSliderFlags_AlwaysClamp);
                    if (ImGui::Button(m_PathPaused ? "Resume" : "Pause")) m_PathPaused=!m_PathPaused;
                    ImGui::SameLine();
                    if (ImGui::Button("Reset")) m_PathView->Reset();
                    ImGui::TextWrapped("%s",m_PathStatus.c_str());
                    ImGui::Text("Submitted %u / Completed %u",m_PathView->Submitted(),
                                m_PathView->Completed ? m_PathView->Completed->Samples : 0u);
                    if (m_PathView->Completed) {
                        auto size=m_PathView->Completed->Settings.Extent;
                        ImGui::TextDisabled("%u × %u",size.x,size.y);
                    }
                    if (!m_PathError.empty()) ImGui::TextWrapped("%s",m_PathError.c_str());
                    ImGui::TextDisabled("Pinhole  /  Manual exposure");
                    return;
                }
            }
            RayMenu();
            m_Authoring->ViewportRendering();
        } else if (m_ViewportPage == 3) {
            PropertyUI::Checkbox("icons", "Object icons", m_ObjectIcons);
            PropertyUI::Checkbox("lines", "Selection details", m_SelectionDetails);
            if (m_SelectionDetails)
                PropertyUI::Combo("camera-guide", "Camera guide", m_CameraGuide,
                                  "Framing\0Clip planes\0",
                                  {"Framing draws a short guide, usually 4 m ahead. Choose Clip planes to see the full range."});
            PropertyUI::Checkbox("grid", "Grid", m_ShowGrid);
            if (ImGui::MenuItem("Game view", "G"))
                m_GameView = true;
        } else {
            int inspect = int(m_RenderView.Debug);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::Combo("##surface", &inspect,
                             "Lit\0Base color\0World normal\0World tangent\0Metal / roughness / "
                             "AO\0Radiance\0Direct lighting\0Diffuse IBL\0Specular IBL\0"))
                m_RenderView.Debug = SurfaceView(inspect);
            if (ImGui::BeginMenu("Rendering diagnostics")) {
                if (ImGui::Button("TAA..."))
                    ImGui::OpenPopup("Temporal inspection");
                if (ImGui::BeginPopup("Temporal inspection")) {
                    ImGui::TextUnformatted(m_Framebuffer->ReconstructionStatus().c_str());
                    const bool provider = m_RenderView.Temporal.MetalFX;
                    ImGui::BeginDisabled(provider);
                    int temporal = int(m_RenderView.TemporalDebug);
                    if (ImGui::Combo(
                            "View", &temporal,
                            "Resolved\0Motion (pixels / 32)\0Jitter\0History accepted / rejected\0History "
                            "contribution\0Resolved HDR (SDR clamp)\0Jittered input (no resolve)\0"))
                        m_RenderView.TemporalDebug = unsigned(temporal);
                    const auto& timing = *m_RenderView.TemporalMetrics;
                    if (timing.Valid)
                        ImGui::Text("Shading %.3f / motion %.3f ms", timing.ShadingMilliseconds,
                                    timing.MotionMilliseconds);
                    if (timing.Valid)
                        ImGui::Text("Resolve %.3f ms; history %.2f MiB", timing.ResolveMilliseconds,
                                    double(timing.HistoryBytes) / (1024 * 1024));
                    ImGui::Text("History allocations %llu / reuses %llu",
                                (unsigned long long)timing.Allocations, (unsigned long long)timing.Reuses);
                    ImGui::EndDisabled();
                    ImGui::TextUnformatted(provider ? "MetalFX owns temporal accumulation."
                                                    : "Native HDR TAA follows Scene Settings.");
                    ImGui::EndPopup();
                }

                if (ImGui::Button("Lights..."))
                    ImGui::OpenPopup("Local lighting inspection");
                if (ImGui::BeginPopup("Local lighting inspection")) {
                    int lights = int(m_RenderView.LocalLightingView);
                    if (ImGui::Combo("View", &lights, "Shaded\0Local radiance\0Tile occupancy\0Tiles above 64 lights\0"))
                        m_RenderView.LocalLightingView = unsigned(lights);
                    const auto& metrics = *m_RenderView.LocalMetrics;
                    ImGui::Text("%u lights; collect %.3f / light prep %.3f CPU ms", metrics.Count,
                                metrics.CollectionMilliseconds, metrics.UploadMilliseconds);
                    if (metrics.RequestedPointShadows) {
                        ImGui::Text("Point shadows %u / %u requested, %.2f MiB", metrics.PointShadows,
                                    metrics.RequestedPointShadows,
                                    double(metrics.PointShadowBytes) / (1024 * 1024));
                        if (metrics.Valid)
                            ImGui::Text("Point map generation %.3f GPU ms", metrics.PointShadowMilliseconds);
                    }
                    if (metrics.RequestedSpotShadows) {
                        ImGui::Text("Spot + rectangle maps %u / %u requested, %.2f MiB", metrics.SpotShadows,
                                    metrics.RequestedSpotShadows,
                                    double(metrics.SpotShadowBytes) / (1024 * 1024));
                        if (metrics.Valid)
                            ImGui::Text("Spot + rectangle map generation %.3f GPU ms", metrics.SpotShadowMilliseconds);
                    }
                    if (metrics.Valid) {
                        ImGui::Text("Cull %.3f / forward %.3f GPU ms", metrics.CullMilliseconds,
                                    metrics.ForwardMilliseconds);
                        ImGui::Text("%u tiles / %llu candidates / %llu above 64", metrics.Tiles,
                                    (unsigned long long)metrics.Candidates,
                                    (unsigned long long)metrics.DenseTiles);
                        ImGui::Text("Lights %.1f KiB / lists %.2f MiB", double(metrics.LightBytes) / 1024,
                                    double(metrics.TileBytes) / (1024 * 1024));
                    }
                    ImGui::TextUnformatted("320 enabled lights maximum; 64 entries per tile. Overflow "
                                           "evaluates the complete light loop.");
                    ImGui::EndPopup();
                }

                if (ImGui::Button("Shadows..."))
                    ImGui::OpenPopup("Directional shadow inspection");
                if (ImGui::BeginPopup("Directional shadow inspection")) {
                    int inspection = int(m_RenderView.ShadowView);
                    if (ImGui::Combo("View", &inspection,
                                     "Shaded\0Visibility\0Cascade / overlap\0Cascade 0\0Cascade 1\0Cascade "
                                     "2\0Cascade 3\0Current / next / blend\0World texel width\0Normal offset "
                                     "(world)\0Unbiased current / next / blend\0"))
                        m_RenderView.ShadowView = unsigned(inspection);
                    ImGui::TextUnformatted(
                        "Transient inspection; TAA history is inactive while inspecting shadows.");
                    ImGui::EndPopup();
                }

                if (ImGui::Button("AO..."))
                    ImGui::OpenPopup("Ambient occlusion inspection");
                if (ImGui::BeginPopup("Ambient occlusion inspection")) {
                    int aoInspect = int(m_RenderView.AmbientOcclusionView);
                    if (ImGui::Combo("View", &aoInspect,
                                     "Shaded\0Visibility\0Raw visibility\0Edges\0View depth\0"))
                        m_RenderView.AmbientOcclusionView = unsigned(aoInspect);
                    if (m_RenderView.AmbientTiming->Valid) {
                        const auto& timing = *m_RenderView.AmbientTiming;
                        ImGui::Text("GPU ms: depth %.3f / prefilter %.3f", timing.Milliseconds[0],
                                    timing.Milliseconds[1]);
                        ImGui::Text("Main %.3f / denoise %.3f", timing.Milliseconds[2],
                                    timing.Milliseconds[3]);
                        ImGui::Text("Forward/world %.3f ms; AO textures %.2f MiB", timing.Milliseconds[4],
                                    double(timing.WorkingBytes) / (1024 * 1024));
                    } else
                        ImGui::TextUnformatted("No completed AO timing sample.");
                    ImGui::TextUnformatted("Enable Ambient occlusion in Scene Settings. Requires Metal 4.");
                    ImGui::EndPopup();
                }
                ImGui::EndMenu();
            }
        }
    }

    void EditorLayer::CancelLightGrip()
    {
        if (!m_LightGrip) return;
        if (ImGui::GetCurrentContext() && ImGui::GetActiveID() == m_LightGrip)
            ImGui::ClearActiveID();
        m_LightGrip = 0;
        if (m_EditorScene && m_Authoring)
            m_GizmoEdit.Finish(*m_EditorScene, &m_Authoring->SceneHistory(), true);
    }

    bool EditorLayer::DrawLightGizmos()
    {
        auto entity = m_SceneHierarchyPanel.GetSelectedEntity();
        if (!entity || !entity.BelongsTo(m_EditorScene.get())) return false;
        if (entity.HasComponent<RectLightComponent>()) return DrawRectLight();
        const bool point = entity.HasComponent<PointLightComponent>();
        const bool spot = entity.HasComponent<SpotLightComponent>();
        const bool sun = entity.HasComponent<DirectionalLightComponent>();
        const bool resize = m_GizmoType == ImGuizmo::SCALE && m_Authoring->Availability(EditorAction::EditScene);
        if (!(resize && (point || spot)) && !(sun && m_SelectionDetails)) return false;

        glm::vec3 position, axis;
        try {
            const auto world = m_EditorScene->GetWorldTransform(entity);
            position = LightPosition(world);
            if (spot) axis = DirectionalTravel(world);
        } catch (const std::exception&) { return false; }
        const auto vp = m_NavigationCamera.GetViewProjection();
        const auto center = vp * glm::vec4(position, 1);
        const float unit = ImGui::GetFontSize();
        if (!(center.w > 0) || glm::any(glm::lessThan(m_ViewportSize, glm::vec2(6 * unit)))) return false;
        auto project = [&](glm::vec3 offset) {
            const auto clip = vp * glm::vec4(position + offset, 1);
            if (!(clip.w > 0)) return glm::vec2(std::numeric_limits<float>::infinity());
            return m_ViewportBounds[0] + (.5f + glm::vec2(.5f, -.5f) * glm::vec2(clip) / clip.w) * m_ViewportSize;
        };
        const auto origin = project(glm::vec3(0));
        auto im = [](glm::vec2 p) { return ImVec2(p.x, p.y); };
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(im(m_ViewportBounds[0]), im(m_ViewportBounds[1]), true);
        const auto emerald = ImGui::GetColorU32(PropertyUI::Emerald);
        const auto* maps = m_SceneHierarchyPanel.ViewShadowMaps ? m_SceneHierarchyPanel.ViewShadowMaps() : nullptr;
        if (sun && maps && maps->Sun == uint64_t(entity.GetUUID()) &&
            glm::any(glm::greaterThan(maps->Incident, glm::vec3(0)))) {
            // Project the differential at the emitter, then draw at a legible screen length.
            const glm::vec4 ray = vp * glm::vec4(maps->Travel, 0);
            auto d = glm::vec2(ray * center.w - center * ray.w) * m_ViewportSize * glm::vec2(1, -1);
            if (glm::length(d) > .0001f) {
                d = glm::normalize(d) * unit;
                const auto tip = origin + 5.f * d;
                const auto wing = glm::vec2(-d.y, d.x) * .36f;
                draw->AddLine(im(origin + 1.3f * d), im(tip - .5f * d), emerald, 2.5f);
                draw->AddTriangleFilled(im(tip), im(tip - .9f * d + wing), im(tip - .9f * d - wing), emerald);
            }
        }
        bool dragging = false;
        if (resize && (point || spot)) {
            auto* window = ImGui::GetCurrentWindow();
            const auto& io = ImGui::GetIO();
            const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);
            const bool cancel = !Input::IsFocused() || io.AppFocusLost || io.WantTextInput ||
                ImGui::IsKeyPressed(ImGuiKey_Escape, false) || m_Navigation.Active() ||
                ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
            ImGui::PushID(m_EditorScene.get());
            ImGui::PushID(int(entt::entity(entity)));
            glm::vec2 occupied[3];
            unsigned count = 0;
            auto grip = [&](const char* label, glm::vec2 edge, const char* tip, ImU32 tint, auto adjust) {
                const auto id = window->GetID(label);
                ImGui::KeepAliveID(id);
                if (!std::isfinite(glm::length(edge))) return;
                auto p = glm::clamp(edge, m_ViewportBounds[0] + unit, m_ViewportBounds[1] - unit);
                for (unsigned i = 0; i < count; ++i)
                    if (glm::distance(p, occupied[i]) < unit * 1.6f)
                        p.y += (p.y > m_ViewportBounds[1].y - 3.f * unit ? -1 : 1) * 1.7f * unit;
                occupied[count++] = p;
                if (p != edge) draw->AddLine(im(p), im(edge), tint, 1.5f);
                const bool over = m_ViewportHovered && !cancel && !io.KeyAlt && !io.KeyShift &&
                    !Input::IsKeyPressed(Key::Space) && glm::distance(mouse, p) < unit * .76f;
                if (over && ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemActive()) {
                    m_SceneHierarchyPanel.FinishUIEdit(false);
                    m_LightGrip = id;
                    ImGui::SetActiveID(id, window);
                    ImGui::FocusWindow(window);
                }
                if (m_LightGrip == id && cancel) CancelLightGrip();
                const bool active = m_LightGrip == id && ImGui::GetActiveID() == id;
                if (active && !io.MouseDown[0]) { ImGui::ClearActiveID(); m_LightGrip = 0; }
                draw->AddCircleFilled(im(p), .45f * unit, IM_COL32(16, 31, 28, 255));
                draw->AddCircleFilled(im(p), .33f * unit, active || over ? IM_COL32_WHITE : tint);
                if (!(over || active)) return;
                ImGui::SetTooltip("%s  %s", label, tip);
                m_ViewportHovered = false;
                if (!active) return;
                dragging = io.MouseDown[0];
                if (ImGui::IsMouseClicked(0)) return;
                auto before = UIEditValues::Capture(entity), next = before;
                adjust(next, glm::vec2(io.MouseDelta.x, io.MouseDelta.y));
                PropertyUI::EditActivity activity;
                activity.Changed = true;
                activity.Item = id;
                if (!m_GizmoEdit.Edit(*m_EditorScene, &m_Authoring->SceneHistory(), entity.GetUUID(),
                                      label, before, next, activity, id))
                    ActionFailed(m_GizmoEdit.Error());
            };
            if (point) {
                const float range = entity.GetComponent<PointLightComponent>().Range;
                const auto right = m_NavigationCamera.GetRightDirection();
                const auto edge = project(range * right);
                char text[64];
                std::snprintf(text, sizeof(text), "%.3f world units", range);
                grip("Range", edge, text, emerald, [&](auto& next, glm::vec2 delta) {
                    const float pixels = edge.x - origin.x;
                    if (pixels > 0) LightEditing::Range(*next.Point, range * (1.f + delta.x / pixels));
                });
            }
            if (spot) {
                const auto& light = entity.GetComponent<SpotLightComponent>();
                const auto lateral = glm::cross(axis, m_NavigationCamera.GetForwardDirection());
                const auto radial = glm::length(lateral) > .001f ? glm::normalize(lateral) : m_NavigationCamera.GetRightDirection();
                for (bool outer : {true, false}) {
                    float angle = outer ? light.OuterCone : light.InnerCone;
                    auto arc = [&](float a) {
                        return project(light.Range * (axis * std::cos(a) + radial * (outer ? std::sin(a) : -std::sin(a))));
                    };
                    char text[96];
                    std::snprintf(text, sizeof(text), "%.2f°    %s %.2f°", glm::degrees(angle),
                                  outer ? "Inner" : "Outer", glm::degrees(outer ? light.InnerCone : light.OuterCone));
                    grip(outer ? "Outer" : "Inner", arc(angle), text, outer ? emerald : IM_COL32(255, 201, 102, 255),
                         [&](auto& next, glm::vec2 delta) {
                             LightEditing::Cone(*next.Spot, outer, LightEditing::DragAngle(angle, delta, arc));
                         });
                }
            }
            ImGui::PopID();
            ImGui::PopID();
        }
        draw->PopClipRect();
        return dragging;
    }

    // Scale edits the two authored dimensions, preserving parent transforms and the emitting side.
    bool EditorLayer::DrawRectLight()
    {
        auto entity = m_SceneHierarchyPanel.GetSelectedEntity();
        if (!entity || !entity.BelongsTo(m_EditorScene.get()) || !entity.HasComponent<RectLightComponent>())
            return false;
        const bool resize = m_GizmoType == ImGuizmo::SCALE && m_Authoring->Availability(EditorAction::EditScene);
        if (!resize && !m_SelectionDetails) return false;
        auto shape = entity.GetComponent<RectLightComponent>();
        shape.Intensity = 0;
        RectEmitter emitter;
        try { emitter = ResolveRectLight(shape, m_EditorScene->GetWorldTransform(entity)); }
        catch (const std::exception &) { return false; } // Invalid drafts remain repairable in the Inspector.
        const auto vp = m_NavigationCamera.GetViewProjection();
        const auto center = vp * glm::vec4(emitter.Position, 1);
        if (!(center.w > 0)) return false;
        const auto pixel = [&](glm::vec4 clip) {
            return m_ViewportBounds[0] + (.5f + glm::vec2(.5f, -.5f) * glm::vec2(clip) / clip.w) * m_ViewportSize;
        };
        const auto origin = pixel(center);
        const auto toIm = [](glm::vec2 p) { return ImVec2(p.x, p.y); };
        auto *draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(toIm(m_ViewportBounds[0]), toIm(m_ViewportBounds[1]), true);
        const auto tint = shape.Enabled ? ImGui::GetColorU32(PropertyUI::Emerald) : IM_COL32(178, 181, 184, 225);
        const auto line = [&](glm::vec3 a, glm::vec3 b) {
            auto from = vp * glm::vec4(emitter.Position + a, 1);
            auto to = vp * glm::vec4(emitter.Position + b, 1);
            if (from.w > 0 && to.w > 0) draw->AddLine(toIm(pixel(from)), toIm(pixel(to)), tint, 2);
        };
        const auto x = .5f * emitter.X, y = .5f * emitter.Y;
        line(-x-y, x-y); line(x-y, x+y); line(x+y, y-x); line(y-x, -x-y);
        const float length = .8f * std::min(glm::length(x), glm::length(y));
        const auto tip = emitter.Normal * length;
        const auto wing = glm::normalize(x) * (.12f * length);
        line(glm::vec3(0), tip);
        line(tip, tip * .75f + wing);
        line(tip, tip * .75f - wing);

        bool dragging = false;
        auto &io = ImGui::GetIO();
        if (resize) {
            auto *window = ImGui::GetCurrentWindow();
            const glm::vec3 axes[] = {x, -x, y, -y};
            const float radius = .42f * ImGui::GetFontSize();
            const bool cancel = !Input::IsFocused() || io.AppFocusLost || io.WantTextInput ||
                ImGui::IsKeyPressed(ImGuiKey_Escape, false) || m_Navigation.Active() ||
                ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
            ImGui::PushID(m_EditorScene.get());
            ImGui::PushID(int(entt::entity(entity)));
            for (int i = 0; i < 4; ++i) {
                const auto id = window->GetID(i);
                ImGui::KeepAliveID(id);
                const auto edge = vp * glm::vec4(emitter.Position + axes[i], 1);
                if (!(edge.w > 0)) continue;
                const auto point = pixel(edge), dir = point - origin;
                const float length2 = glm::dot(dir, dir);
                if (length2 < radius * radius) continue;
                const bool over = m_ViewportHovered && !m_Navigation.Active() && !io.KeyAlt && !io.KeyShift &&
                    !Input::IsKeyPressed(Key::Space) && glm::distance(glm::vec2(io.MousePos.x, io.MousePos.y), point) < radius * 1.6f && !io.WantTextInput &&
                    !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
                if (over && !cancel && ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemActive()) {
                    m_SceneHierarchyPanel.FinishUIEdit(false);
                    m_LightGrip = id;
                    ImGui::SetActiveID(id, window);
                    ImGui::FocusWindow(window);
                }
                if (m_LightGrip == id && cancel) CancelLightGrip();
                const bool active = m_LightGrip == id && ImGui::GetActiveID() == id;
                // The last motion and mouse-up may arrive together. Publish that final delta before Poll commits.
                if (active && !io.MouseDown[0]) { ImGui::ClearActiveID(); m_LightGrip = 0; }
                draw->AddCircleFilled(toIm(point), radius, IM_COL32(17, 30, 28, 255));
                draw->AddCircleFilled(toIm(point), radius - 1.5f, over || active ? IM_COL32_WHITE : tint);
                if (!(over || active)) continue;
                ImGui::SetTooltip("%s  %.3f × %.3f world units", i < 2 ? "Width" : "Height",
                                  glm::length(emitter.X), glm::length(emitter.Y));
                m_ViewportHovered = false; // The handle owns this click, including over another entity.
                if (!active) continue;
                dragging = io.MouseDown[0];
                if (ImGui::IsMouseClicked(0)) continue;
                // Invert perspective along this axis. Only movement parallel to its projection resizes.
                const float delta = glm::dot(glm::vec2(io.MouseDelta.x, io.MouseDelta.y), dir) / length2;
                const float denominator = center.w + delta * (center.w - edge.w);
                if (delta == 0 || denominator <= 0) continue;
                auto before = UIEditValues::Capture(entity), next = before;
                auto &size = i < 2 ? next.Panel->Width : next.Panel->Height;
                size = LightEditing::PanelSize(size * (1.f + delta) * center.w / denominator);
                PropertyUI::EditActivity activity;
                activity.Changed = true;
                activity.Item = id;
                if (!m_GizmoEdit.Edit(*m_EditorScene, &m_Authoring->SceneHistory(), entity.GetUUID(),
                                      "Resize rectangle light", before, next, activity, id))
                    ActionFailed(m_GizmoEdit.Error());
            }
            ImGui::PopID();
            ImGui::PopID();
        }
        draw->PopClipRect();
        return dragging;
    }

    void EditorLayer::DrawObjectIcons() {
        if (m_SceneState == SceneState::Play || !m_ActiveScene || m_ViewportSize.x <= 0 ||
            m_ViewportSize.y <= 0)
            return;
        auto* draw = ImGui::GetWindowDrawList();
        const float unit = ImGui::GetFontSize();
        const auto origin = m_ViewportBounds[0], end = m_ViewportBounds[1];
        draw->PushClipRect({origin.x, origin.y}, {end.x, end.y}, true);
        const auto vp = m_NavigationCamera.GetViewProjection();
        if (m_ViewportSize.x > unit * 26 && m_ViewportSize.y > unit * 22 &&
            m_ActiveScene->RenderError().empty()) {
            const char* projection =
                m_NavigationCamera.Navigation() == EditorNavigation::Orbit ? "Perspective" : "Orthographic";
            const float width = ImGui::CalcTextSize(projection).x;
            draw->AddRectFilled({origin.x + unit * .6f, origin.y + unit * .6f},
                                {origin.x + width + unit * 2, origin.y + unit * 2.3f},
                                IM_COL32(22, 30, 32, 190), unit * .34f);
            draw->AddText({origin.x + unit * 1.3f, origin.y + unit * .9f}, IM_COL32(213, 229, 226, 255),
                          projection);
            ImVec2 center(end.x - 2.5f * unit, origin.y + 2.5f * unit);
            const ImU32 colors[] = {IM_COL32(244, 106, 109, 255), IM_COL32(116, 222, 136, 255),
                                    IM_COL32(99, 168, 255, 255)};
            const char* names[] = {"X", "Y", "Z"};
            for (int i = 0; i < 3; ++i) {
                auto dir = m_NavigationCamera.GetViewMatrix()[i];
                if (dir.x * dir.x + dir.y * dir.y < .14f)
                    continue;
                draw->AddLine(center, {center.x + dir.x * unit * 1.3f, center.y - dir.y * unit * 1.3f},
                              colors[i], 2);
                draw->AddText({center.x + dir.x * unit * 1.75f - unit * .25f,
                               center.y - dir.y * unit * 1.75f - unit * .5f},
                              colors[i], names[i]);
            }
        }
        if (!m_ObjectIcons) {
            draw->PopClipRect();
            return;
        }
        struct Marker {
            ImVec2 Center;
            float Depth;
            entt::entity Handle;
            Icons::Icon Icon;
        };
        std::array<Marker, 512> markers;
        size_t count = 0;
        auto add = [&](auto component, Icons::Icon icon) {
            using T = decltype(component);
            for (auto handle : m_ActiveScene->GetAllEntitiesWith<T>()) {
                if (count == markers.size())
                    break;
                Entity entity(handle, m_ActiveScene.get());
                if (Icons::ForEntity(entity) != icon)
                    continue;
                // Root markers need only the local origin. Resolve parents through the scene.
                glm::vec4 point;
                try {
                    const bool parented = uint64_t(m_ActiveScene->GetRelationship(entity).Parent) != 0;
                    point =
                        vp * (parented ? m_ActiveScene->GetWorldTransform(entity)[3]
                                       : glm::vec4(entity.GetComponent<TransformComponent>().Translation, 1));
                } catch (const std::exception&) {
                    continue;
                }
                if (!(point.w > 0 &&
                      glm::all(glm::lessThanEqual(glm::abs(glm::vec3(point)), glm::vec3(point.w)))))
                    continue;
                auto p = origin + (.5f + glm::vec2(.5f, -.5f) * glm::vec2(point) / point.w) * m_ViewportSize;
                markers[count++] = {{p.x, p.y}, point.z / point.w, handle, icon};
            }
        };
        add(CameraComponent{}, Icons::Camera);
        add(DirectionalLightComponent{}, Icons::Sun);
        add(PointLightComponent{}, Icons::Bulb);
        add(SpotLightComponent{}, Icons::Spot);
        add(RectLightComponent{}, Icons::Monitor);
        add(ReflectionProbeComponent{}, Icons::Globe);
        add(AudioSourceComponent{}, Icons::Audio);
        // X-ray markers. Draw far to near, so the last hit is also the topmost glyph.
        std::sort(markers.begin(), markers.begin() + count, [](const Marker& a, const Marker& b) {
            return a.Depth == b.Depth ? a.Handle > b.Handle : a.Depth > b.Depth;
        });
        const auto mouse = ImGui::GetMousePos();
        constexpr size_t labelLimit = 6;
        const bool spacious = m_ViewportSize.x >= unit * 38 && m_ViewportSize.y >= unit * 23;
        const bool showNames = spacious && count <= labelLimit;
        const float radius = showNames ? unit * 1.25f : unit;
        ImRect labels[labelLimit];
        size_t labelCount = 0;
        size_t hit = count;
        if (m_ViewportHovered && !m_Navigation.Active() && !ImGuizmo::IsUsing()) {
            for (size_t i = 0; i < count; ++i) {
                const float x = mouse.x - markers[i].Center.x, y = mouse.y - markers[i].Center.y;
                if (x * x + y * y <= radius * radius)
                    hit = i;
            }
        }
        auto selected = m_SceneHierarchyPanel.GetSelectedEntity();
        for (size_t i = 0; i < count; ++i) {
            const auto& m = markers[i];
            Entity entity(m.Handle, m_ActiveScene.get());
            const bool active = entity == selected;
            const auto color = active ? ImGui::GetColorU32(PropertyUI::Emerald) : Icons::Tint(m.Icon);
            draw->AddCircleFilled(m.Center, radius,
                                  active ? IM_COL32(15, 59, 48, 225) : IM_COL32(19, 28, 31, 120));
            if (active || hit == i)
                draw->AddCircle(m.Center, radius, hit == i ? IM_COL32_WHITE : color, 0, 1.7f);
            Icons::Draw(m.Icon, m.Center, radius * 1.6f, color);
            // In sparse views label unobstructed markers. Dense views show just the selection.
            if ((showNames || active) && hit != i && m_ViewportSize.x > unit * 26) {
                const auto& label = entity.GetName();
                const auto size = ImGui::CalcTextSize(label.c_str());
                const ImVec2 start(m.Center.x - size.x * .5f, m.Center.y + radius + unit * .2f);
                const ImRect bounds(start, {start.x + size.x, start.y + size.y});
                bool clear = start.x > origin.x && bounds.Max.x < end.x && bounds.Max.y < end.y &&
                             size.x <= unit * 12 && size.y <= unit;
                for (size_t j = 0; clear && j < labelCount; ++j)
                    clear = !bounds.Overlaps(labels[j]);
                for (size_t j = 0; clear && j < count; ++j) {
                    const auto p = markers[j].Center;
                    if (j != i)
                        clear = !bounds.Overlaps({{p.x - radius, p.y - radius}, {p.x + radius, p.y + radius}});
                }
                if (clear) {
                    labels[labelCount++] = bounds;
                    draw->AddText({start.x + 1, start.y + 1}, IM_COL32_BLACK, label.c_str());
                    draw->AddText(start, IM_COL32_WHITE, label.c_str());
                }
            }
            if (hit == i) {
                m_HoveredEntity = entity;
                ImGui::SetTooltip("%s", entity.GetName().c_str());
            }
        }
        draw->PopClipRect();
    }

    bool EditorLayer::CanFitRayPreview() const {
        return m_SceneState == SceneState::Edit && m_ActiveScene == m_EditorScene && Project::GetActive() &&
            m_NavigationCamera.Navigation() == EditorNavigation::Orbit && !m_PreviewID &&
            !m_GameView && !m_PresentationViewport && !m_PathEnabled;
    }

    void EditorLayer::LayoutViewport() {
        // The fitted preview has a fixed native backing even on a scaled display.
        // Retain the normal gate and the display pixel scale for the inset.
        const float aspects[]{0,1024.f/600.f,16.f/9.f,4.f/3.f,1.f,9.f/16.f,2.39f};
        const float aspect = m_FittedExtent.x ? float(m_FittedExtent.x) / m_FittedExtent.y : aspects[m_UIPreview];
        m_ViewportImageSize = m_ViewportPanelSize;
        if (aspect > 0 && m_ViewportImageSize.x > 0 && m_ViewportImageSize.y > 0) {
            if (m_ViewportImageSize.x / m_ViewportImageSize.y > aspect)
                m_ViewportImageSize.x = m_ViewportImageSize.y * aspect;
            else
                m_ViewportImageSize.y = m_ViewportImageSize.x / aspect;
        }
        m_ViewportImageOrigin = m_ViewportPanelOrigin + (m_ViewportPanelSize - m_ViewportImageSize) * .5f;
        m_ViewportBounds[0] = m_ViewportImageOrigin;
        m_ViewportSize = m_ViewportImageSize;
        const auto physical = ViewportFramebufferExtent();
        if (!m_RenderView.CompatiblePreview && physical.x && physical.y) {
            const auto scale = m_ActiveScene ? m_ActiveScene->Presentation().RenderScalePercent : 100;
            const auto layout = ViewResolution::Fit(SceneRenderExtent(physical,scale),physical);
            const auto units = m_ViewportImageSize / glm::vec2(physical);
            m_ViewportBounds[0] += glm::vec2(layout.Output.Origin) * units;
            m_ViewportSize = glm::vec2(layout.Output.Extent) * units;
        }
        m_ViewportBounds[1] = m_ViewportBounds[0] + m_ViewportSize;
    }

    glm::vec2 EditorLayer::ViewportMouse() const {
        return Input::GetMouseScreenPosition()-m_ViewportBounds[0];
    }
    glm::uvec2 EditorLayer::ViewportFramebufferExtent() const {
        if(m_ViewportImageSize.x<=0 || m_ViewportImageSize.y<=0)return {};
        if (m_FittedExtent.x) return m_FittedExtent;
        return glm::uvec2(glm::ceil(m_ViewportImageSize*m_ViewportPixelScale));
    }
    glm::vec2 EditorLayer::ViewportFramebufferPoint(glm::vec2 position) const {
        if(m_ViewportSize.x<=0||m_ViewportSize.y<=0||!m_Framebuffer)return {-1,-1};
        if (m_RenderView.CompatiblePreview) {
            if (!(position.x >= 0 && position.y >= 0 && position.x < m_ViewportSize.x && position.y < m_ViewportSize.y))
                return {-1,-1};
            return position * glm::vec2(ViewportFramebufferExtent()) / m_ViewportSize;
        }
        const auto& specification=m_ViewportOutput->GetSpecification();
        return (position+m_ViewportBounds[0]-m_ViewportImageOrigin)*glm::vec2(specification.Width,specification.Height)/m_ViewportImageSize;
    }
    bool EditorLayer::RuntimeUIWidgetBlocksInput() const {
        const auto& context=*ImGui::GetCurrentContext();
        const auto* viewport=ImGui::FindWindowByName(m_PresentationViewport?"Presentation viewport":"Viewport");
        // An Image has no active widget. ImGui nevertheless activates the
        // window's MoveId on a background press, even for a docked viewport.
        // Admit only that gesture; actual widgets, text fields and popups keep
        // ownership. Existing runtime capture continues outside the image.
        const bool viewportGesture=viewport&&context.ActiveId==viewport->MoveId&&
            (m_ViewportHovered||m_RuntimeSession.CameraInspectionGestureActive()||(m_ActiveScene&&m_ActiveScene->IsUICapturingPointer()));
        return OverViewportControls(ImGui::GetMousePos())||m_UIOverride.Capturing()||(m_Authoring&&m_Authoring->CapturingUIBinding())||context.IO.WantTextInput||ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId)||
            (ImGui::IsAnyItemActive()&&!viewportGesture);
    }
	void EditorLayer::OnEvent(Event& e)
	{
        if (e.GetEventType() == EventType::WindowResize) {
            if (m_ShotView) m_ShotView->Suspend();
            const auto& resize = static_cast<const WindowResizeEvent&>(e);
            if (!resize.GetWidth() || !resize.GetHeight()) {
                ReleasePathView();
                m_RenderView.Suspend();
                if (m_SceneState == SceneState::Play) m_RuntimeSession.ResizeFramebuffer(0,0);
            }
        }
        if(e.GetEventType()==EventType::WindowLostFocus ||
           (e.GetEventType()==EventType::WindowResize &&
            (!static_cast<WindowResizeEvent&>(e).GetWidth() || !static_cast<WindowResizeEvent&>(e).GetHeight())))
            {if(m_Authoring)m_Authoring->CancelEdits();else m_UIEdit.Finish(true);}
        if(e.GetEventType()==EventType::WindowLostFocus){ExitCamera();m_Navigation.Cancel();m_RuntimeSession.CancelCameraInspectionGesture();Input::SetPointerCaptured(false);}
        if(e.GetEventType()==EventType::MouseButtonReleased&&m_Navigation.UsesButton(static_cast<MouseButtonReleasedEvent&>(e).GetMouseButton())){
            m_Navigation.Cancel();Input::SetPointerCaptured(false);
        }
        if(m_Loading && m_Loading->Busy())return;
        if (e.GetEventType()==EventType::WindowFileDrop && m_Authoring && m_SceneState==SceneState::Edit)
        {
            const auto& paths=static_cast<WindowFileDropEvent&>(e).Paths;
            if (paths.size()==1) m_Authoring->ImportDroppedSource(paths.front());
            else ActionFailed("Drop one source at a time to review its import destination");
            e.Handled=true;
            return;
        }
        // Events arrive before the next ImGui frame. Retire viewport ownership
        // immediately on an outside press, rather than trusting last frame's
        // NavWindow while a text field or another editor panel acquires focus.
        if(m_SceneState==SceneState::Play&&e.GetEventType()==EventType::MouseButtonPressed) {
            auto point=Input::GetMouseScreenPosition()-m_ViewportBounds[0];
            if(!GameUI::Rect{{0,0},m_ViewportSize}.Contains(point)){
                m_ViewportFocused=false;m_RuntimeSession.SetInput(ViewportMouse(),false);
            }
        }
        if(m_SceneState==SceneState::Play)m_RuntimeSession.SubmitUIEvent(e,ViewportMouse(),m_ViewportFocused && !RuntimeUIWidgetBlocksInput());
        if(e.GetEventType()==EventType::WindowLostFocus || e.GetEventType()==EventType::WindowResize)
            {m_Navigation.Cancel();m_RuntimeSession.CancelCameraInspectionGesture();Input::SetPointerCaptured(false);}
        if(e.GetEventType()==EventType::MouseScrolled && RouteNavigationScroll(static_cast<MouseScrolledEvent&>(e).GetYOffset(),Input::IsFocused()))e.Handled=true;

		EventDispatcher dispatcher(e);
		dispatcher.Dispatch<KeyPressedEvent>(HZ_BIND_EVENT_FN(EditorLayer::OnKeyPressed));
		dispatcher.Dispatch<MouseButtonPressedEvent>(HZ_BIND_EVENT_FN(EditorLayer::OnMouseButtonPressed));
	}

    bool EditorLayer::OnKeyPressed(KeyPressedEvent& event) {
        if (m_PreviewID && event.GetKeyCode()==Key::Escape && !ImGui::GetIO().WantTextInput) {
            if (m_PickingFocus) m_PickingFocus = false;
            else ExitCamera();
            return true;
        }
        if (!m_ViewportFocused || event.IsRepeat() || event.GetKeyCode() != Key::F9) return false;
        m_Framebuffer->ToggleReconstruction();
        return true;
    }
    bool EditorLayer::OnMouseButtonPressed(MouseButtonPressedEvent&) {return false;} // Image item click below owns picking.

	void EditorLayer::OnOverlayRender()
	{
        if (m_PreviewID) return;
        if (m_GameView) return;
        auto beginOverlay=[&]() {
            if(m_SceneState==SceneState::Play) {
                if (!m_ActiveScene->GetActiveCameraEntity()) return false;
                Renderer2D::BeginScene(m_ActiveScene->EvaluateShot(0,m_Framebuffer->PresentationResolution().Output).ViewProjection);
            } else Renderer2D::BeginScene(m_NavigationCamera);
            return true;
        };
        if(!beginOverlay())return;

        const auto overlayState=RenderCommand::GetRasterState();RenderCommand::SetPickingMask(glm::bvec4(false));
        if(m_ShowGrid && m_SceneState!=SceneState::Play) {
            // A repeating, mip-filtered ten-unit cell covers the camera frustum.
            // Snap the support quad to complete periods so panning never moves the floor.
            if (!m_GridTexture)
            {
                TextureSpecification spec;
                spec.Width = spec.Height = 512;
                spec.MagFilter = TextureFilter::Linear;
                std::vector<uint8_t> pixels(spec.Width*spec.Height*4);
                for (unsigned y=0; y<spec.Height; ++y)
                    for (unsigned x=0; x<spec.Width; ++x)
                    {
                        auto coverage=[](float uv,float periods) {
                            float d=std::abs(std::remainder(uv*periods,1.f))*512.f/periods;
                            return std::clamp(1.6f-d,0.f,1.f);
                        };
                        float u=(x+.5f)/512.f,v=(y+.5f)/512.f;
                        float alpha=std::max(.52f*std::max(coverage(u,1),coverage(v,1)),
                                             .24f*std::max(coverage(u,10),coverage(v,10)));
                        auto i=(y*spec.Width+x)*4;
                        pixels[i]=94; pixels[i+1]=110; pixels[i+2]=128; pixels[i+3]=uint8_t(alpha*255);
                    }
                m_GridTexture=Texture2D::Create(spec);
                m_GridTexture->SetData(pixels.data(),uint32_t(pixels.size()));
            }
            const bool planar=m_NavigationCamera.Navigation()==EditorNavigation::Planar &&
                m_ActiveScene->GetAllEntitiesWith<MeshRendererComponent>().empty();
            const auto eye=m_NavigationCamera.GetPosition();
            const float extent=planar ? std::max(4096.f,40.f*m_NavigationCamera.PlanarSize()) : 4096.f;
            const float periods=2.f*std::ceil(extent/20.f);
            glm::vec3 center{10.f*std::round(eye.x/10.f),0,0};
            if(planar) {center.y=10.f*std::round(eye.y/10.f); center.z=-.01f;}
            else center.z=10.f*std::round(eye.z/10.f);
            auto transform=glm::translate(glm::mat4(1),center);
            if(!planar) transform=glm::rotate(transform,glm::radians(-90.f),glm::vec3(1,0,0));
            auto state=RenderCommand::GetRasterState();
            auto floorState=state; floorState.DepthWrite=false; floorState.DepthTest=true; floorState.Cull=CullFace::None;
            RenderCommand::SetRasterState(floorState);
            Renderer2D::DrawQuad(glm::scale(transform,glm::vec3(10.f*periods,10.f*periods,1)),m_GridTexture,periods);
            Renderer2D::EndScene();
            RenderCommand::SetRasterState(state);
            beginOverlay();
        }
		if (m_ShowPhysicsColliders)
		{
			// Box Colliders
			{
				auto view = m_ActiveScene->GetAllEntitiesWith<TransformComponent, BoxCollider2DComponent>();
				for (auto entity : view)
				{
					auto [tc, bc2d] = view.get<TransformComponent, BoxCollider2DComponent>(entity);

					glm::vec3 scale = tc.Scale * glm::vec3(bc2d.Size * 2.0f, 1.0f);

					glm::mat4 transform = glm::translate(glm::mat4(1.0f), tc.Translation)
						* glm::rotate(glm::mat4(1.0f), tc.Rotation.z, glm::vec3(0.0f, 0.0f, 1.0f))
						* glm::translate(glm::mat4(1.0f), glm::vec3(bc2d.Offset, 0.001f))
						* glm::scale(glm::mat4(1.0f), scale);

					Renderer2D::DrawRect(transform, glm::vec4(0, 1, 0, 1));
				}
			}

			// Circle Colliders
			{
				auto view = m_ActiveScene->GetAllEntitiesWith<TransformComponent, CircleCollider2DComponent>();
				for (auto entity : view)
				{
					auto [tc, cc2d] = view.get<TransformComponent, CircleCollider2DComponent>(entity);

					glm::vec3 scale(tc.Scale.x*cc2d.Radius*2,tc.Scale.x*cc2d.Radius*2,1);
                    glm::mat4 transform=glm::translate(glm::mat4(1),tc.Translation)
                        * glm::rotate(glm::mat4(1),tc.Rotation.z,glm::vec3(0,0,1))
                        * glm::translate(glm::mat4(1),glm::vec3(cc2d.Offset,.001f))
                        * glm::scale(glm::mat4(1),scale);

					Renderer2D::DrawCircle(transform, glm::vec4(0, 1, 0, 1), 0.01f);
				}
			}
		}

        auto detail=m_SceneHierarchyPanel.GetSelectedEntity();
        if (m_SelectionDetails && m_SceneState != SceneState::Play && detail &&
            detail.BelongsTo(m_ActiveScene.get()) && detail.HasComponent<CameraComponent>())
        {
            const auto gate = m_Framebuffer->PresentationResolution().Output;
            if (gate.Fits())
            {
                const auto shot = m_ActiveScene->EvaluateShot(detail.GetUUID(), gate);
                const bool clips = m_CameraGuide == 1;
                if (const auto corners = CameraGuideCorners(shot, clips))
                {
                    // The navigation camera owns observer clipping and scene occlusion.
                    const glm::vec4 frame(.46f, .82f, .9f, .85f), ray(.46f, .82f, .9f, .45f);
                    for (int i = 0; i < 8; ++i)
                        for (int bit : {1, 2, 4})
                            if (!(i & bit))
                                Renderer2D::DrawLine((*corners)[i], (*corners)[i | bit],
                                                     !clips && bit == 4 ? ray : frame);
                }
            }
        }
        if(m_SelectionDetails && m_SceneState!=SceneState::Play &&
            detail && (detail.HasComponent<PointLightComponent>() || detail.HasComponent<SpotLightComponent>() ||
             detail.HasComponent<ReflectionProbeComponent>())) {
        Renderer2D::EndScene(); // Finish passive overlays before enabling ID writes.
        RenderCommand::SetPickingMask(glm::bvec4(true));beginOverlay();
        // Scene-owned light gizmos write their entity ID for normal viewport selection.
        auto lightGizmos=[&](auto component) {
            using T=decltype(component);
            for(auto h:m_ActiveScene->GetAllEntitiesWith<T>()) {
                Entity e(h,m_ActiveScene.get());
                if(e!=detail) continue;
                const auto &light=e.GetComponent<T>();
                const auto world=m_ActiveScene->GetWorldTransform(e);
                // Scene rendering owns validation diagnostics. Keep its invalid draft
                // editable instead of throwing again while drawing an overlay.
                try{light.Validate();LightPosition(world);}catch(const std::exception&){continue;}
                glm::vec3 p(world[3]);
                glm::vec4 color(1, .76f, .34f, light.Enabled ? (m_GizmoType == ImGuizmo::SCALE ? .57f : 1.f) : .35f);
                constexpr unsigned segments=64;
                if constexpr(std::is_same_v<T,PointLightComponent>) {
                    for(int axis=0;axis<3;++axis)for(unsigned i=0;i<segments;++i) {
                        float a=6.2831853f*float(i)/segments,b=6.2831853f*float(i+1)/segments;
                        glm::vec3 u(0),v(0);u[(axis+1)%3]=std::cos(a)*light.Range;u[(axis+2)%3]=std::sin(a)*light.Range;
                        v[(axis+1)%3]=std::cos(b)*light.Range;v[(axis+2)%3]=std::sin(b)*light.Range;
                        Renderer2D::DrawLine(p+u,p+v,color,int(h));
                    }
                } else {
                    glm::vec3 direction;try{direction=DirectionalTravel(world);}catch(const std::exception&){continue;}
                    const auto right=glm::normalize(glm::cross(direction,std::abs(direction.y)<.99f?glm::vec3(0,1,0):glm::vec3(1,0,0)));
                    const auto up=glm::cross(right,direction);
                    for(float angle:{light.InnerCone,light.OuterCone}) {
                        const auto center=p+direction*(light.Range*std::cos(angle));const float radius=light.Range*std::sin(angle);
                        for(unsigned i=0;i<segments;++i){float a=6.2831853f*float(i)/segments,b=6.2831853f*float(i+1)/segments;
                            auto q=center+radius*(right*std::cos(a)+up*std::sin(a));
                            Renderer2D::DrawLine(q,center+radius*(right*std::cos(b)+up*std::sin(b)),color,int(h));
                            if(i%16==0)Renderer2D::DrawLine(p,q,color,int(h));
                        }
                    }
                    Renderer2D::DrawLine(p,p+direction*light.Range,color,int(h));
                }
            }
        };
        lightGizmos(PointLightComponent{});lightGizmos(SpotLightComponent{});
        for (auto handle : m_ActiveScene->GetAllEntitiesWith<ReflectionProbeComponent>())
        {
            Entity entity(handle, m_ActiveScene.get());
            if(entity!=detail) continue;
            const auto &probe = entity.GetComponent<ReflectionProbeComponent>();
            const glm::vec3 position(m_ActiveScene->GetWorldTransform(entity)[3]);
            try { probe.Validate(); probe.ValidatePosition(position); }
            catch (const std::exception &) { continue; }
            const glm::vec4 influence(.25f, .85f, 1.f, probe.Enabled ? 1.f : .45f);
            auto drawBox = [&](glm::vec3 center, glm::vec3 extent, const glm::vec4 &color) {
                for (int corner = 0; corner < 8; ++corner)
                {
                    const auto start = center + extent * glm::vec3(
                        corner & 1 ? 1.f : -1.f, corner & 2 ? 1.f : -1.f, corner & 4 ? 1.f : -1.f);
                    for (int axis = 0; axis < 3; ++axis)
                        if (!(corner & (1 << axis)))
                        {
                            auto end = start;
                            end[axis] += 2 * extent[axis];
                            Renderer2D::DrawLine(start, end, color, int(handle));
                        }
                }
            };
            if (probe.ProjectionOffset != glm::vec3(0) || probe.ProjectionHalfSize != probe.InfluenceHalfSize)
                drawBox(position + probe.ProjectionOffset, probe.ProjectionHalfSize, glm::vec4(1.f, .6f, .2f, influence.a));
            drawBox(position, probe.InfluenceHalfSize, influence);
        }
        Renderer2D::EndScene();RenderCommand::SetPickingMask(glm::bvec4(false));beginOverlay();
        }
		// Draw selected entity outline
		if (Entity selectedEntity = m_SceneHierarchyPanel.GetSelectedEntity(); selectedEntity && !selectedEntity.HasComponent<CameraComponent>() && !selectedEntity.HasComponent<DirectionalLightComponent>() && !selectedEntity.HasComponent<AudioSourceComponent>() && !selectedEntity.HasComponent<PointLightComponent>() && !selectedEntity.HasComponent<SpotLightComponent>() && !selectedEntity.HasComponent<RectLightComponent>() && !selectedEntity.HasComponent<ReflectionProbeComponent>() && !selectedEntity.HasComponent<MeshRendererComponent>() && !selectedEntity.HasComponent<UIRectComponent>() && !selectedEntity.HasComponent<UICanvasComponent>())
		{
			const auto transform = m_ActiveScene->GetWorldTransform(selectedEntity);
            if(auto* sprite=m_ActiveScene->RenderedSprite(selectedEntity)) {
                for(size_t i=0;i<4;++i)Renderer2D::DrawLine(glm::vec3(transform*glm::vec4(sprite->Corners[i],0,1)),glm::vec3(transform*glm::vec4(sprite->Corners[(i+1)%4],0,1)),glm::vec4(1,.5f,0,1));
            } else Renderer2D::DrawRect(transform, glm::vec4(1.0f, 0.5f, 0.0f, 1.0f));
		}

		Renderer2D::EndScene();
        RenderCommand::SetRasterState(overlayState);
	}

	bool EditorLayer::ActionFailed(const std::string& message)
	{
		m_ActionError = message;
        Log::GetClientLogger()->log(spdlog::source_loc{"Authoring",0,""},spdlog::level::err,"{}",message);
		return false;
	}

	void EditorLayer::ClearSceneObservers()
	{
        ResetRayEvidence();
        if (m_Console) m_Console->NextContext();
        ExitCamera();
        ReleasePathView();
        if (m_Framebuffer) {
            m_Framebuffer->ResetEditorReadback();
            m_Framebuffer->ConfigureSceneReconstruction();
        }
        m_NavigationCamera.ExposurePreviewStops = 0;
        if (m_OutputComposition) m_OutputComposition->ResetEditorReadback();
        if(m_Authoring)m_Authoring->CancelEdits();
        m_UIEdit.Finish(true);
		m_HoveredEntity = {};
        m_GizmoError.clear();
		m_SceneHierarchyPanel.SetContext(nullptr);
	}

    bool EditorLayer::OpenProject(const std::filesystem::path& path)
    {
        return OpenProject(path, ProjectOpenOptions{});
    }
    bool EditorLayer::OpenProject(const std::filesystem::path& path,const ProjectOpenOptions& options)
    {
        if(m_Loading && !m_Loading->Running() && !Application::Get().IsRenderingUI())
            return m_Loading->Run("Open project: "+path.filename().generic_u8string(),
                [&]{return OpenProject(path,options);}, !Project::GetActive() && !options.SaveDescriptor && !options.RelocatedWorkspace);
        const auto cancelled = [&] { return m_Loading && m_Loading->Cancelled(); };
        if(m_Authoring && !m_Authoring->Require(EditorAction::ReplaceProject))return false;
        if(m_Authoring)m_Authoring->FlushWorkspace();
        m_OpenPath=std::filesystem::absolute(path).lexically_normal();m_OpenIsProject=true;m_OpenLoad={};
        try {
            if(path.extension()!=".hproj")throw std::runtime_error("Select a .hproj descriptor");
            OperationProgress::Report("Read project descriptor");
            if (cancelled()) return false;
            FileDocument projectFile;projectFile.Open(path);
            auto project=Project::LoadCandidate(path,&m_OpenLoad);
            if(!project)throw std::runtime_error(m_OpenLoad.Error.empty()?"Cannot parse/open project":m_OpenLoad.Error);
            if (std::filesystem::is_directory(project->GetAssetRoot()) && RecoverAssetRelocation(project->GetAssetRoot()))
            {
                projectFile.Open(path);
                project = Project::LoadCandidate(path, &m_OpenLoad);
                if (!project)
                    throw std::runtime_error(m_OpenLoad.Error);
                HZ_CORE_INFO("Recovered interrupted asset relocation for {}", path.generic_u8string());
            }
            auto& config=project->GetConfig();
            const bool renderingMigration = options.Config && project->GetRendererRequests().Version == 1 &&
                options.Config->Rendering && options.Config->Rendering->Version == 2;
            if (renderingMigration && options.Config->Rendering->Backend != RendererBackend::Automatic)
                throw std::runtime_error("Migrate to Automatic before saving an explicit backend request");
            if(options.Config){config=*options.Config;m_OpenLoad.Migration=true;}
            if(!options.Assets.empty()) {
                const auto relative=std::filesystem::weakly_canonical(options.Assets).lexically_relative(std::filesystem::weakly_canonical(path.parent_path()));
                if(relative!=".")Project::ResolveOwnedAsset(path.parent_path(),relative);
                config.AssetDirectory=relative;m_OpenLoad.Migration=true;
            }
            const auto assets=project->GetAssetRoot();
            if(!options.Scene.empty()) {
                config.StartScene=Project::MakeAssetReference(assets,options.Scene);
                Project::ResolveOwnedAsset(assets,config.StartScene);
                m_OpenLoad.Migration=true;
            }
            auto scene=CreateRef<Scene>();
            FileDocument sceneFile;
            DocumentLoadReport sceneReport;
            std::filesystem::path startScene;
            const bool assetRootExists=std::filesystem::is_directory(assets);
            if(!options.WithoutScene) {
                const auto sceneReference = options.RelocatedWorkspace ?
                    std::filesystem::u8path(options.RelocatedWorkspace->Scene) : config.StartScene;
                startScene=Project::ResolveAssetPath(assets,sceneReference);
                if(!assetRootExists || !std::filesystem::is_regular_file(startScene)) {
                    m_OpenLoad.State=DocumentLoadState::NeedsDecision;
                    m_OpenLoad.Error=!assetRootExists?"Assets directory is missing: "+assets.generic_u8string():"Startup scene is missing: "+startScene.generic_u8string();
                    if(m_Authoring)m_Authoring->ReportOpen(path,m_OpenLoad);
                    return ActionFailed(m_OpenLoad.Error+". Open Console to Locate or explicitly open the workspace without a scene.");
                }
                OperationProgress::Report("Read scene: "+startScene.filename().generic_u8string());
                if (cancelled()) return false;
                sceneFile.Open(startScene);
                SceneSerializer loader(scene,assets,true,project->GetAssets());
                if(!loader.DeserializeText(sceneFile.Original()))throw std::runtime_error(loader.Report().Error);
                if (cancelled()) return false;
                sceneReport=loader.Report();
                if(sceneReport.Migration || !sceneReport.Problems.empty())sceneFile.PreserveOriginal();
            } else {
                scene->SetAssets(project->GetAssets());sceneReport.State=DocumentLoadState::Ready;
                m_OpenLoad.Problems.push_back({0,"Startup scene","Opened workspace without a scene; descriptor references retained",path});
            }
            scene->OnViewportResize(static_cast<uint32_t>(m_ViewportSize.x),static_cast<uint32_t>(m_ViewportSize.y));
            if (m_PathEnabled && !options.WithoutScene) {
                // Resolve CPU assets during loading. The first live view
                // seals again after navigation and any intervening edits.
                OperationProgress::Report("Prepare path scene assets");
                if (cancelled()) return false;
                try {
                    std::string problems;
                    scene->SealRenderScene(&problems);
                } catch (const std::exception& error) {
                    // Keep damaged content editable. DrawPathView reports the live failure.
                    HZ_CORE_WARN("Path scene preparation deferred: {}",error.what());
                }
            }
            OperationProgress::Report("Index asset folders");
            if (cancelled()) return false;
            auto browser=assetRootExists?CreateScope<ContentBrowserPanel>(assets):nullptr;
            projectFile.Check();if(!sceneFile.Path().empty())sceneFile.Check();
            const auto assembly=Project::ResolveAssetPath(assets,config.ScriptModulePath);
            Scope<ScriptAssemblyCandidate> scriptCandidate;
            // Only the managed application assembly has a watcher. Its published path and
            // domain remain valid across ordinary content changes.
            const bool keepAssembly = options.RelocatedWorkspace && Project::GetActive() &&
                assembly == Project::ResolveAssetPath(Project::GetAssetDirectory(), Project::GetActive()->GetConfig().ScriptModulePath);
            // A project without a module bypasses StageAssembly. Preserve the
            // accepted scene there too if a retired generation is still alive.
            if (const char* warning = ScriptEngine::ReloadWarning(); warning && !keepAssembly)
                throw std::runtime_error(warning);
            // Do not execute an unused game module just to inspect content.
            if (!keepAssembly && !RuntimeSession::RequiredScriptClasses(scene).empty()) {
                if (!std::filesystem::is_regular_file(assembly))
                    m_OpenLoad.Problems.push_back({0,"Scripts","Missing game module. Build trusted sources or supply a matching .NET 10 module.",assembly});
                else {
                    OperationProgress::Report("Load managed scripts and dependencies");
                    if (cancelled()) return false;
                    try { scriptCandidate=ScriptEngine::StageAssembly(assembly); }
                    catch (const std::runtime_error& error) {
                        // A failed replacement must leave the current workspace intact.
                        if (Project::GetActive()) throw;
                        m_OpenLoad.Problems.push_back({0,"Scripts",error.what(),assembly});
                    }
                }
            }
            if (m_Loading && m_Loading->CanCancel()) {
                // Deliver close events queued during synchronous script staging.
                Application::Get().GetWindow().PollStartupEvents();
                OperationProgress::Report("Finish opening project");
            }
            // Finish any worker and destroy a staged script candidate on cancellation.
            // From here descriptor writes and publication must run as one operation.
            if (cancelled()) return false;
            if (m_Loading) m_Loading->BeginCommit();
            if(options.SaveDescriptor) {
                // A valid project/scene/browser/domain candidate now exists; guard the accepted descriptor.
                if(m_ProjectFile.Path()!=projectFile.Path())throw std::runtime_error("Settings project identity changed");
                m_ProjectFile.Check();
                if (!renderingMigration)
                    projectFile = m_ProjectFile;
                else if (projectFile.Original() != m_ProjectFile.Original())
                    throw std::runtime_error("Project descriptor changed before rendering migration");
                projectFile.PreserveOriginal();
                auto recovery = Resources::Get().UserData / "recovery";
                if (renderingMigration) recovery /= "rendering-v1";
                projectFile.Save(ProjectSerializer(project).SerializeText(), recovery);
                if (renderingMigration)
                    m_OpenLoad.Problems.erase(
                        std::remove_if(m_OpenLoad.Problems.begin(), m_OpenLoad.Problems.end(),
                                       [](const auto& problem) { return problem.Property == "Runtime rendering"; }),
                        m_OpenLoad.Problems.end());
                m_OpenLoad.Saved();
            }
            OperationProgress::Report("Commit checked workspace");
            if(scriptCandidate)ScriptEngine::CommitAssembly(std::move(scriptCandidate),[this]{if(m_SceneState!=SceneState::Edit)OnSceneStop();});
            else if (!keepAssembly) {if(m_SceneState!=SceneState::Edit)OnSceneStop();ScriptEngine::ClearApplicationAssembly();}
            for(auto handle:scene->GetAllEntitiesWith<ScriptComponent>()) {
                Entity entity(handle,scene.get());const auto& name=entity.GetComponent<ScriptComponent>().ClassName;
                if(!name.empty() && !ScriptEngine::EntityClassExists(name))
                    m_OpenLoad.Problems.push_back({entity.GetUUID(),"Script class","Unavailable class: "+name,assembly});
            }
            m_OpenLoad.Problems.insert(m_OpenLoad.Problems.end(),sceneReport.Problems.begin(),sceneReport.Problems.end());
            m_OpenLoad.State=m_OpenLoad.Problems.empty()?DocumentLoadState::Ready:DocumentLoadState::EditableWithProblems;
            if(m_OpenLoad.Migration || !m_OpenLoad.Problems.empty())projectFile.PreserveOriginal();
            ClearSceneObservers();Project::SetActive(project);
            ResetRayEvidence();
            m_RayRequest={};
            m_RayPreview=false;
            m_RayExtent={};
            m_ProjectPath=std::filesystem::absolute(path).lexically_normal();m_EditorScenePath=startScene;
            m_ProjectFile=std::move(projectFile);m_SceneFile=std::move(sceneFile);
            m_ProjectLoad=m_OpenLoad;m_SceneLoad=std::move(sceneReport);
            m_EditorScene=scene;m_ActiveScene=scene;m_ContentBrowserPanel=std::move(browser);
            if(m_Authoring){m_Authoring->BindProject(options.RelocatedWorkspace);m_Authoring->ReportOpen(path,m_OpenLoad);}
            m_SceneHierarchyPanel.SetContext(scene);
            if (options.RelocatedWorkspace && scene->IsEntityValid(options.RelocatedWorkspace->Entity))
                m_SceneHierarchyPanel.SetSelectedEntity(scene->GetEntityByUUID(options.RelocatedWorkspace->Entity));
            m_ActionError.clear();
            HZ_CORE_INFO("Hazelnut ready: {}",config.Name);return true;
        } catch(const std::exception& error) {
            m_OpenLoad.State=DocumentLoadState::Rejected;m_OpenLoad.Error=error.what();
            if(m_Authoring)m_Authoring->ReportOpen(path,m_OpenLoad);
            return ActionFailed("Open project '"+path.generic_u8string()+"': "+error.what());
        }
    }

	bool EditorLayer::OpenProject()
	{
		const auto path = FileDialogs::OpenFile("Hazel Project (*.hproj)\0*.hproj\0");
		return !path.empty() && OpenProject(std::filesystem::u8path(path));
	}

	bool EditorLayer::SaveProject()
	{
        if(m_Authoring && !m_Authoring->Require(EditorAction::EditAsset))return false;
		if (m_ProjectPath.empty()) return ActionFailed("Open a project before saving it");
		try {
            if(m_ProjectFile.Path()!=std::filesystem::absolute(m_ProjectPath).lexically_normal())throw std::runtime_error("Project document identity changed; reopen before saving");
            m_ProjectFile.Save(ProjectSerializer(Project::GetActive()).SerializeText(),Resources::Get().UserData/"recovery");
            m_ProjectLoad.Saved();
            if(!m_ProjectFile.Backup().empty())HZ_INFO("Original project preserved at {}",m_ProjectFile.Backup().generic_u8string());
        }catch(const std::exception& error){return ActionFailed(error.what());}
		m_ActionError.clear(); return true;
	}

	void EditorLayer::NewScene(std::optional<NewSceneDefaults> overrideDefaults)
    {
        if(m_Authoring && !m_Authoring->Require(EditorAction::ReplaceScene))return;
        const auto defaults=overrideDefaults.value_or(Project::GetActive()?Project::GetActive()->GetConfig().SceneDefaults:NewSceneDefaults{});
        auto candidate=CreateRef<Scene>();
        if(Project::GetActive())candidate->SetAssets(Project::GetActive()->GetAssets());
        SceneSerializer loader(candidate);
        SceneDefaults::Encode(defaults);
        if (defaults.DirectStarter)
            NativeStarter::Ensure(Resources::Resolve("Templates"), Project::GetAssetDirectory());
        if(!loader.DeserializeText(SceneDefaults::CreateDocument("Untitled",defaults)))
            throw std::runtime_error("Native new-scene factory: "+loader.Report().Error);
        // Only a complete validated candidate can retire the accepted document.
        if(m_SceneState!=SceneState::Edit)OnSceneStop();
        ClearSceneObservers();m_EditorScene=candidate;m_ActiveScene=candidate;
        m_SceneHierarchyPanel.SetContext(candidate);
        m_EditorScenePath.clear();m_SceneFile={};m_SceneLoad={};m_ActionError.clear();
        if(m_Authoring)m_Authoring->MarkSceneSaved();
    }

	bool EditorLayer::OpenScene()
	{
		const auto path = FileDialogs::OpenFile("Hazel Scene (*.hazel)\0*.hazel\0");
		return !path.empty() && OpenScene(std::filesystem::u8path(path));
	}

    bool EditorLayer::OpenScene(const std::filesystem::path& path)
    {
        if(m_Loading && !m_Loading->Running() && !Application::Get().IsRenderingUI())
            return m_Loading->Run("Open scene: "+path.filename().generic_u8string(),[&]{return OpenScene(path);});
        if(m_Authoring && !m_Authoring->Require(EditorAction::ReplaceScene))return false;
        m_OpenPath=std::filesystem::absolute(path).lexically_normal();m_OpenIsProject=false;m_OpenLoad={};
        try {
            if(path.extension()!=".hazel")throw std::runtime_error("Select a .hazel scene");
            OperationProgress::Report("Read scene document");FileDocument file;file.Open(path);
            auto scene=CreateRef<Scene>();
            scene->OnViewportResize(static_cast<uint32_t>(m_ViewportSize.x),static_cast<uint32_t>(m_ViewportSize.y));
            const auto assetRoot=Project::GetActive()?Project::GetAssetDirectory():std::filesystem::current_path();
            // A candidate must not reuse stale failures or alter the retained session's cache.
            auto candidateAssets=CreateRef<ProjectAssets>(assetRoot);
            SceneSerializer loader(scene,assetRoot,true,candidateAssets);
            if(!loader.DeserializeText(file.Original()))throw std::runtime_error(loader.Report().Error);
            m_OpenLoad=loader.Report();
            for(auto handle:scene->GetAllEntitiesWith<ScriptComponent>()) {
                Entity entity(handle,scene.get());const auto& name=entity.GetComponent<ScriptComponent>().ClassName;
                if(!name.empty() && !ScriptEngine::EntityClassExists(name))
                    m_OpenLoad.Problems.push_back({entity.GetUUID(),"Script class","Unavailable class: "+name,{}});
            }
            if(!m_OpenLoad.Problems.empty())m_OpenLoad.State=DocumentLoadState::EditableWithProblems;
            if(m_OpenLoad.Migration || !m_OpenLoad.Problems.empty())file.PreserveOriginal();
            OperationProgress::Report("Check document identity and refresh assets");file.Check();
            if(m_SceneState!=SceneState::Edit)OnSceneStop();
            if(Project::GetActive()) {
                // Keep shared save/assignment invalidation after successful staged Open.
                auto assets=Project::GetActive()->GetAssets();assets->Refresh();scene->SetAssets(assets);
            }
            ClearSceneObservers();m_EditorScene=scene;m_ActiveScene=scene;m_EditorScenePath=std::filesystem::absolute(path).lexically_normal();
            m_SceneFile=std::move(file);m_SceneLoad=m_OpenLoad;
            m_SceneHierarchyPanel.SetContext(scene);m_ActionError.clear();
            if(m_Authoring){m_Authoring->MarkSceneSaved();m_Authoring->SceneOpened();m_Authoring->ReportOpen(path,m_OpenLoad);}
            return true;
        }catch(const std::exception& error){
            m_OpenLoad.State=DocumentLoadState::Rejected;m_OpenLoad.Error=error.what();
            if(m_Authoring)m_Authoring->ReportOpen(path,m_OpenLoad);
            return ActionFailed("Open scene '"+path.generic_u8string()+"': "+error.what());
        }
    }

	bool EditorLayer::SaveScene()
	{
        if(m_Authoring && !m_Authoring->Require(EditorAction::SaveScene))return false;
		return m_EditorScenePath.empty() ? SaveSceneAs() : SerializeScene(m_EditorScene, m_EditorScenePath);
	}

	bool EditorLayer::SaveSceneAs()
	{
        if(m_Authoring && !m_Authoring->Require(EditorAction::SaveScene))return false;
		m_ActionError.clear();
        const auto path = FileDialogs::SaveFile("Hazel Scene (*.hazel)\0*.hazel\0");
        return !path.empty() && SaveSceneAs(std::filesystem::u8path(path));
    }

    bool EditorLayer::SaveSceneAs(const std::filesystem::path& path)
    {
        if (!SerializeScene(m_EditorScene, path)) return false;
        if (m_Authoring) m_Authoring->SceneOpened();
        return true;
    }

    bool EditorLayer::SerializeScene(Ref<Scene> scene, const std::filesystem::path& path)
    {
        if (m_Authoring && !m_Authoring->Require(EditorAction::SaveScene)) return false;
        bool differentTarget = false;
        try
        {
            // The dialog confirms replacement. Snapshot its selection before
            // preparing the scene, including absence for exclusive creation.
            auto target = std::filesystem::absolute(path).lexically_normal();
            differentTarget = target != m_SceneFile.Path();
            FileDocument copy;
            if (differentTarget)
            {
                const auto status = std::filesystem::symlink_status(target);
                if (std::filesystem::exists(status))
                {
                    if (!std::filesystem::is_regular_file(status))
                        throw std::runtime_error("Choose a regular scene file or a new name.");
                    if (!m_SceneFile.Path().empty() && std::filesystem::exists(m_SceneFile.Path()) &&
                        std::filesystem::equivalent(target, m_SceneFile.Path()))
                        throw PublicationError(PublicationFailure::Conflict,
                            "This name refers to the active scene. Use Save or choose another file.");
                    copy.Open(target, true);
                }
            }

            if (m_Authoring) m_Authoring->PrepareSave();
            SceneSerializer serializer(scene);
            auto text = serializer.SerializeText();
            FileDocument::Admit(text.size());
            const bool active = scene == m_EditorScene;
            auto authored = active && m_Authoring ? serializer.CaptureAuthoredState() : std::string{};
            const auto revision = m_Authoring ? m_Authoring->SceneHistory().Revision() : 0;
            auto& file = differentTarget ? copy : m_SceneFile;
            if (differentTarget && file.Path().empty())
                file.Create(target, std::move(text));
            else
                file.Save(text, Resources::Get().UserData / "recovery");

            if (active)
            {
                // Verification can reject A, but can never adopt unrelated B.
                if (differentTarget)
                {
                    m_SceneFile = std::move(copy);
                    m_EditorScenePath = std::move(target);
                }
                m_SceneLoad.Saved();
                if (!m_OpenIsProject && m_OpenPath == m_SceneFile.Path() &&
                    (m_OpenLoad.State == DocumentLoadState::Ready || m_OpenLoad.State == DocumentLoadState::EditableWithProblems))
                    m_OpenLoad = m_SceneLoad;
                if (m_Authoring) m_Authoring->ScenePublished(std::move(authored), revision);
                if (!m_SceneFile.Backup().empty())
                    HZ_INFO("Original scene preserved at {}", m_SceneFile.Backup().generic_u8string());
            }
            m_ActionError.clear();
            return true;
        }
        catch (const PublicationError& error)
        {
            ActionFailed(error.what());
            if (scene == m_EditorScene && m_Authoring)
                m_Authoring->SceneSaveConflict(differentTarget, m_ActionError);
            return false;
        }
        catch (const std::exception& error)
        {
            return ActionFailed("Save scene '" + path.generic_u8string() + "': " + error.what());
        }
    }

	bool EditorLayer::ReloadScripts()
	{
        if(m_Authoring && !m_Authoring->Require(EditorAction::ReloadScripts))return false;
		try {
            m_ProjectFile.Check();
            if (!Project::GetActive()) throw std::runtime_error("Open a project before initializing scripts");
            const auto module = Project::GetAssetFileSystemPath(Project::GetActive()->GetConfig().ScriptModulePath);
            if (ScriptEngine::IsInitialized()) ScriptEngine::ReloadAssembly();
            else ScriptEngine::Init(module);
            if (m_Authoring) {
                m_Authoring->Resolve(AuthoringPanel::Issue::Reload);
                m_Authoring->ResolveScriptFindings(module);
            }
            m_ActionError.clear();return true;
        }
        catch (const std::runtime_error& error) {
            if (m_SceneState == SceneState::Play && m_RuntimeSession.HasScriptFault()) {
                OnSceneStop();
                m_Authoring->Report(AuthoringPanel::Issue::Play, "Play stopped · Script initialization failed", error.what());
            } else if (m_Authoring) m_Authoring->Report(AuthoringPanel::Issue::Reload, "Script reload failed", error.what());
            return ActionFailed(std::string("Reload scripts: ") + error.what());
        }
	}

	bool EditorLayer::OnScenePlay(bool useSavedAssets)
	{
        ExitCamera();
        m_Navigation.Cancel();Input::SetPointerCaptured(false);
        if(m_Authoring && !m_Authoring->Require(EditorAction::Play))return false;
        if(m_Authoring && !useSavedAssets){m_Authoring->GuardPlay(false);return m_SceneState==SceneState::Play;}
		if (m_SceneState == SceneState::Play) return true;
        if(m_Authoring)m_Authoring->CancelEdits();
		try {
            if (m_SceneState != SceneState::Edit) OnSceneStop();
            m_RuntimeSession.Resize(static_cast<uint32_t>(m_ViewportSize.x), static_cast<uint32_t>(m_ViewportSize.y));
            m_EditorSelection=uint64_t(m_SceneHierarchyPanel.GetSelectedEntity()?m_SceneHierarchyPanel.GetSelectedEntity().GetUUID():UUID(0));
            Scope<AudioPlayback> audio;
            auto prepare = [&] {
                // The worker receives only the asset root and cue policy.
                // Refresh live caches on the owner before strict Play validation.
                audio = RuntimeSession::PrepareAudio(m_EditorScene, [] {
                    if (Project::GetActive()) Project::GetActive()->GetAssets()->Refresh();
                });
                return !m_Loading || !m_Loading->Cancelled();
            };
            if (m_Loading && (!m_EditorScene->GetAllEntitiesWith<AudioSourceComponent>().empty() ||
                              !m_EditorScene->GetAllEntitiesWith<ScriptComponent>().empty() ||
                              !m_EditorScene->GetAllEntitiesWith<NativeScriptComponent>().empty())) {
                if (!m_Loading->Run("Start Play", prepare, true)) return false;
            } else if (!prepare()) return false;
            m_RuntimeSession.Start(Project::GetActive(), m_EditorScene, std::move(audio));
            try { if(m_Authoring)m_Authoring->ApplyRuntimeVSync(); }
            catch(...) {m_RuntimeSession.Stop();throw;}
            ClearSceneObservers();
            m_ActiveScene = m_RuntimeSession.GetScene(); m_SceneState = SceneState::Play;
            m_SceneHierarchyPanel.SetContext(m_ActiveScene);
            if (m_EditorSelection && m_ActiveScene->IsEntityValid(m_EditorSelection))
                m_SceneHierarchyPanel.SetSelectedEntity(m_ActiveScene->GetEntityByUUID(m_EditorSelection));
            if (m_Authoring) m_Authoring->Resolve(AuthoringPanel::Issue::Play);
            m_ActionError.clear();return true;
        } catch (const ScriptInitializationError& error) {
            m_Authoring->Report(AuthoringPanel::Issue::Play, "Play stopped · Script initialization failed", error.what());
            return ActionFailed(std::string("Play scene: ") + error.what());
        } catch (const ReadinessError& error) {
            m_Authoring->Report(AuthoringPanel::Issue::Play, "Play could not start", error.what(), error.EntityID, error.Component);
            return ActionFailed(std::string("Play scene: ") + error.what());
        } catch (const std::exception& error) {
            m_Authoring->Report(AuthoringPanel::Issue::Play, "Play could not start", error.what());
            return ActionFailed(std::string("Play scene: ") + error.what());
        }
	}

	bool EditorLayer::OnSceneSimulate(bool useSavedAssets)
	{
        ExitCamera();
        m_Navigation.Cancel();Input::SetPointerCaptured(false);
        if(m_Authoring)m_Authoring->CancelEdits();
        if(m_Authoring && !m_Authoring->Require(EditorAction::Simulate))return false;
        if(m_Authoring && !useSavedAssets){m_Authoring->GuardPlay(true);return m_SceneState==SceneState::Simulate;}
        try {
		if(Project::GetActive())Project::GetActive()->GetAssets()->Refresh();
		auto scene = Scene::Copy(m_EditorScene);
        RuntimeSession::Validate(scene, false);
        if(Project::GetActive()) {
            const auto reason=RendererPolicy::RestartReason(Project::GetActive()->GetRendererRequests(),Renderer::GetResolution(),Renderer::GetCapabilities(),Application::Get().GetSpecification().ProjectBackend);
            if(!reason.empty())throw std::runtime_error(reason);
        }
        m_EditorSelection=uint64_t(m_SceneHierarchyPanel.GetSelectedEntity()?m_SceneHierarchyPanel.GetSelectedEntity().GetUUID():UUID(0));
		scene->OnSimulationStart();
		if (m_SceneState != SceneState::Edit) OnSceneStop();
        try { if(m_Authoring)m_Authoring->ApplyRuntimeVSync(); }
        catch(...) {scene->OnSimulationStop();throw;}
		ClearSceneObservers();
		m_ActiveScene = scene; m_SceneState = SceneState::Simulate;
        m_Authoring->Resolve(AuthoringPanel::Issue::Simulation);
        m_SceneHierarchyPanel.SetContext(scene); m_ActionError.clear();return true;
        } catch (const ReadinessError& error) {
            m_Authoring->Report(AuthoringPanel::Issue::Simulation,"Simulation could not start",error.what(),error.EntityID,error.Component);
            return ActionFailed(std::string("Simulate scene: ")+error.what());
        } catch (const std::exception& error) {
            m_Authoring->Report(AuthoringPanel::Issue::Simulation,"Simulation could not start",error.what());
            return ActionFailed(std::string("Simulate scene: ")+error.what());
        }
	}

	void EditorLayer::OnSceneStop()
	{
        m_Navigation.Cancel();Input::SetPointerCaptured(false);
        if(m_SceneState==SceneState::Edit)return;
        if(m_Authoring && !m_Authoring->Require(EditorAction::RuntimeControl))return;
		HZ_CORE_ASSERT(m_SceneState == SceneState::Play || m_SceneState == SceneState::Simulate);
		ClearSceneObservers();
        if (m_SceneState == SceneState::Play) {
            if (m_RuntimeSession.GetScene()) m_RuntimeSession.Stop();
        } else if (m_SceneState == SceneState::Simulate) m_ActiveScene->OnSimulationStop();
		m_SceneState = SceneState::Edit; m_ActiveScene = m_EditorScene;
        if(m_Authoring)m_Authoring->RestoreEditorVSync();
		m_SceneHierarchyPanel.SetContext(m_ActiveScene);
        if(m_EditorSelection)m_SceneHierarchyPanel.SetSelectedEntity(m_EditorScene->GetEntityByUUID(m_EditorSelection));
	}

	void EditorLayer::OnScenePause()
	{
		if (m_SceneState == SceneState::Edit)
			return;

		m_ActiveScene->SetPaused(true);
	}

	void EditorLayer::OnDuplicateEntity()
	{
        if(m_Authoring && !m_Authoring->Require(EditorAction::EditScene))return;
		if (m_SceneState != SceneState::Edit)
			return;

        m_SceneHierarchyPanel.DuplicateSelected();
	}

}
