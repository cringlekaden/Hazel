#pragma once
#include "Hazel/Scene/Entity.h"
#include <imgui.h>
#include <string>

namespace Hazel::CharacterFollow
{
enum class Status
{
    Eligible, MissingPrimary, ConflictingPrimaries, CameraParent, CameraController, InvalidController,
    OtherRequester, Unregistered, RemovedActor, RemovedCamera, ChangedPrimary, Registered, Simulating, Following
};

struct Summary
{
    Status State = Status::Unregistered;
    UUID Actor{0}, Camera{0}, Blocker{0};
    uint64_t SweepTick = 0;
};

// Edit can only predict registration. During execution keep the actual retained
// binding, even if a lower ID has since appeared or the primary has changed.
inline Summary Inspect(Scene& scene, UUID selected)
{
    const bool live = scene.IsRunning() || scene.IsSimulating();
    auto primary = scene.GetPrimaryCameraEntity();
    auto observed = scene.GetCharacterFollow();
    auto actor = scene.GetEntityByUUID(selected);
    if (!actor || !actor.HasComponent<CharacterControllerComponent>())
        return {Status::RemovedActor, selected};
    if (live && observed.Actor)
    {
        auto registered = scene.GetEntityByUUID(observed.Actor);
        auto camera = scene.GetEntityByUUID(observed.Camera);
        Summary result{Status::Registered, observed.Actor, observed.Camera};
        if (!registered || !registered.HasComponent<CharacterControllerComponent>())
            result.State = Status::RemovedActor;
        else if (!camera || !camera.HasComponent<CameraComponent>())
            result.State = Status::RemovedCamera;
        else if (scene.GetRelationship(camera).Parent)
            result.State = Status::CameraParent;
        else if (!primary || primary.GetUUID() != observed.Camera)
            result.State = Status::ChangedPrimary;
        else if (!scene.GetPhysics3DDiagnostic(registered).empty())
            result.State = Status::InvalidController;
        else
        {
            if (selected != observed.Actor) result.State = Status::OtherRequester;
            else if (scene.IsSimulating()) result.State = Status::Simulating;
            else if (observed.PoseWritten) result.State = Status::Following;
            result.SweepTick = observed.SweepTick;
            result.Blocker = observed.Blocker;
        }
        return result;
    }
    if (!primary) return {Status::MissingPrimary, selected};
    const auto camera = primary.GetUUID();
    if (scene.GetRelationship(primary).Parent) return {Status::CameraParent, selected, camera};
    if (primary.HasComponent<CharacterControllerComponent>()) return {Status::CameraController, selected, camera};
    if (!scene.GetPhysics3DDiagnostic(actor).empty()) return {Status::InvalidController, selected, camera};
    if (live) return {Status::Unregistered, selected, camera};

    // A document with multiple primaries can yield a different first match in
    // a copy. Do not advertise a definite camera before the owner resolves it.
    for (auto handle : scene.GetAllEntitiesWith<CameraComponent>())
    {
        Entity candidate(handle, &scene);
        if (candidate != primary && candidate.GetComponent<CameraComponent>().Primary &&
            scene.IsEntityValid(candidate.GetUUID()))
            return {Status::ConflictingPrimaries, selected};
    }
    auto first = selected;
    for (auto handle : scene.GetAllEntitiesWith<CharacterControllerComponent>())
    {
        Entity candidate(handle, &scene);
        const auto id = candidate.GetUUID();
        if (id < first && scene.IsEntityValid(id) &&
            candidate.GetComponent<CharacterControllerComponent>().FollowWithPrimaryCamera &&
            scene.GetPhysics3DDiagnostic(candidate).empty())
            first = id;
    }
    return {first == selected ? Status::Eligible : Status::OtherRequester, first, camera};
}

inline const char* Reason(Status value, bool edit)
{
    switch (value)
    {
        case Status::Eligible: return "Eligible for follow";
        case Status::MissingPrimary: return "Choose a primary camera";
        case Status::ConflictingPrimaries: return "Choose one primary camera";
        case Status::CameraParent: return "Use an unparented primary";
        case Status::CameraController: return "Use a camera without a controller";
        case Status::InvalidController: return "Resolve controller setup";
        case Status::OtherRequester: return edit ? "Lower actor ID has priority" : "Another actor owns follow";
        case Status::Unregistered: return "No follow pair registered";
        case Status::RemovedActor: return "Follow actor removed";
        case Status::RemovedCamera: return "Follow camera removed";
        case Status::ChangedPrimary: return "Primary changed · restart to bind";
        case Status::Registered: return "Registered · waiting for pose";
        case Status::Simulating: return "Registered · camera moves in Play";
        case Status::Following: return "Following";
    }
    return "Unavailable";
}

inline std::string Label(Scene& scene, UUID id)
{
    auto entity = scene.GetEntityByUUID(id);
    return (entity ? entity.GetName() : std::string("Missing")) + " #" + std::to_string(uint64_t(id));
}

inline void Draw(Scene& scene, UUID selected)
{
    const auto summary = Inspect(scene, selected);
    const bool edit = !scene.IsRunning() && !scene.IsSimulating();
    const char* mode = edit ? "Setup" : scene.IsRunning() ? "Play" : "Simulate";
    // The rest of Properties is disabled in Play. This is read-only throughout.
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1.f);
    ImGui::TextWrapped("%s · %s", mode, Reason(summary.State, edit));
    ImGui::TextWrapped("Actor · %s", Label(scene, summary.Actor).c_str());
    if (summary.Camera) ImGui::TextWrapped("Camera · %s", Label(scene, summary.Camera).c_str());
    if (summary.SweepTick && summary.Blocker)
        ImGui::TextWrapped("Blocked by %s", Label(scene, summary.Blocker).c_str());
    else
        ImGui::TextWrapped("Obstruction · %s", summary.SweepTick ? "No hit reported" : "Unknown");
    ImGui::PopStyleVar();
}
}
