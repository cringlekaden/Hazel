#include "EditorLayer.h"
#include "Camera/InsetGeometry.h"
#include "Hazel/UI/RuntimeUI.h"
#include "Hazel/Renderer/Scene/EditorShot.h"
#include "Hazel/ImGui/ImGuiLayer.h"
#include <ImGuizmo.h>
#include <chrono>
#include <deque>
#include "Authoring/AuthoringPanel.h"
#include "Authoring/StructuralCommand.h"
#include "Hazel/Core/Input.h"
#include "Hazel/Renderer/Resources/Framebuffer.h"
#include <glm/gtc/quaternion.hpp>

namespace Hazel
{
void EditorLayer::ExitCamera()
{
    if (!m_PreviewID) return;
    m_Navigation.Cancel();
    m_LastShot = {};
    if (Input::IsPointerCaptured()) Input::SetPointerCaptured(false);
    if (m_BeforePilot) {
        m_NavigationCamera = *m_BeforePilot;
        m_CameraSpeed = m_PrePilotSpeed;
    }
    m_BeforePilot.reset();
    m_PreviewID = 0;
    m_PickingFocus = false;
    m_ShotView.reset();
    m_ShotHint.clear();
    m_Framebuffer->ResetEditorReadback();
    if (m_OutputComposition) m_OutputComposition->ResetEditorReadback();
}

void EditorLayer::InspectCamera(uint64_t id, bool pilot)
{
    auto entity = m_EditorScene->GetEntityByUUID(id);
    if (!entity || !entity.HasComponent<CameraComponent>()) return;
    ExitCamera();
    m_Navigation.Cancel();
    m_PreviewID = id;
    m_ShotView = CreateScope<SceneRenderView>();
    m_Framebuffer->ResetEditorReadback();
    if (m_OutputComposition) m_OutputComposition->ResetEditorReadback();
    if (!pilot) return;
    auto world = m_EditorScene->GetWorldTransform(entity);
    auto& lens = entity.GetComponent<CameraComponent>().Camera;
    if (lens.GetProjectionType() != SceneCamera::ProjectionType::Perspective ||
        !PhysicsWorld3D::IsRigid(world)) {
        m_ShotHint = "Pilot needs a perspective camera with unit world scale.";
        return;
    }
    m_PrePilotSpeed = m_CameraSpeed;
    m_BeforePilot = m_NavigationCamera;
    m_NavigationCamera.SetNavigation(EditorNavigation::Orbit);
    m_NavigationCamera.SetFieldOfView(glm::degrees(lens.GetEffectivePerspectiveVerticalFOV()));
    m_NavigationCamera.RestoreWorldPose(glm::vec3(world[3]),glm::quat_cast(world));
    m_PilotStart = {m_NavigationCamera.GetViewMatrix(), world, m_EditorScene->GetIdentity(),
                    m_EditorScene->GetAuthoringLifetime(id),
                    m_EditorScene->GetAuthoringComponentVersion(id, typeid(CameraComponent))};
}

bool EditorLayer::WriteCamera(uint64_t id, float focus)
{
    if (!m_Authoring->Require(EditorAction::EditScene)) return false;
    try {
        if (m_BeforePilot && focus == 0) {
            auto target = m_EditorScene->GetEntityByUUID(id);
            if (id != m_PreviewID || !target || !target.HasComponent<CameraComponent>() ||
                m_EditorScene->GetIdentity() != m_PilotStart.Scene ||
                m_EditorScene->GetAuthoringLifetime(id) != m_PilotStart.Lifetime ||
                m_EditorScene->GetAuthoringComponentVersion(id, typeid(CameraComponent)) != m_PilotStart.Component ||
                target.GetComponent<CameraComponent>().Camera.GetProjectionType() != SceneCamera::ProjectionType::Perspective ||
                m_EditorScene->GetWorldTransform(target) != m_PilotStart.World)
                return ActionFailed("Camera or parent changed during Pilot. Restore the original pose or cancel the draft.");

            // Compare in the same navigation representation, before any matrix
            // inversion or Euler decomposition can rewrite signed zero or roll.
            if (m_NavigationCamera.GetViewMatrix() == m_PilotStart.View)
                return true;
        }
        auto selected = m_SceneHierarchyPanel.GetSelectedEntity();
        uint64_t before = selected ? uint64_t(selected.GetUUID()) : 0;
        auto stage = Scene::CopyForAuthoring(m_EditorScene);
        auto camera = id ? stage->GetEntityByUUID(id) : stage->CreateEntity("Shot");
        if (!id) {
            const bool primary = stage->GetAllEntitiesWith<CameraComponent>().empty();
            auto& component = camera.AddComponent<CameraComponent>();
            component.Primary = primary;
            if (m_NavigationCamera.Navigation() == EditorNavigation::Planar)
                component.Camera.SetOrthographic(m_NavigationCamera.PlanarSize(),.1f,1000.f);
            else
                component.Camera.SetPerspective(glm::radians(m_NavigationCamera.FieldOfView()),.1f,1000.f);
        }
        if (!camera || !camera.HasComponent<CameraComponent>()) return false;
        auto& component = camera.GetComponent<CameraComponent>();
        if (focus > 0) {
            if (component.DepthOfField.TrackedSubject) return false;
            auto physical = component.Camera.GetPhysicalCamera().value_or(PhysicalCamera{});
            physical.FocusDistance = focus;
            component.Camera.SetPhysicalCamera(physical);
        } else {
            stage->SetWorldTransform(camera,glm::inverse(m_NavigationCamera.GetViewMatrix()));
        }
        auto after = id ? before : uint64_t(camera.GetUUID());
        auto command = CreateScope<StructuralCommand>(m_EditorScene,stage,
            focus > 0 ? "Pick focus" : id ? "Align camera" : "Create camera from view",before,after);
        if (!command->Changed()) return true;
        auto& history = m_Authoring->SceneHistory();
        if (!history.Execute(*m_EditorScene,std::move(command))) return ActionFailed(history.Diagnostic());
        m_SceneHierarchyPanel.SetSelectedEntity(m_EditorScene->GetEntityByUUID(after));
        return true;
    } catch (const std::exception& ex) { return ActionFailed(ex.what()); }
}

void EditorLayer::CameraMenu()
{
    auto selected = m_SceneHierarchyPanel.GetSelectedEntity();
    if (!m_PreviewID) {
        if (ImGui::Button("Create camera from view") && WriteCamera(0)) {
            ImGui::CloseCurrentPopup();
            return;
        }
        if (selected && selected.HasComponent<CameraComponent>()) {
            if (ImGui::Button("Preview selected camera")) {
                InspectCamera(selected.GetUUID(),false);
                ImGui::CloseCurrentPopup();
                return;
            }
            if (ImGui::Button("Align selected camera to view")) WriteCamera(selected.GetUUID());
            ImGui::TextWrapped("Align moves the camera. Its lens and exposure stay unchanged.");
        }
    }
    auto preview = m_EditorScene->GetEntityByUUID(m_PreviewID);
    if (!m_BeforePilot) {
        ImGui::TextDisabled("Scene camera preview");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##shot",preview ? preview.GetName().c_str() : "Editor view")) {
            if (ImGui::Selectable("Editor view",!preview)) ExitCamera();
            for (auto handle : m_EditorScene->GetAllEntitiesWith<CameraComponent>()) {
                Entity camera{handle,m_EditorScene.get()};
                ImGui::PushID(int(handle));
                if (ImGui::Selectable(camera.GetName().c_str(),camera == preview))
                    InspectCamera(camera.GetUUID(),false);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    preview = m_EditorScene->GetEntityByUUID(m_PreviewID);
    if (preview && preview.HasComponent<CameraComponent>()) {
        const auto& settings = preview.GetComponent<CameraComponent>();
        if (m_BeforePilot) {
            if (ImGui::Button("Apply and exit pilot") && WriteCamera(m_PreviewID)) ExitCamera();
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ExitCamera();
            ImGui::TextWrapped("Hold right mouse and move with WASD. Escape discards the move.");
        } else {
            if (ImGui::Button("Exit preview")) ExitCamera();
            if (m_PreviewID && settings.Camera.GetProjectionType()==SceneCamera::ProjectionType::Perspective) {
                ImGui::SameLine();
                if (ImGui::Button("Pilot")) { InspectCamera(m_PreviewID,true); ImGui::CloseCurrentPopup(); }
                if (settings.DepthOfField.TrackedSubject)
                    ImGui::TextWrapped("Clear tracked focus in Properties to pick a distance.");
                else if (settings.LensEffects.Distortion != 0)
                    ImGui::TextWrapped("Turn off distortion to pick focus.");
                else if (ImGui::Button("Pick focus")) {
                    m_PickingFocus = true;
                    m_Framebuffer->ResetEditorReadback();
                    if (m_OutputComposition) m_OutputComposition->ResetEditorReadback();
                    ImGui::CloseCurrentPopup();
                }
                if (!settings.DepthOfField.Enabled || !m_EditorScene->Presentation().SceneReferred)
                    ImGui::TextWrapped("For raster blur enable Depth of field in a scene-referred view. For stills choose Thin lens in Render Studio.");
            }
        }
    }
    ImGui::Checkbox("Rule of thirds", &m_Thirds);
    ImGui::Separator();
}

struct EditorLayer::Inset
{
    // Keep the armed image and exact ticket independently of subsequent
    // encodes. A mouse-down must not pick a newer offer awaiting display.
    struct Frame
    {
        Ref<Framebuffer> Encoded;
        Ref<EditorPresentation> Presentation;
        Ref<const FramebufferReadback> Ticket;
        SceneCameraView Shot;
        ViewResolution Layout;
        ViewSurface Gate;
        InsetGeometry Geometry;
        uint64_t Selection = 0, Epoch = 0, Scene = 0;
        ImGuiID Host = 0;
    };

    Inset(const Ref<Scene>& scene, uint64_t id, uint64_t selection)
        : Owner(scene), ID(id), Lifetime(scene->GetAuthoringLifetime(id)),
          Component(scene->GetAuthoringComponentVersion(id,typeid(CameraComponent))),
          Selection(selection), Overlay(*scene) {}

    Ref<Scene> Owner;
    uint64_t ID, Lifetime, Component, Selection;
    RuntimeUI Overlay;
    InsetGeometry Geometry;
    ImGuiID Host = 0;
    SceneRenderView View;
    EditorShotState State;
    Ref<Framebuffer> Surface, Composition, Spare;
    InsetSchedule Schedule;
    Ref<Frame> Latest, Displayed;
    std::deque<Ref<Frame>> Offered;
    Ref<Frame> Visible() const
    {
        uint64_t newest = 0;
        Ref<Frame> result;
        for (const auto& frame : Offered) {
            const auto serial = frame->Presentation->Serial.load();
            if (serial > newest) {
                newest = serial;
                result = frame;
            }
        }
        return result;
    }
    std::optional<InsetPoint> Click;
    std::string Message;
    bool Armed = false;

    bool Matches(const Ref<Scene>& scene, const SceneHierarchyPanel& panel) const
    {
        auto selected = panel.GetSelectedEntity();
        return scene == Owner && Selection == panel.SelectionGeneration() && selected &&
            selected.BelongsTo(scene.get()) && selected.GetUUID()==ID && selected.HasComponent<CameraComponent>() &&
            Lifetime==scene->GetAuthoringLifetime(ID) &&
            Component==scene->GetAuthoringComponentVersion(ID,typeid(CameraComponent));
    }
    void Cancel(const char* status)
    {
        Click.reset();
        Armed=false;
        Offered.clear();
        Message=status;
        if (Latest) Latest->Ticket.reset();
        if (Displayed) Displayed->Ticket.reset();
    }
    bool CanRead(const Frame& frame) const
    {
        if (!frame.Ticket || !frame.Encoded->GetEditorTexture().Handle ||
            Selection!=frame.Selection || Owner->RenderEpoch()!=frame.Scene ||
            Owner->PickingEpoch()!=frame.Epoch || !(Geometry==frame.Geometry) || Host!=frame.Host)
            return false;
        const auto& lens=Owner->GetEntityByUUID(ID).GetComponent<CameraComponent>();
        auto current=lens.Camera;
        if (!lens.FixedAspectRatio) current.SetViewportSize(frame.Gate.Extent.x,frame.Gate.Extent.y);
        return !lens.DepthOfField.TrackedSubject && lens.LensEffects.Distortion==0 &&
               lens.Camera.GetPhysicalCamera()==frame.Shot.Physical &&
               lens.Camera.GetProjectionType()==SceneCamera::ProjectionType::Perspective &&
               current.GetProjection()==frame.Shot.Projection;
    }
};

void EditorLayer::RetireInset()
{
    if (m_Inset && m_Inset->Armed)
        m_InsetHint="Focus cancelled";
    m_Inset.reset();
}

bool EditorLayer::ArmInsetFocus(Entity camera)
{
    if (!m_Inset || !m_Inset->Matches(m_EditorScene,m_SceneHierarchyPanel) ||
        camera.GetUUID()!=m_Inset->ID) return false;
    m_Inset->Cancel("");
    m_Inset->Armed=true;
    return true;
}

void EditorLayer::UpdateInset(Timestep dt)
{
    if (!m_Inset || !m_InsetVisible || m_PreviewID || m_GameView ||
        m_ActiveScene!=m_EditorScene || !m_Inset->Matches(m_EditorScene,m_SceneHierarchyPanel)) {
        RetireInset();
        return;
    }
    auto& s = *m_Inset;
    auto root = m_ActiveScene->PublishedRenderScene();
    if (!root || !s.Geometry.Valid()) {
        RetireInset();
        return;
    }
    const auto prior = RenderCommand::GetRasterState();
    try {
        if (s.Click) {
            (s.Composition ? s.Composition : s.Surface)->Poll();
            if (s.Displayed && s.CanRead(*s.Displayed)) return;
            s.Cancel("Focus cancelled");
        }
        const auto size = s.Geometry.Pixels;
        const auto internal = SceneRenderExtent(size,root->Presentation.RenderScalePercent);
        auto shot = m_ActiveScene->EvaluateShot(s.ID,m_Framebuffer->PresentationResolution().Output);
        shot.Output = ViewSurface::Full(size);
        if (!InsetFocusEligible(shot) && s.Armed) s.Cancel("Focus unavailable");
        if (m_PathActive) m_ActiveScene->PrepareSprites();
        if (s.Latest && (!s.Latest->Encoded->GetEditorTexture().Handle ||
            (s.Latest->Ticket && s.Latest->Ticket->Completed && !s.Latest->Ticket->Error.empty()))) {
            // A dropped producer cannot seed the next shot or authorize a pick.
            s.View.Reset();
            s.State={};
            s.Schedule={};
            s.Offered.clear();
            s.Latest.reset();
            s.Displayed.reset();
            s.Message="Updating shot";
        }
        const auto reason = s.State.UpdateReason(*m_ActiveScene,root,shot,s.Overlay);
        const bool reusable = s.Latest && s.Latest->Geometry==s.Geometry && s.Latest->Host==s.Host &&
            s.Latest->Encoded->GetEditorTexture().Handle && (!s.Armed || s.CanRead(*s.Latest));
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        if (!s.Schedule.Due(std::chrono::duration<double>(now).count(),dt.GetSeconds(),reason,reusable)) return;
        dt = s.Schedule.ConsumeSeconds();
        if (!s.Surface || s.Surface->PresentationResolution().Output.Allocation!=size ||
            s.Surface->GetSpecification().Width!=internal.x || s.Surface->GetSpecification().Height!=internal.y) {
            s.View.Reset();
            FramebufferSpecification spec;
            spec.Width=internal.x; spec.Height=internal.y;
            spec.Attachments={FramebufferTextureFormat::RGBA16F,FramebufferTextureFormat::RED_INTEGER,FramebufferTextureFormat::Depth};
            s.Surface = Framebuffer::CreateEditor(spec);
            s.Surface->ConfigureSceneReconstruction();
            s.Surface->SetOutputSize(size);
            s.Composition.reset();
        }
        auto frame=CreateRef<Inset::Frame>();
        FramebufferSpecification spec;
        spec.Width=size.x; spec.Height=size.y;
        spec.Attachments={FramebufferTextureFormat::RGBA8};
        // Rebind only a previous host wrapper. Metal keeps the generation
        // leased by every pending reader, including detached ImGui hosts.
        auto encoded = std::move(s.Spare);
        if (!encoded || encoded->GetSpecification().Width != size.x ||
            encoded->GetSpecification().Height != size.y)
            encoded = Framebuffer::CreateEditor(spec);
        s.Surface->Bind();
        s.Surface->ClearEditor(root->Presentation.Background);
        s.Surface->ClearAttachment(1,-1);
        m_ActiveScene->ProjectEditorShot(root,shot,s.View,s.Surface,dt,s.Overlay);
        auto composed = s.Surface;
        if (s.Surface->NeedsOutputComposition()) {
            composed=s.Surface->BeginOutputComposition(s.Composition);
            s.Overlay.Draw();
        } else s.Composition.reset();
        composed->Unbind();
        composed->RequestFocusDepth(s.Armed);
        composed->EncodeOutput(encoded,s.Armed);
        if (s.Armed) {
            frame->Ticket=composed->EditorReadbackTicket();
            frame->Presentation=CreateRef<EditorPresentation>();
        }
        frame->Encoded=std::move(encoded);
        frame->Geometry=s.Geometry;
        frame->Host=s.Host;
        frame->Layout=composed->PresentationResolution();
        frame->Gate=m_Framebuffer->PresentationResolution().Output;
        frame->Shot=shot;
        frame->Selection=s.Selection;
        frame->Scene=m_EditorScene->RenderEpoch();
        frame->Epoch=m_EditorScene->PickingEpoch();
        s.State.Accept(*m_ActiveScene,root,shot,s.View,dt);
        if (s.Latest && !s.Latest->Presentation) s.Spare=s.Latest->Encoded;
        s.Latest=std::move(frame);
        if (s.Message=="Preview unavailable" || s.Message=="Updating shot") s.Message.clear();
    } catch (const std::exception& error) {
        Renderer2D::CancelScene();
        if (s.Composition) s.Composition->Cancel();
        if (s.Surface) s.Surface->Cancel();
        s.View.Reset();
        s.State={};
        s.Spare.reset();
        s.Schedule={};
        s.Surface.reset();
        s.Composition.reset();
        s.Latest.reset();
        s.Displayed.reset();
        s.Click.reset();
        s.Offered.clear();
        if (s.Message!="Preview unavailable") HZ_CORE_WARN("Camera preview: {}",error.what());
        s.Message="Preview unavailable";
    }
    RenderCommand::SetRasterState(prior);
}

void EditorLayer::InsetInput()
{
    auto selected = m_SceneHierarchyPanel.GetSelectedEntity();
    if (!m_InsetVisible || m_PreviewID || m_PresentationViewport || !selected ||
        !selected.HasComponent<CameraComponent>() || !selected.BelongsTo(m_EditorScene.get())) {
        RetireInset();
        return;
    }
    if (!m_Inset || !m_Inset->Matches(m_EditorScene,m_SceneHierarchyPanel)) {
        RetireInset();
        m_Inset=CreateRef<Inset>(m_EditorScene,selected.GetUUID(),m_SceneHierarchyPanel.SelectionGeneration());
        m_Inset->Message=std::exchange(m_InsetHint,{});
    }
    auto& s=*m_Inset;
    const auto& camera=selected.GetComponent<CameraComponent>();
    auto lens=camera.Camera;
    const auto gate=m_Framebuffer->PresentationResolution().Output;
    if (!camera.FixedAspectRatio && gate.Fits()) lens.SetViewportSize(gate.Extent.x,gate.Extent.y);
    s.Geometry=InsetGeometry::Selected(m_ViewportBounds[0],m_ViewportSize,lens.GetAspectRatio(),m_ViewportPixelScale);
    s.Host=ImGui::GetWindowViewport()->ID;
    const auto& g=s.Geometry;
    if (!g.Valid()) { RetireInset(); return; }
    if (s.Armed && ImGui::IsKeyPressed(ImGuiKey_Escape,false) && !ImGui::GetIO().WantTextInput)
        s.Cancel("Focus cancelled");
    if (RenderCommand::Backend().ViewportSuspended()) {
        if (s.Armed) s.Cancel("Focus cancelled");
        return;
    }
    if (m_Navigation.Active() || ImGuizmo::IsUsing()) return;
    const auto mouse=ImGui::GetMousePos();
    const auto end=g.BoxMin+g.BoxSize;
    // Block new picks on the obscured viewport, including the bars and
    // title. A gesture started outside the inset keeps capture above.
    const bool over = mouse.x>=g.StripMin.x && mouse.x<end.x &&
                      mouse.y>=g.StripMin.y && mouse.y<end.y;
    const bool image=s.Armed && mouse.x>=g.ImageMin.x && mouse.x<g.ImageMin.x+g.ImageSize.x &&
        mouse.y>=g.ImageMin.y && mouse.y<g.ImageMin.y+g.ImageSize.y;
    if (ImGui::IsWindowHovered() && over) {
        m_InsetControl=true;
        m_ViewportHovered=false;
        if (image && !s.Click && ImGui::IsMouseClicked(0)) {
            auto visible=s.Visible();
            if (visible && s.CanRead(*visible)) {
                s.Click=g.Map({mouse.x,mouse.y},visible->Layout);
                if (s.Click) s.Displayed=std::move(visible);
            }
        }
    }
    if (!s.Click) return;
    if (!s.Displayed || !s.CanRead(*s.Displayed)) {
        s.Cancel("Focus cancelled");
        return;
    }
    const auto& frame=*s.Displayed;
    if (!frame.Ticket->Completed) return;
    if (!frame.Ticket->Error.empty()) {
        s.Click.reset();
        s.Offered.clear();
        s.Displayed.reset();
        s.Latest.reset();
        return;
    }
    const auto distance=InsetFocusDistance(*s.Click,frame.Shot,*frame.Ticket,frame.Selection,s.Selection);
    s.Cancel("Focus unchanged");
    if (distance && WriteCamera(s.ID,*distance)) s.Message="Focus set";
}

void EditorLayer::DrawInset()
{
    if (!m_Inset->Matches(m_EditorScene,m_SceneHierarchyPanel) || m_PreviewID) {
        RetireInset();
        return;
    }
    auto& s=*m_Inset;
    const auto& g=s.Geometry;
    auto pos=[](glm::vec2 v){return ImVec2(v.x,v.y);};
    auto* draw=ImGui::GetWindowDrawList();
    const auto end=g.BoxMin+g.BoxSize;
    draw->AddRectFilled(pos(g.StripMin),pos(end),IM_COL32(16,20,22,255),5);
    const bool paused=RenderCommand::Backend().ViewportSuspended();
    auto frame=s.Click?s.Displayed:s.Latest;
    auto image=frame ? frame->Encoded->GetEditorTexture() : EditorTexture{};
    const bool current=frame && frame->Geometry==g && frame->Host==s.Host && image.Handle && !paused;
    if (current) {
        const auto& output=frame->Layout.Output;
        auto uv0=glm::vec2(output.Origin)/glm::vec2(output.Allocation);
        auto uv1=glm::vec2(output.Origin+output.Extent)/glm::vec2(output.Allocation);
        if (image.FlipY) { uv0.y=1-uv0.y; uv1.y=1-uv1.y; }
        if (s.Armed && frame->Presentation) {
            image.Presentation=frame->Presentation;
            if (s.Offered.empty() || s.Offered.back()!=frame) {
                // Bound CPU depth copies even if callbacks are delayed. Refuse
                // the click if the visible image has already aged out.
                if (s.Offered.size() == 6) s.Offered.pop_front();
                s.Offered.push_back(frame);
            }
        }
        draw->AddImage(ImGuiLayer::Texture(image),pos(g.ImageMin),pos(g.ImageMin+g.ImageSize),pos(uv0),pos(uv1));
        s.Displayed=frame;
    } else s.Displayed.reset();
    const auto visible=s.Armed?s.Visible():nullptr;
    const char* status=paused ? "Shot paused · render in progress" :
        !current ? (s.Message.empty()?"Updating shot":s.Message.c_str()) :
        s.Armed ? (!s.Click && visible && s.CanRead(*visible)?"Pick a surface · Esc cancels":"Updating shot") :
        !s.Message.empty()?s.Message.c_str():m_PathEnabled?"Raster preview":"";
    const auto saved=ImGui::GetCursorScreenPos();
    auto entity=m_EditorScene->GetEntityByUUID(s.ID);
    float right=end.x-5;
    ImGui::PushID(&s);
    const bool rigid=PhysicsWorld3D::IsRigid(m_EditorScene->GetWorldTransform(entity));
    if (current && !frame->Shot.Orthographic && !m_PathEnabled) {
        right-=60;
        ImGui::SetCursorScreenPos({right,g.StripMin.y+4});
        ImGui::BeginDisabled(!rigid || m_Navigation.Active() || ImGuizmo::IsUsing());
        if (ImGui::Button("Pilot",{60,28})) InspectCamera(s.ID,true);
        ImGui::EndDisabled();
        if (!rigid && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Pilot needs unit world scale");
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(saved);
    draw->PushClipRect(pos(g.StripMin),{right-4,g.BoxMin.y},true);
    draw->AddText(pos(g.StripMin+glm::vec2(8,10)),IM_COL32_WHITE,entity.GetName().c_str());
    draw->PopClipRect();
    if (ImGui::IsWindowHovered() &&
        ImGui::IsMouseHoveringRect(pos(g.StripMin),{right-4,g.BoxMin.y}))
        ImGui::SetTooltip("Raster preview · up to 320 px. Use the camera menu for full detail.");
    if (*status) {
        draw->PushClipRect(pos(g.BoxMin),pos(end),true);
        draw->AddRectFilled(pos(g.BoxMin),pos(g.BoxMin+glm::vec2(ImGui::CalcTextSize(status).x+12,24)),IM_COL32(18,29,33,215));
        draw->AddText(pos(g.BoxMin+glm::vec2(6,4)),IM_COL32_WHITE,status);
        draw->PopClipRect();
    }
}

void EditorLayer::DrawCameraGate()
{
    auto* draw = ImGui::GetWindowDrawList();
    auto a = m_ViewportBounds[0], b = m_ViewportBounds[1];
    if (m_Thirds) for (int i : {1,2}) {
        auto p = a + m_ViewportSize * (float(i)/3);
        draw->AddLine({a.x,p.y},{b.x,p.y},IM_COL32(255,255,255,110));
        draw->AddLine({p.x,a.y},{p.x,b.y},IM_COL32(255,255,255,110));
    }
    if (!m_PreviewID) return;
    auto camera = m_EditorScene->GetEntityByUUID(m_PreviewID);
    if (!camera || !camera.HasComponent<CameraComponent>()) { ExitCamera(); return; }
    auto label = camera.GetName() + (m_BeforePilot ? " · Pilot draft" : " · Preview");
    if (m_PickingFocus) label += " · Click a surface";
    else if (!m_ShotHint.empty()) label += " · " + m_ShotHint;
    draw->AddRectFilled({a.x,a.y},{a.x+ImGui::CalcTextSize(label.c_str()).x+16,a.y+ImGui::GetFrameHeight()},IM_COL32(17,27,31,215));
    draw->AddText({a.x+8,a.y+3},IM_COL32(205,249,227,255),label.c_str());
    if (!m_PickingFocus || !m_ViewportHovered || !ImGui::IsMouseClicked(0)) return;
    PickCameraFocus(ViewportFramebufferPoint(ViewportMouse()));
}

void EditorLayer::PickCameraFocus(glm::vec2 pixel)
{
    m_PickingFocus = false;
    m_ShotHint = "No surface · focus unchanged";
    auto fb = m_OutputComposition ? m_OutputComposition : m_Framebuffer;
    auto layout = fb->PresentationResolution();
    auto point = layout.OutputToScene(pixel);
    if (!point || !m_PreviewID || m_BeforePilot || m_LastShot.PoseID != m_PreviewID || ViewportFramebufferExtent()!=m_LastShot.Output.Allocation) return;
    auto current = m_EditorScene->EvaluateShot(m_PreviewID,m_LastShot.Output);
    if (current.ViewProjection != m_LastShot.ViewProjection || current.LensEffects.Distortion != 0) return;
    const float z = fb->ReadFocusDepth(int(point->x),int(layout.Scene.Allocation.y)-1-int(point->y));
    if (!(z >= 0 && z < 1)) return;
    // Thin-lens focus is axial distance. A radial distance overfocuses off-axis picks.
    const auto ndc = 2.0 * (*point - glm::dvec2(layout.Scene.Origin)) / glm::dvec2(layout.Scene.Extent) - 1.0;
    auto eye = glm::inverse(glm::dmat4(current.Projection)) * glm::dvec4(ndc.x,-ndc.y,2.0*z-1,1);
    const float distance = float(-eye.z/eye.w);
    if (std::isfinite(distance) && distance > current.Physical.value_or(PhysicalCamera{}).FocalLengthMM*.001f &&
        WriteCamera(m_PreviewID,distance)) {
        char result[64];
        std::snprintf(result,sizeof(result),"Focus %.2f m",double(distance));
        m_ShotHint = result;
    }
}
}
