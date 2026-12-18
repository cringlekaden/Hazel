#include "EditorLayer.h"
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
    if (m_BeforePilot) m_NavigationCamera = *m_BeforePilot;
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
    m_BeforePilot = m_NavigationCamera;
    m_NavigationCamera.SetNavigation(EditorNavigation::Orbit);
    m_NavigationCamera.SetFieldOfView(glm::degrees(lens.GetEffectivePerspectiveVerticalFOV()));
    m_NavigationCamera.RestoreWorldPose(glm::vec3(world[3]),glm::quat_cast(world));
}

bool EditorLayer::WriteCamera(uint64_t id, float focus)
{
    if (!m_Authoring->Require(EditorAction::EditScene)) return false;
    try {
        auto selected = m_SceneHierarchyPanel.GetSelectedEntity();
        uint64_t before = selected ? uint64_t(selected.GetUUID()) : 0;
        auto stage = Scene::CopyForAuthoring(m_EditorScene);
        auto camera = id ? stage->GetEntityByUUID(id) : stage->CreateEntity("Shot");
        if (!id) {
            const bool primary = !stage->GetPrimaryCameraEntity();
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
