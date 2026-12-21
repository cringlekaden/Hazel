#pragma once

#include "Panels/FootContactUI.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Scene/RuntimeSession.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace Hazel
{
// Invoke while stopped with the saved six-take Mannequin binding. These scriptless
// controls use the accepted mesh and graph, never the source world's bodies.
inline void FootContactChecks(const Ref<Scene>& source, UUID visual, const std::string& weight="Feet",
                              const std::function<uint64_t()>& rayCount={})
{
    using State=Scene::FootState;
    using Pair=std::array<Scene::FootContact,2>;
    const auto check=[](bool ok,const char* detail) { if (!ok) throw std::runtime_error(detail); };
    check(source && !source->IsRunning() && !source->IsSimulating() && source->IsEntityValid(visual),"Need stopped rig");
    const auto binding=source->GetEntityByUUID(visual).GetComponent<MeshRendererComponent>();
    const auto mesh=source->GetAssets()->Mesh(binding.Mesh).Accepted;
    check(mesh && !binding.SkeletalGraph.empty(),"Need accepted mesh and bound graph");
    enum Case { Self, Parent, Distant, Missing, Scale, Filtered, Dynamic, Steep, Swing, Jump, Platform, Step };
    struct Sample
    {
        Pair Feet;
        std::array<glm::vec3,2> End{};
        std::vector<glm::mat4> World;
        std::vector<unsigned> Queries;
        uint64_t Rays=0;
        unsigned Lines=0;
        bool OffGround=false, Landed=false, Carried=false, Swinging=false, Releasing=false;
    };
    const auto run=[&](Case test, float input=1.f, bool overlay=false)
    {
        auto setup=CreateRef<Scene>();
        setup->SetAssets(source->GetAssets());
        setup->Presentation().SceneReferred=true;
        auto box=[&](UUID id,glm::vec3 center,glm::vec3 size)->StaticCollider3DComponent& {
            auto entity=setup->CreateEntityWithUUID(id,"Support");
            entity.GetComponent<TransformComponent>().Translation=center;
            auto& collider=entity.AddComponent<StaticCollider3DComponent>();
            collider.HalfExtents=size;
            return collider;
        };
        // Separate the capsule's static pedestal from the probe surface. A
        // rejected foot ray now cannot also remove the actor's support.
        const bool separate=test==Filtered || test==Dynamic || test==Steep || test==Step;
        auto& floor=box(1,{0,-.1f,0},{separate ? .65f : 3.f,.1f,2});
        if (test==Platform)
        {
            floor.Motion=BodyMotion3D::Kinematic;
            floor.Translation={{.15f,0,0},60};
        }
        if (separate)
        {
            if (test==Steep)
            {
                box(2,{2.19f,-.08f,0},{.6f,.04f,1});
                setup->GetEntityByUUID(2).GetComponent<TransformComponent>().Rotation.z=glm::radians(60.f);
            }
            else
            {
                auto& pad=box(2,{2,-.1f,0},{.75f,.1f,1});
                if (test==Filtered) pad.Category=CategoryBit(BodyCategory3D::Dynamic);
                if (test==Dynamic) { pad.Motion=BodyMotion3D::Dynamic; pad.GravityFactor=0; }
                if (test==Step) box(3,{2.2f,.04f,0},{.18f,.04f,1});
            }
        }
        auto rig=setup->CreateEntityWithUUID(4,"Skin");
        rig.AddComponent<MeshRendererComponent>(binding);
        if (test==Scale) rig.GetComponent<TransformComponent>().Scale.x=1.5f;
        if (separate) rig.GetComponent<TransformComponent>().Translation.x=2;
        auto actor=test==Self ? rig : setup->CreateEntityWithUUID(5,"Actor");
        if (test!=Missing)
        {
            auto& controller=actor.AddComponent<CharacterControllerComponent>();
            if (test==Filtered) controller.Mask=CategoryBit(BodyCategory3D::Static);
        }
        if (test!=Self)
        {
            auto parent=actor;
            if (test==Distant)
            {
                parent=setup->CreateEntityWithUUID(6,"Spacer");
                setup->Reparent(parent,actor,TransformPolicy::KeepLocal);
            }
            setup->Reparent(rig,parent,TransformPolicy::KeepLocal);
        }
        auto location=FindFootController(*setup,rig);
        check(location.EligibleLocation()==(test!=Missing && test!=Distant) &&
              (test!=Distant || (location.Actor==actor && location.Levels==2)) &&
              (test!=Missing || !location.Actor),"Controller diagnostic location");
        RuntimeSession session;
        session.Start(Project::GetActive(),setup);
        auto scene=session.GetScene();
        // Validate the actual lit binding at startup, then use the no-camera CPU-only host.
        scene->Presentation().SceneReferred=false;
        rig=scene->GetEntityByUUID(4);
        actor=scene->GetEntityByUUID(test==Self ? 4 : 5);
        auto* graph=scene->AnimationGraph(rig,mesh->Geometry);
        check(graph && graph->Graph().Feet,"Missing compiled Foot Placement");
        if (!weight.empty()) check(scene->SetAnimationGraphFloat(rig,weight,input),"Wire the foot weight input");
        Sample sample;
        const auto initial=rayCount ? rayCount() : 0;
        const unsigned ticks=test==Jump ? 180u : 36u;
        for (unsigned tick=1;tick<=ticks;++tick)
        {
            if (test==Jump && tick==31) check(scene->RequestCharacterJump(actor),"Queue jump");
            if (test==Swing && tick>20) rig.GetComponent<TransformComponent>().Translation.x+=.05f;
            session.Update(1.f/60);
            float pelvis=0;
            const auto* pair=scene->InspectFeet(4,pelvis);
            check(pair && graph->FootInfluence()==input,"Evaluated foot weight");
            const auto* world=scene->GetPhysics3D();
            check(world && world->Clock().Ticks==tick,"Fixed clock mismatch");
            if (overlay) DrawFootOverlay(*pair,pelvis,[&](glm::vec3,glm::vec3,ImU32){ ++sample.Lines; });
            sample.World.push_back(scene->GetWorldTransform(actor));
            sample.World.push_back(scene->GetWorldTransform(rig));
            sample.Queries.push_back(world->LastWork().QueryTraversals);
            Scene::CharacterMotion motion;
            const bool registered=scene->GetCharacterMotion(actor,motion);
            sample.Carried |= registered && glm::length(motion.SupportDisplacement)>0;
            for (const auto& f:*pair)
            {
                sample.Swinging |= f.State==State::Swing;
                sample.Releasing |= f.State==State::Releasing;
                if (test==Jump && tick>31)
                {
                    if (f.State==State::Ungrounded)
                    {
                        check(!f.Sampled && !f.Support && !f.HasSolution(),"Airborne contact survived");
                        sample.OffGround=true;
                    }
                    sample.Landed |= sample.OffGround && f.State==State::Planted;
                }
                if (f.HasSolution())
                    check(f.AppliedWeight==input*f.Influence &&
                          std::abs(glm::distance(f.Target,f.Solved[2])-f.ContactError)<.00001f,"Foot residual or weight");
            }
            sample.Feet=*pair;
            for (const auto& foot : *pair) sample.Rays+=unsigned(foot.Sampled);
            if (rayCount) check(rayCount()-initial==sample.Rays,"Unexpected number of runtime ray casts");
        }
        // Independent test-only read of the completed end pose. The inspector
        // itself consumes just the stored pass and never samples a pose.
        auto* pose=scene->InspectCompletedPose(4);
        check(pose,"No completed foot pose");
        const auto& joints=graph->SampleLocalPose(*pose,nullptr,1);
        for (size_t i=0;i<2;++i)
            sample.End[i]=glm::vec3(scene->GetWorldTransform(rig)*joints.at(graph->Graph().Feet->Legs[i][2])[3]);
        std::cout<<"Foot fixture "<<int(test)<<" weight "<<input<<" overlay "<<overlay
                 <<(rayCount ? " verified rays " : " sampled probes ")<<sample.Rays<<" · "
                 <<FootStateLabel(sample.Feet[0].State)<<" / "<<FootStateLabel(sample.Feet[1].State)<<std::endl;
        session.Stop();
        return sample;
    };
    const auto expect=[&](Case test,State state) {
        const auto s=run(test);
        check(s.Feet[0].State==state && s.Feet[1].State==state,FootStateLabel(state));
    };
    expect(Self,State::Planted);
    expect(Parent,State::Planted);
    expect(Distant,State::NoController);
    expect(Missing,State::NoController);
    expect(Scale,State::InvalidScale);
    expect(Filtered,State::NoHit);
    expect(Dynamic,State::Dynamic);
    const auto steep=run(Steep);
    check(steep.Feet[0].State==State::Steep && steep.Feet[0].Hit==2,"Steep face not identified");
    const auto swing=run(Swing);
    check(swing.Releasing && swing.Swinging,"Expected release then swing");
    const auto jump=run(Jump);
    check(jump.OffGround && jump.Landed,"Jump or landing contact missing");
    const auto platform=run(Platform);
    check(platform.Carried && platform.Feet[0].Support==1 && platform.Feet[0].HasSolution(),"Moving support");
    const auto on=run(Step);
    const auto observed=run(Step,1,true);
    check(on.Feet[0].Support==3 && on.Feet[1].Support==2,"Independent uneven supports");
    check(observed.Lines && observed.Rays==on.Rays && observed.World==on.World && observed.Queries==on.Queries && observed.End==on.End,
          "Overlay changed transforms, final pose or simulation work");
    if (!weight.empty())
    {
        const auto off=run(Step,0);
        check(on.World==off.World,"Weight changed gameplay transforms");
        for (size_t i=0;i<2;++i)
        {
            const auto& f=on.Feet[i];
            check(off.Feet[i].State==State::ZeroWeight && !off.Feet[i].Sampled && f.HasSolution(),"Weight zero cast");
            check(glm::distance(off.End[i],f.Animated)<.00001f &&
                  glm::distance(on.End[i],f.Solved[2])<.00001f,"Diagnostics disagree with completed pose");
            const auto correction=glm::distance(off.End[i],on.End[i]);
            std::cout<<"Ankle "<<i<<" correction_m "<<correction<<" residual_m "<<f.ContactError<<std::endl;
            if (!i) check(correction>.001f,"Raised step produced no measurable correction");
        }
    }
    std::cout<<"PASS foot diagnostics, fixed physics, moving support and overlay"<<std::endl;
}
}
