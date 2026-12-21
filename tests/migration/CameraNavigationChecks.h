#pragma once
#include "Camera/CameraGuide.h"
namespace Hazel
{
static void CameraGuideChecks()
{
    auto scene = CreateRef<Scene>();
    auto other = scene->CreateEntity("Other");
    other.AddComponent<CameraComponent>().Primary = false;
    auto parent = scene->CreateEntity("Pivot");
    auto view = scene->CreateEntity("View2");
    scene->Reparent(view, parent, TransformPolicy::KeepLocal);
    auto& pose = parent.GetComponent<TransformComponent>();
    pose.Translation = {21.35f, 6.4f, 9.77f};
    pose.Rotation = glm::radians(glm::vec3(-14.73f, 62.16f, 0));
    auto& component = view.AddComponent<CameraComponent>();
    auto& lens = component.Camera;
    lens.SetPerspective(glm::radians(18.9f), .01f, 1000);
    lens.SetViewportSize(4, 3); // Deliberately different from the preview's pixel gate.

    const auto gate = ViewSurface::Full({2020, 751});
    const auto selected = scene->EvaluateShot(view.GetUUID(), gate);
    const auto full = CameraGuideCorners(selected, true), frame = CameraGuideCorners(selected, false);
    Check(full && frame && lens.GetAspectRatio() == 4.f / 3, "Guide mutated the lens or lost a valid shot");
    NavigationCamera observer;
    observer.RestoreOrbit(pose.Translation, glm::radians(17.4f), glm::radians(-63.2f), 14);
    for (int i = 4; i < 8; ++i)
    {
        const auto z = [&](glm::vec3 point) { return -(observer.GetViewMatrix() * glm::vec4(point, 1)).z; };
        Check((z((*full)[i]) < 1000) == (i == 7) && z((*frame)[i]) < 20,
              "Observer should see only the full upper-right far corner, but all of the framing rectangle");
    }

    auto markers = [&](ViewSurface gate, float halfHeight, float aspect, float nearDepth, float farDepth) {
        const auto shot = scene->EvaluateShot(view.GetUUID(), gate);
        for (bool clips : {false, true})
        {
            auto corners = CameraGuideCorners(shot, clips);
            Check(bool(corners), "Guide missing for a valid shot");
            for (int i = 0; i < 8; ++i)
            {
                const float depth = i & 4 ? (clips ? farDepth : 4.f) : nearDepth;
                const float size = shot.Orthographic ? halfHeight : halfHeight * depth;
                const float x = i & 1 ? 1.f : -1.f, y = i & 2 ? 1.f : -1.f;
                const auto marker = pose.GetTransform() * glm::vec4(x * size * aspect, y * size, -depth, 1);
                Check(glm::distance(glm::vec3(marker), (*corners)[i]) < (depth >= 100 ? .001f : .00002f),
                      "Corner differs from independently placed marker");
                const auto clip = shot.ViewProjection * glm::vec4((*corners)[i], 1);
                Check(clip.w > 0 && glm::distance(glm::vec2(clip) / clip.w, glm::vec2(x, y)) < .004f &&
                          (!clips || std::abs(clip.z / clip.w - (i & 4 ? 1.f : -1.f)) < .002f),
                      "Guide does not project to the shot boundary");
                if (shot.Orthographic && i >= 4)
                    Check(glm::distance((*corners)[i] - (*corners)[i - 4], (*corners)[4] - (*corners)[0]) < .0001f,
                          "Orthographic guide edges diverged");
            }
        }
    };
    const float slope = std::tan(glm::radians(18.9f) / 2);
    markers(gate, slope, 2020.f / 751, .01f, 1000);
    component.FixedAspectRatio = true;
    markers(gate, slope, 4.f / 3, .01f, 1000);
    component.FixedAspectRatio = false;
    PhysicalCamera optics;
    optics.LensProjection = true;
    lens.SetPhysicalCamera(optics);
    markers(gate, (36.f / (2020.f / 751)) / 100, 2020.f / 751, .01f, 1000);
    markers(ViewSurface::Full({703, 1217}), .24f, 703.f / 1217, .01f, 1000);
    lens.SetOrthographic(5, -1, 80);
    markers(gate, 2.5f, 2020.f / 751, -1, 80);
    auto rejected = selected;
    rejected.View = glm::mat4(0);
    Check(!CameraGuideCorners(rejected, false), "Singular pose produced a drawable camera guide");
    std::cout << "PASS: selected camera guide, parent, lens, gates, orthographic, observer far clipping\n";
}

static void CameraNavigationChecks()
{
    CameraGuideChecks();
    NavigationCamera camera(45, 2, .1f, 1000);
    camera.SetViewportSize(800, 400);
    ViewportNavigation route;
    NavigationInput input;
    input.OverImage = true;
    input.Alt = true;
    input.Left = true;
    route.Update(camera, input, 1.f / 60);
    auto initial = camera.GetPosition();
    for (int i = 1; i <= 400; ++i)
    {
        input.Pointer.x = i * 2.f;
        input.OverImage = i < 20;
        route.Update(camera, input, 1.f / 60);
    }
    Check(route.Active() && camera.GetYaw() > glm::radians(180.f),
          "Uninterrupted orbit stalled outside image or below 90 degrees");
    input.Left = false;
    route.Update(camera, input, 0);
    Check(!route.Active(), "Orbit failed to release");
    input.Space = true;
    input.Alt = false;
    input.Left = true;
    input.OverImage = true;
    route.Update(camera, input, 0);
    auto yaw = camera.GetYaw();
    input.Pointer.x += 100;
    route.Update(camera, input, 0);
    Check(camera.GetYaw() > yaw + .49f, "Space-drag alternate orbit failed");
    input.Focused = false;
    route.Update(camera, input, 0);
    Check(!route.Active(), "Focus loss retained camera ownership");
    input.Focused = true;
    input.Pointer.x += 10000;
    route.Update(camera, input, 0);
    Check(!route.Active(), "Focus return resumed a held gesture");
    input.Left = false;
    route.Update(camera, input, 0);
    input.Left = true;
    route.Update(camera, input, 0);
    Check(camera.GetYaw() < yaw + 1, "Re-entry pointer jumped");
    input.Blocked = true;
    route.Update(camera, input, 0);
    Check(!route.Active(), "Widget acquired input without camera release");
    NavigationCamera boosted;
    ViewportNavigation boostRoute;
    NavigationInput boost;
    boost.Right = true;
    boost.Shift = true;
    boost.OverImage = true;
    boost.Movement = {0, 0, 1};
    auto eye = boosted.GetPosition();
    boostRoute.Update(boosted, boost, 1);
    Check(boostRoute.Current() == ViewportNavigation::Gesture::Fly &&
              std::abs(glm::length(boosted.GetPosition() - eye) - 15.f) < .0001f,
          "Shift held before RMB must boost fly, not start pan");
    PerspectiveCameraController restored;
    restored.Pitch = 2;
    auto restoredEye = restored.Position();
    restored.Orbit({0, 0});
    Check(glm::length(restored.Position() - restoredEye) < .0001f,
          "Restored workspace pose snapped on gesture entry");
    auto rolled = glm::quat(glm::vec3(.2f, .4f, .3f));
    restored.SetPose({1, 2, 3}, rolled);
    Check(std::abs(glm::dot(rolled, restored.Orientation())) > .99999f &&
              glm::length(restored.Position() - glm::vec3(1, 2, 3)) < .0001f,
          "Authored camera roll/eye lost on inspection entry");
    PerspectiveCameraController a, b;
    a.SetPose({1, 2, 3}, glm::quat(1, 0, 0, 0));
    b = a;
    for (int i = 0; i < 60; ++i)
        a.Fly({0, 0}, {0, 0, 1}, 1.f / 60, 3);
    for (int i = 0; i < 120; ++i)
        b.Fly({0, 0}, {0, 0, 1}, 1.f / 120, 3);
    Check(glm::length(a.Position() - b.Position()) < .0001f, "Fly speed depends on frame rate");
    PerspectiveCameraController slow, fast;
    for (int i = 0; i < 60; ++i)
        slow.Orbit({2, 0});
    for (int i = 0; i < 120; ++i)
        fast.Orbit({1, 0});
    Check(std::abs(slow.Yaw - fast.Yaw) < .0001f, "Mouse sensitivity depends on frame subdivision");
    auto position = a.Position();
    a.Fly({80, 0}, {0, 0, 0}, 0, 3);
    Check(glm::length(position - a.Position()) < .0001f, "Entering look moved the eye/pivot");
    auto planar = camera.PlanarFocus();
    camera.SetNavigation(EditorNavigation::Planar);
    camera.Pan({20, 10});
    camera.Scroll(1);
    auto saved = camera.PlanarFocus();
    camera.SetNavigation(EditorNavigation::Orbit);
    camera.SetNavigation(EditorNavigation::Planar);
    Check(saved == camera.PlanarFocus() && saved != planar,
          "Navigation switch lost independent planar pose");
    camera.FrameBounds({1, 2, 3}, {1, 2, 3});
    Check(std::isfinite(camera.GetViewProjection()[0][0]),
          "Degenerate bounds made projection invalid");
    std::cout
        << "PASS: uninterrupted 229-degree orbit, outside-image retention, Space alternate, focus "
           "cancellation/re-entry, frame-rate independent fly and separate planar pose\n";
}

} // namespace Hazel
