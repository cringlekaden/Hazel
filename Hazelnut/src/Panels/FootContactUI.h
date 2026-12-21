#pragma once

#include "Hazel/Animation/SkeletalGraph.h"
#include "Hazel/Scene/Entity.h"
#include <functional>
#include <imgui.h>

namespace Hazel
{
inline const char* FootStateLabel(Scene::FootState state)
{
    using State = Scene::FootState;
    switch (state)
    {
        case State::Unavailable: return "Awaiting a sample";
        case State::ZeroWeight: return "Weight is zero";
        case State::NoPhysics: return "Physics inactive";
        case State::NoController: return "Controller inactive";
        case State::Ungrounded: return "Off the ground";
        case State::InvalidScale: return "Invalid rig scale";
        case State::NoHit: return "No solid hit";
        case State::InvalidHit: return "Surface unavailable";
        case State::Steep: return "Surface too steep";
        case State::NotCollider: return "No Collider 3D";
        case State::Dynamic: return "Dynamic surface";
        case State::Swing: return "Swing";
        case State::Acquiring: return "Acquiring";
        case State::Planted: return "Planted";
        case State::Releasing: return "Releasing";
        case State::InvalidChain: return "Invalid joint transform";
        case State::SolveFailed: return "Leg solve failed";
    }
    return "Unavailable";
}

struct FootController
{
    Entity Actor;
    unsigned Levels = 0;
    bool EligibleLocation() const { return Actor && Levels<=1; }
};

// More distant ancestors are navigation targets only. The solver does not use them.
inline FootController FindFootController(Scene& scene, Entity rig)
{
    if (!rig.BelongsTo(&scene)) return {};
    for (unsigned levels=0; rig && scene.IsEntityValid(rig.GetUUID()); ++levels)
    {
        if (rig.HasComponent<CharacterControllerComponent>()) return {rig,levels};
        const auto parent=scene.GetRelationship(rig).Parent;
        if (!parent || !scene.IsEntityValid(parent)) break;
        rig=scene.GetEntityByUUID(parent);
    }
    return {};
}

inline void DrawFootContactStatus(Scene* scene, const Entity* rig, const SkeletalGraphPlayback* live,
                                  const Scene::CharacterMotion* motion, const std::function<void(uint64_t)>& reveal)
{
    using State = Scene::FootState;
    const bool play=scene && scene->IsRunning();
    if (!play) ImGui::TextWrapped("Pose only · Test contacts in Play");
    if (!scene || !rig || !rig->BelongsTo(scene) || !*rig || !scene->IsEntityValid(Entity(*rig).GetUUID()))
    {
        if (play) ImGui::TextWrapped("Select the bound skinned mesh.");
        return;
    }
    auto mesh=*rig;
    const auto id=mesh.GetUUID();
    const auto link=[&](const char* label, UUID entity) {
        if (reveal && scene->IsEntityValid(entity) && ImGui::SmallButton(label))
            reveal(uint64_t(entity));
    };
    if (play && !live)
    {
        ImGui::TextWrapped("No live graph · Check the actor binding.");
        return;
    }
    if (play && !scene->AnimationGraphError(id).empty() && ImGui::TreeNode("Last valid graph · Review error"))
    {
        ImGui::TextWrapped("%s",scene->AnimationGraphError(id).c_str());
        ImGui::TreePop();
    }
    if (play && !live->Graph().Feet)
    {
        ImGui::TextWrapped("No Foot Placement in the running graph.");
        return;
    }
    auto owner=FindFootController(*scene,mesh);
    if (!owner.EligibleLocation())
    {
        if (play) ImGui::TextWrapped("Both feet inactive");
        if (owner.Actor)
        {
            ImGui::TextWrapped("Controller is %u levels up. Use the mesh or its direct parent.",owner.Levels);
            link("Select controller",owner.Actor.GetUUID());
        }
        else
        {
            ImGui::TextWrapped("Add Character Controller to the mesh or its direct parent.");
            const auto parent=scene->GetRelationship(mesh).Parent;
            if (parent) link("Select parent",parent);
            else link("Select mesh",id);
        }
        return;
    }

    const auto actor=owner.Actor.GetUUID();
    if (!play || !motion)
    {
        const auto error=scene->GetPhysics3DDiagnostic(owner.Actor);
        if (!error.empty()) ImGui::TextWrapped("%s",error.c_str());
        else if (play) ImGui::TextWrapped("Controller unavailable · Check Character Controller.");
        else ImGui::TextWrapped("Controller on %s",owner.Levels ? "direct parent" : "mesh");
        link("Select controller",actor);
        return;
    }

    float pelvis=0;
    const auto* feet=scene->InspectFeet(id,pelvis);
    if (!feet || feet->front().State==State::Unavailable)
    {
        ImGui::TextWrapped("Waiting for the first foot sample.");
        return;
    }
    using Ground = CapsuleState3D::Support;
    const auto ground=motion->Ground;
    ImGui::TextWrapped("Controller · %s",ground==Ground::Grounded ? "Grounded" :
        ground==Ground::Airborne ? "Airborne" : ground==Ground::Steep ? "Steep ground" : "Unsupported");
    bool filter=false;
    for (size_t i=0;i<feet->size();++i)
    {
        const auto& foot=(*feet)[i];
        ImGui::PushID(int(i));
        ImGui::TextWrapped("%s · %s",i ? "Right" : "Left",FootStateLabel(foot.State));
        if (foot.HasSolution())
        {
            ImGui::TextWrapped("%.3g mm moved · %.3g weight",
                1000.f*glm::distance(foot.Solved[2],foot.Animated),foot.AppliedWeight);
            if (ImGui::TreeNode("Contact details"))
            {
                ImGui::TextWrapped("Plant factor %.3g",foot.Influence);
                ImGui::TextWrapped("Target shift %.3g mm",1000.f*glm::distance(foot.Target,foot.Animated));
                ImGui::TextWrapped("Residual %.3g mm",1000.f*foot.ContactError);
                ImGui::TextWrapped("Movement includes pelvis adjustment. A small correction can mean a good fit.");
                link("Select surface",foot.Support);
                ImGui::TreePop();
            }
        }
        else if (foot.State==State::NoHit) filter=true;
        else if (foot.State==State::Steep || foot.State==State::Dynamic || foot.State==State::NotCollider)
            link("Select surface",foot.Hit);
        ImGui::PopID();
    }
    if (filter)
    {
        ImGui::TextWrapped("Check probe height, solid colliders and collision filtering.");
        link("Select controller",actor);
    }
    else if (feet->front().State==State::InvalidScale)
    {
        ImGui::TextWrapped("Use positive uniform world scale without shear.");
        link("Select mesh",id);
    }
    else if (feet->front().State==State::Ungrounded)
    {
        if (ground!=Ground::Airborne) ImGui::TextWrapped("Check the floor slope and controller mask.");
        link("Select controller",actor);
    }
    else if (feet->front().State==State::NoController || feet->front().State==State::NoPhysics)
        link("Select controller",actor);
}

template<class Line>
inline void DrawFootOverlay(const std::array<Scene::FootContact,2>& feet, float, const Line& line)
{
    for (size_t i=0;i<feet.size();++i)
    {
        const auto& foot=feet[i];
        if (!foot.Sampled) continue;
        const auto color=foot.Planted && foot.HasSolution() ? IM_COL32(103,224,153,230) : IM_COL32(243,180,92,220);
        if (i==0) line(foot.QueryStart,foot.QueryEnd,color);
        else for (int dash=0;dash<11;dash+=2)
            line(glm::mix(foot.QueryStart,foot.QueryEnd,dash/11.f),
                 glm::mix(foot.QueryStart,foot.QueryEnd,(dash+1)/11.f),color);
        if (!foot.HasSolution()) continue;
        line(foot.Target,foot.Target+foot.Normal*.18f,color);
        line(foot.Solved[0],foot.Solved[1],color);
        line(foot.Solved[1],foot.Solved[2],color);
        line(foot.Animated,foot.Solved[2],IM_COL32_WHITE);
    }
}
}
