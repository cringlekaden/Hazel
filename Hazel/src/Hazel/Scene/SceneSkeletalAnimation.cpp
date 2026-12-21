#include "hzpch.h"
#include "Scene.h"
#include "Entity.h"
#include "Hazel/Assets/Geometry.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Animation/SkeletalGraph.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Scripting/ScriptEngine.h"
#include <cmath>

namespace Hazel
{
Scene::SkeletalTransport &Scene::AnimationTransport(Entity entity)
{
    const auto parent = GetRelationship(entity).Parent;
    const auto owner = parent ? parent : entity.GetUUID();
    auto [it, inserted] = m_SkeletalClocks.try_emplace(owner);
    if (inserted)
        it->second.Playing = m_IsRunning || IsSimulating();
    return it->second;
}

void Scene::AdvanceSkeletalAnimations(double timestep)
{
    if (!(std::isfinite(timestep) && timestep > 0))
        return;
    ++m_SkeletalFrame;
    if (m_IsRunning || IsSimulating())
        for (auto &[id, instance] : m_SkeletalInstances)
            if (instance.Graph && !instance.Graph->NeedsFixedPose() &&
                !UsesCharacterAnimationClock(GetEntityByUUID(id)) && instance.Graph->Advance(timestep))
                ++AnimationTransport(GetEntityByUUID(id)).Discontinuity;
    for (auto &[owner, clock] : m_SkeletalClocks)
    {
        if (!clock.Playing || clock.Duration <= 0)
            continue;
        const double time = clock.Time + timestep;
        if (clock.Loop && time >= clock.Duration)
        {
            clock.Time = std::fmod(time, clock.Duration);
            ++clock.Discontinuity;
        }
        else
            clock.Time = std::min(time, clock.Duration);
    }
}

const std::string &Scene::AnimationGraphError(UUID entity) const
{
    static const std::string empty;
    const auto found = m_SkeletalInstances.find(entity);
    return found == m_SkeletalInstances.end() ? empty : found->second.GraphError;
}

SkeletalGraphPlayback* Scene::ObservedAnimationGraph(UUID rig, const GeometryData& geometry,
                                                    const std::filesystem::path& reference) const
{
    if (!m_IsRunning || m_Stopping || !m_Assets || !IsEntityValid(rig) || reference.empty()) return nullptr;
    const auto handle = m_EntityMap.at(rig);
    if (!m_Registry.has<MeshRendererComponent>(handle) ||
        m_Registry.get<MeshRendererComponent>(handle).SkeletalGraph != reference) return nullptr;
    const auto found = m_SkeletalInstances.find(rig);
    if (found == m_SkeletalInstances.end()) return nullptr;
    const auto& instance = found->second;
    // A failed reload can deliberately retain a previous graph for rendering.
    if (instance.Asset != geometry.Skeleton.get() || instance.GraphEpoch != m_Assets->Epoch() ||
        instance.GraphReference != reference || !instance.GraphError.empty() ||
        !instance.Graph || !instance.Graph->HasEvaluated()) return nullptr;
    return instance.Graph.get();
}

SkeletalGraphPlayback *Scene::AnimationGraph(Entity entity, const GeometryData &geometry)
{
    const auto &reference = entity.GetComponent<MeshRendererComponent>().SkeletalGraph;
    auto &instance = m_SkeletalInstances[entity.GetUUID()];
    if (reference.empty())
    {
        if (instance.Graph)
        {
            ClearAnimationMarkers(entity.GetUUID());
            instance.Posed.reset();
            ++AnimationTransport(entity).Discontinuity;
        }
        instance.Graph.reset();
        instance.PreviousPose.reset();
        instance.CurrentPose.reset();
        instance.PoseContinuous = false;
        instance.GraphReference.clear();
        instance.GraphError.clear();
        return nullptr;
    }
    const auto epoch = m_Assets->Epoch();
    if (instance.Asset == geometry.Skeleton.get() && instance.GraphReference == reference &&
        instance.GraphEpoch == epoch)
        return instance.Graph.get();
    instance.GraphReference = reference;
    instance.GraphEpoch = epoch;
    instance.Asset = geometry.Skeleton.get();
    instance.Playback.reset();
    instance.GraphFrame = 0;
    try
    {
        if (m_CompiledGraphEpoch != epoch)
        {
            m_CompiledGraphs.clear();
            m_CompiledGraphEpoch = epoch;
        }
        const auto key = std::make_pair(reference, entity.GetComponent<MeshRendererComponent>().Mesh);
        auto candidate = m_CompiledGraphs[key].lock();
        if (!candidate)
        {
            candidate = CreateRef<const CompiledSkeletalGraph>(CompileSkeletalGraph(ReadAnimationPoseGraph(Project::ResolveOwnedAsset(m_Assets->Root(), reference), reference),
                geometry.Clips, [&](const auto &clipMesh) {
                    return m_Assets->SkeletalClips(clipMesh);
                }, [&](const auto& clipMesh) {
                    const auto& source = clipMesh.empty() ? entity.GetComponent<MeshRendererComponent>().Mesh : clipMesh;
                    return ReadClipMarkers(Project::ResolveOwnedAsset(m_Assets->Root(), ClipMarkerPath(source)));
                }));
            m_CompiledGraphs[key] = candidate;
        }
        auto playback = CreateRef<SkeletalGraphPlayback>(std::move(candidate));
        if (instance.Graph)
        {
            const auto previous = instance.Graph->Inspect();
            if (previous.Managed)
                playback->SetFloat("Speed", previous.Speed, true);
        }
        instance.RootHistoryCut = bool(instance.Graph) &&
            (instance.Graph->ExtractsRootMotion() || playback->ExtractsRootMotion());
        ClearAnimationMarkers(entity.GetUUID());
        instance.Graph = std::move(playback);
        instance.PreviousPose.reset();
        instance.CurrentPose.reset();
        instance.PoseContinuous = false;
        instance.GraphError.clear();
        instance.Feet={};
        instance.PelvisOffset=0;
        instance.ReachStatus.clear();
        instance.TickPending = false;
        ++AnimationTransport(entity).Discontinuity;
    }
    catch (const std::exception &e)
    {
        instance.GraphError = e.what();
        if (instance.Graph && (!geometry.Skeleton ||
            instance.Graph->Graph().Clips.front()->RigFingerprint() != geometry.Skeleton->RigFingerprint()))
            instance.Graph.reset();
    }
    return instance.Graph.get();
}

bool Scene::SetAnimationGraphTarget(Entity entity, const std::string& name, glm::vec3 position)
{
    if (!m_IsRunning || !entity || !entity.BelongsTo(this)) return false;
    auto* graph = CharacterAnimation(entity);
    return graph && graph->SetTarget(name,position);
}

bool Scene::SetModelReach(Entity rig, glm::vec3 target, glm::vec3 pole, bool clear)
{
    if (!m_IsRunning || !rig || !rig.BelongsTo(this) || !rig.HasComponent<MeshRendererComponent>() || !m_Assets)
        return false;
    auto* graph = CharacterAnimation(rig);
    if (!graph || !graph->Graph().ReachChain) return false;
    if (!clear) return graph->SetModelReach(target,pole);
    graph->ClearModelReach();
    return true;
}

bool Scene::SetAnimationGraphFloat(Entity entity, const std::string &parameter, float value)
{
    return SetAnimationGraphParameter(entity, parameter, GraphParameterType::Float, value);
}

bool Scene::SetAnimationGraphParameter(Entity entity, const std::string& parameter, GraphParameterType type, double value)
{
    if (!m_IsRunning || !entity || !entity.BelongsTo(this) || !entity.HasComponent<MeshRendererComponent>() || !m_Assets)
        return false;
    const auto &binding = entity.GetComponent<MeshRendererComponent>();
    if (binding.SkeletalGraph.empty() || (parameter == "Speed" && UsesCharacterAnimationClock(entity)))
        return false;
    const auto mesh = m_Assets->Mesh(binding.Mesh);
    if (!mesh.Accepted)
        return false;
    auto *graph = AnimationGraph(entity, mesh.Accepted->Geometry);
    if (!graph) return false;
    switch (type)
    {
        case GraphParameterType::Float: return graph->SetFloat(parameter, float(value), true);
        case GraphParameterType::Boolean: return (value == 0 || value == 1) && graph->SetBool(parameter, value != 0);
        case GraphParameterType::Integer: return value >= INT32_MIN && value <= INT32_MAX && std::trunc(value) == value &&
                                                graph->SetInteger(parameter, int32_t(value));
        case GraphParameterType::Trigger: return graph->SetTrigger(parameter);
        case GraphParameterType::Target: return false;
    }
    return false;
}

bool Scene::UsesCharacterAnimationClock(Entity entity) const
{
    return entity && (m_Characters.count(entity.GetUUID()) || m_Characters.count(GetRelationship(entity).Parent));
}

const SkeletalGraphPlayback* Scene::CharacterGraphForDiagnostics(UUID character) const
{
    const auto graphFor = [&](UUID id) -> const SkeletalGraphPlayback* {
        const auto instance = m_SkeletalInstances.find(id);
        return instance != m_SkeletalInstances.end() ? instance->second.Graph.get() : nullptr;
    };
    const auto* fallback = graphFor(character);
    if (fallback && fallback->ExtractsRootMotion()) return fallback;
    for (auto child : GetChildrenView(character))
        if (const auto* graph = graphFor(child))
        {
            if (graph->ExtractsRootMotion()) return graph;
            if (!fallback) fallback = graph;
        }
    return fallback;
}

SkeletalGraphPlayback* Scene::CharacterAnimation(Entity entity)
{
    if (!m_Assets || !entity.HasComponent<MeshRendererComponent>()) return nullptr;
    const auto& binding = entity.GetComponent<MeshRendererComponent>();
    if (binding.Mesh.empty() || binding.SkeletalGraph.empty()) return nullptr;
    auto& instance = m_SkeletalInstances[entity.GetUUID()];
    auto* graph = instance.Graph.get();
    if (!graph || instance.GraphEpoch != m_Assets->Epoch() || instance.GraphReference != binding.SkeletalGraph)
    {
        const auto mesh = m_Assets->Mesh(binding.Mesh);
        if (!mesh.Accepted) return nullptr;
        graph = AnimationGraph(entity, mesh.Accepted->Geometry);
    }
    return graph;
}

void Scene::AdvanceCharacterAnimation(Entity entity, SkeletalGraphPlayback& graph, const CharacterMotion& motion,
                                      float speed, bool jumped, bool landed, bool rising, bool cut, bool rootTiming)
{
    auto& instance = m_SkeletalInstances.at(entity.GetUUID());
    cut = std::exchange(instance.RootHistoryCut, false) || cut;
    if (cut)
    {
        ClearAnimationMarkers(entity.GetUUID());
        instance.Feet={};
        instance.PelvisOffset=0;
        graph.Reset();
    }
    if (!cut || !graph.ExtractsRootMotion())
    {
        const auto relativeSpeed = glm::length(motion.ResolvedPlanar) / float(PhysicsClock3D::Interval);
        graph.SetCharacterMotion(speed, relativeSpeed, motion.LocomotionGrounded,
                                 rising, jumped, landed);
        cut = graph.Advance(PhysicsClock3D::Interval, rootTiming, true) || cut;
    }
    if (cut) ++AnimationTransport(entity).Discontinuity;
    std::swap(instance.PreviousPose, instance.CurrentPose);
    graph.CaptureLocalPose(instance.CurrentPose);
    instance.TickPending = true;
    instance.PoseContinuous = !cut && !m_IsPaused && bool(instance.PreviousPose);
    instance.GraphFrame = 0;
}

ReachInputs Scene::ResolveReachInputs(Entity meshEntity,const TwoBoneReach& node,bool useEntityTarget)
{
    if (node.Space == ReachSpace::Model) return {node.Target, node.Pole, 1, {}};
    ReachInputs inputs;
    if (!meshEntity)
    {
        inputs.Error = "Select a scene rig to resolve the world-space reach";
        return inputs;
    }
    glm::vec3 target = node.Target;
    if (node.TargetEntity && useEntityTarget)
    {
        if (!IsEntityValid(node.TargetEntity))
        {
            inputs.Error = meshEntity.GetName() + ": shared reach target #" + std::to_string(node.TargetEntity) +
                " is missing. Choose a live target or Position in the graph's Reach settings.";
            return inputs;
        }
        target = glm::vec3(GetWorldTransform(GetEntityByUUID(node.TargetEntity))[3]);
    }
    const auto world = GetWorldTransform(meshEntity);
    const auto x = glm::vec3(world[0]), y = glm::vec3(world[1]), z = glm::vec3(world[2]);
    const float square = glm::dot(x, x), tolerance = square * .001f;
    if (!(square > 1e-12f && square < 1e12f && glm::dot(glm::cross(x, y), z) > 0 &&
          std::abs(glm::dot(y, y) - square) <= tolerance && std::abs(glm::dot(z, z) - square) <= tolerance &&
          std::abs(glm::dot(x, y)) <= tolerance && std::abs(glm::dot(x, z)) <= tolerance &&
          std::abs(glm::dot(y, z)) <= tolerance))
    {
        inputs.Error = "World-space reach requires a rigid or positively uniform rig transform";
        return inputs;
    }
    const auto inverse = glm::inverse(world);
    inputs.Target = glm::vec3(inverse * glm::vec4(target, 1));
    inputs.Pole = glm::vec3(inverse * glm::vec4(node.Pole, 1));
    inputs.WorldUnitsPerModelUnit = std::sqrt(square);
    return inputs;
}

const SkeletalLocalPose* Scene::InspectCompletedPose(UUID rig) const
{
    const auto found = m_SkeletalInstances.find(rig);
    return found == m_SkeletalInstances.end() ? nullptr : found->second.CurrentPose.get();
}

const std::array<Scene::FootContact,2>* Scene::InspectFeet(UUID rig,float& pelvis) const
{
    auto it=m_SkeletalInstances.find(rig);
    if (it==m_SkeletalInstances.end() || !it->second.Graph || !it->second.Graph->Graph().Feet) return nullptr;
    pelvis=it->second.PelvisOffset;
    return &it->second.Feet;
}

void Scene::ApplyFootPlacement(Entity rig,SkeletalGraphPlayback& graph)
{
    auto& instance=m_SkeletalInstances.at(rig.GetUUID());
    const auto& compiled=graph.Graph();
    if (!compiled.Feet || !instance.CurrentPose) return;
    auto parent=GetRelationship(rig).Parent;
    auto owner=rig.HasComponent<CharacterControllerComponent>() ? rig : parent ? GetEntityByUUID(parent) : Entity{};
    CharacterMotion motion;
    const float weight=graph.FootInfluence();
    const auto inactive = [&](FootState state) {
        instance.Feet={};
        instance.PelvisOffset=0;
        for (auto& foot : instance.Feet) foot.State=state;
    };
    if (!weight) return inactive(FootState::ZeroWeight);
    if (!m_Physics3D) return inactive(FootState::NoPhysics);
    if (!GetCharacterMotion(owner,motion)) return inactive(FootState::NoController);
    if (motion.Ground!=CapsuleState3D::Support::Grounded) return inactive(FootState::Ungrounded);
    auto& solver=graph.PoseSolver();
    auto& pose=*instance.CurrentPose;
    const auto& cfg=*compiled.Definition.Feet;
    const auto& mapping=*compiled.Feet;
    const auto world=GetWorldTransform(rig);
    const float scale=glm::length(glm::vec3(world[1]));
    const auto x=glm::vec3(world[0]),y=glm::vec3(world[1]),z=glm::vec3(world[2]);
    if (!(scale>.0001f) || glm::dot(glm::cross(x,y),z)<=0 ||
        std::abs(glm::length(x)-scale)>scale*.001f || std::abs(glm::length(z)-scale)>scale*.001f ||
        std::abs(glm::dot(x,y))+std::abs(glm::dot(y,z))+std::abs(glm::dot(x,z))>scale*scale*.003f)
        return inactive(FootState::InvalidScale);
    const auto inverse=glm::inverse(world);
    const glm::vec3 up(0,1,0);
    const auto& models=solver.SampleLocalPose(pose,nullptr,1);
    std::array<glm::vec3,2> knees;
    std::array<glm::mat4,2> animatedAnkles;
    float lower=0;
    for (size_t i=0;i<2;++i)
    {
        const auto& chain=mapping.Legs[i];
        auto& foot=instance.Feet[i];
        animatedAnkles[i]=models[chain[2]];
        const glm::vec3 ankle=animatedAnkles[i][3];
        knees[i]=glm::vec3(models[chain[1]][3]);
        const glm::vec3 position=world*glm::vec4(ankle,1);
        const float sole=cfg.Sole*scale;
        const auto offset=glm::mat3(world)*glm::mat3(animatedAnkles[i])*cfg.ProbeOffsets[i];
        foot.QueryStart=position+offset+up*cfg.CastHeight;
        foot.QueryEnd=position+offset-up*(cfg.CastHeight+sole);
        const auto hit=m_Physics3D->RayCast(foot.QueryStart,foot.QueryEnd-foot.QueryStart,{CollisionSolid3D,owner.GetUUID(),owner.GetComponent<CharacterControllerComponent>().Mask});
        auto supportEntity=hit && IsEntityValid(hit->Entity) ? GetEntityByUUID(hit->Entity) : Entity{};
        const bool surface=supportEntity && hit->Normal.y>.57f && supportEntity.HasComponent<StaticCollider3DComponent>() &&
            supportEntity.GetComponent<StaticCollider3DComponent>().Motion!=BodyMotion3D::Dynamic;
        foot.Animated=position;
        foot.AppliedWeight=0;
        foot.Hit=hit ? hit->Entity : UUID(0);
        if (surface) foot.State=FootState::Swing;
        else if (!hit) foot.State=FootState::NoHit;
        else if (!supportEntity) foot.State=FootState::InvalidHit;
        else if (!(hit->Normal.y>.57f)) foot.State=FootState::Steep;
        else if (!supportEntity.HasComponent<StaticCollider3DComponent>()) foot.State=FootState::NotCollider;
        else foot.State=FootState::Dynamic;
        const glm::vec3 support=surface ? glm::vec3(GetWorldTransform(supportEntity)[3]) : glm::vec3(0);
        const glm::vec3 relativeAnkle=position-support;
        const float rise=foot.Sampled ? (ankle.y-foot.PreviousAnkle.y)*60.f : 0;
        const float lateral=surface && foot.Sampled && foot.SampleSupport==hit->Entity ?
            glm::length(glm::vec2(relativeAnkle.x-foot.PreviousSurfaceAnkle.x,relativeAnkle.z-foot.PreviousSurfaceAnkle.z))*60.f : 0;
        foot.PreviousSurfaceAnkle=relativeAnkle;
        foot.SampleSupport=surface ? hit->Entity : UUID(0);
        foot.PreviousAnkle=ankle;
        foot.Sampled=true;
        if (surface && foot.Support==hit->Entity && glm::distance(foot.Target,foot.Anchor+support)>cfg.CastHeight)
        {
            foot.Planted=false;
            foot.Support=0;
            foot.Influence=0;
        }
        const bool wasPlanted=foot.Planted && surface && foot.Support==hit->Entity;
        const bool stance=ankle.y < cfg.Sole+(wasPlanted ? cfg.ReleaseHeight : cfg.PlantHeight) &&
            rise < (wasPlanted ? .55f : .25f) && lateral < scale*(wasPlanted ? 1.5f : .85f);
        if (!surface || (foot.Support && foot.Support!=hit->Entity)) { foot.Influence=0; foot.Support=0; }
        foot.Planted=stance && surface;
        if (foot.Planted)
        {
            if (!wasPlanted)
            {
                foot.Anchor=hit->Position+hit->Normal*sole-offset-support;
                foot.Support=hit->Entity;
            }
            foot.Normal=hit->Normal;
            foot.Target=foot.Anchor+support;
        }
        foot.Influence=glm::clamp(foot.Influence+float(PhysicsClock3D::Interval)*(foot.Planted ? 1.f/cfg.AcquireSeconds : -1.f/cfg.ReleaseSeconds),0.f,1.f);
        if (!foot.Planted && foot.Influence==0) foot.Support=0;
        else if (surface && foot.Support==hit->Entity) foot.Target=foot.Anchor+support;
        if (foot.Influence>0)
        {
            const glm::vec3 hip=world*models[chain[0]][3];
            const auto reach=scale*.975f*(glm::distance(glm::vec3(models[chain[0]][3]),knees[i])+glm::distance(knees[i],ankle));
            const auto separation=hip-foot.Target;
            const float height=std::sqrt(std::max(0.f,reach*reach-separation.x*separation.x-separation.z*separation.z));
            lower=std::min(lower,foot.Influence*std::min(foot.Target.y-position.y,height-separation.y)/scale);
        }
    }
    instance.PelvisOffset=glm::mix(instance.PelvisOffset,std::max(lower,-cfg.PelvisLimit),.25f);
    if (instance.PelvisOffset!=0)
        solver.OffsetJoint(pose,mapping.Pelvis,glm::vec3(inverse*glm::vec4(up*(instance.PelvisOffset*scale*weight),0)));
    for (size_t i=0;i<2;++i)
    {
        auto& foot=instance.Feet[i];
        if (foot.Influence<=0) continue;
        const auto target=glm::vec3(inverse*glm::vec4(foot.Target,1));
        const auto chain=mapping.Legs[i];
        const auto& transforms=solver.SampleLocalPose(pose,nullptr,1);
        const auto hip=glm::vec3(transforms[chain[0]][3]);
        const auto pole=knees[i]+(knees[i]-(hip+glm::vec3(transforms[chain[2]][3]))*.5f)*2.f;
        const float influence=weight*foot.Influence;
        const auto solved=solver.ApplyReach(pose,cfg.Legs[i],influence,chain,{target,pole,scale,{}});
        if (solved.Applied)
        {
            foot.AppliedWeight=influence;
            foot.State=!foot.Planted ? FootState::Releasing :
                foot.Influence<1 ? FootState::Acquiring : FootState::Planted;
        }
        else foot.State=solved.HasLimb ? FootState::SolveFailed : FootState::InvalidChain;
        foot.ContactError=solved.Residual;
        foot.LengthError=0;
        for (size_t j=0;j<3;++j)
        {
            foot.Solved[j]=glm::vec3(world*glm::vec4(solved.Solved[j],1));
            if (j) foot.LengthError=std::max(foot.LengthError,scale*std::abs(
                glm::distance(solved.Solved[j-1],solved.Solved[j])-glm::distance(solved.Original[j-1],solved.Original[j])));
        }
        solver.AlignSole(pose,chain[2],animatedAnkles[i],glm::normalize(glm::mat3(inverse)*foot.Normal),influence);
    }
}

void Scene::ClearAnimationMarkers()
{
    m_AnimationMarkers.clear();
    m_PhysicsEvents.clear();
}

void Scene::ClearAnimationMarkers(UUID source)
{
    m_AnimationMarkers.erase(std::remove_if(m_AnimationMarkers.begin(), m_AnimationMarkers.end(),
        [source](const auto& event) { return event.Source == source; }), m_AnimationMarkers.end());
}

void Scene::TickSkeletalOutputs(uint64_t tick)
{
    if ((!m_IsRunning && !IsSimulating()) || !m_Assets) return;
    std::vector<UUID> rigs;
    for (auto handle : m_Registry.view<MeshRendererComponent>())
    {
        Entity rig(handle, this);
        if (IsEntityValid(rig.GetUUID()) && !rig.GetComponent<MeshRendererComponent>().SkeletalGraph.empty())
            rigs.push_back(rig.GetUUID());
    }
    std::sort(rigs.begin(), rigs.end());
    for (const auto id : rigs)
    {
        auto rig = GetEntityByUUID(id);
        auto* graph = CharacterAnimation(rig);
        if (!graph) continue;
        auto& instance = m_SkeletalInstances.at(id);
        if (!UsesCharacterAnimationClock(rig) && graph->NeedsFixedPose())
        {
            const bool cut = graph->Advance(PhysicsClock3D::Interval, false, true);
            if (cut) ++AnimationTransport(rig).Discontinuity;
            std::swap(instance.PreviousPose, instance.CurrentPose);
            graph->CaptureLocalPose(instance.CurrentPose);
            instance.PoseContinuous = !cut && !m_IsPaused && bool(instance.PreviousPose);
            instance.TickPending = true;
            instance.GraphFrame = 0;
        }
        if (!std::exchange(instance.TickPending, false)) continue;
        auto solveHand = [&]()
        {
            const auto& reach=graph->Graph().Definition.Reach;
            if (!reach || !instance.CurrentPose) return;
            graph->SolveReach(*instance.CurrentPose, ResolveReachInputs(rig,*reach,graph->UsesSceneReachTarget()));
            const auto& result = graph->InspectReach();
            if (instance.ReachStatus != result.Status && (!result.HasLimb || !result.HasTarget))
                HZ_CORE_WARN("Reach on entity {}: {}", uint64_t(id), result.Status);
            instance.ReachStatus = result.Status;
            if (std::getenv("HAZEL_TRACE_REACH"))
                HZ_CORE_INFO("Reach entity {} tick {} {} | residual {:.6f} lengths {:.6f} {:.6f} -> {:.6f} {:.6f} hand {:.5f} {:.5f} {:.5f}",
                    uint64_t(id), tick, result.Status, result.Residual,
                    glm::distance(result.Original[0], result.Original[1]), glm::distance(result.Original[1], result.Original[2]),
                    glm::distance(result.Solved[0], result.Solved[1]), glm::distance(result.Solved[1], result.Solved[2]),
                    result.Solved[2].x, result.Solved[2].y, result.Solved[2].z);
        };
        if (!graph->Graph().Poses) solveHand();
        else for (auto op : graph->Graph().PostContact)
        {
            if (op==PoseOp::Feet) ApplyFootPlacement(rig,*graph);
            else solveHand();
        }
        if (!m_IsRunning) continue; // Simulate evaluates the pose without delivering script events.
        if (graph->MarkerOverflow())
            HZ_CORE_WARN("Animation marker limit exceeded on entity {} at tick {}", uint64_t(id), tick);
        auto receiver = rig;
        const auto parent = GetRelationship(rig).Parent;
        if (!receiver.HasComponent<ScriptComponent>() && parent && IsEntityValid(parent))
            receiver = GetEntityByUUID(parent);
        if (!receiver.HasComponent<ScriptComponent>()) continue;
        for (const auto& hit : graph->MarkerHits())
            m_AnimationMarkers.push_back({id, receiver.GetUUID(), tick, instance.GraphEpoch,
                                         instance.Graph, hit.State, hit.Marker});
    }
}

void Scene::DispatchAnimationMarkers()
{
    auto events = std::exchange(m_AnimationMarkers, {});
    auto physics = std::exchange(m_PhysicsEvents, {});
    auto next = physics.begin();
    const auto deliverPhysicsBefore = [&](uint64_t tick) {
        while (next != physics.end() && next->Tick < tick)
        {
            const auto e = *next++;
            if (!IsEntityValid(e.Receiver) || !IsEntityValid(e.Other) || !m_Physics3D ||
                !m_Physics3D->StaticLines(e.Receiver) || (!m_Physics3D->Capsule(e.Other) && !m_Physics3D->StaticLines(e.Other))) continue;
            const auto actor = m_Characters.find(e.Other);
            if (actor != m_Characters.end() && (actor->second.RestartPending || actor->second.TeleportPending)) continue;
            if (auto script = ScriptEngine::GetEntityScriptInstance(e.Receiver))
            {
                if (e.BodyContact) script->InvokeOnBodyContact(e.Other, e.Tick, e.Entered);
                else script->InvokeOnSensor(e.Other, e.Tick, e.Entered);
            }
        }
    };
    for (const auto& event : events)
    {
        deliverPhysicsBefore(event.Tick);
        if (!m_Assets || !IsEntityValid(event.Source) ||
            !IsEntityValid(event.Receiver)) continue;
        const auto playback = event.Graph.lock();
        auto rig = GetEntityByUUID(event.Source);
        if (!rig.HasComponent<MeshRendererComponent>()) continue;
        // A failed compatible reload retains this playback and its queued marker.
        if (event.Epoch != m_Assets->Epoch() && CharacterAnimation(rig) != playback.get()) continue;
        const auto instance = m_SkeletalInstances.find(event.Source);
        if (!playback || instance == m_SkeletalInstances.end() || instance->second.Graph != playback) continue;
        if (rig.GetComponent<MeshRendererComponent>().SkeletalGraph != instance->second.GraphReference) continue;
        const auto owner = rig.HasComponent<CharacterControllerComponent>() ? event.Source : GetRelationship(rig).Parent;
        const auto controller = m_Characters.find(owner);
        if (controller != m_Characters.end() && (controller->second.RestartPending || controller->second.TeleportPending)) continue;
        if (auto script = ScriptEngine::GetEntityScriptInstance(event.Receiver))
        {
            const auto& graph = playback->Graph();
            const auto& marker = graph.Markers[event.State][event.Marker];
            const auto& clip = graph.Clips[event.State]->Info().Name;
            if (std::getenv("HAZEL_TRACE_REACH"))
                HZ_CORE_INFO("Animation marker {} clip {} ({}) entity {} receiver {} tick {} at {:.6f} s",
                    marker.Name, clip, graph.Definition.States[event.State].Clip, uint64_t(event.Source),
                    uint64_t(event.Receiver), event.Tick, marker.Time);
            playback->RecordDelivery({event.State, event.Marker}, uint64_t(event.Source), event.Tick);
            script->InvokeOnAnimationMarker(marker.Name, clip, uint64_t(event.Source), event.Tick);
        }
    }
    deliverPhysicsBefore(UINT64_MAX);
}

bool Scene::BindJointAttachment(Entity entity, std::string_view joint)
{
    if (!entity || !entity.BelongsTo(this) || !m_Assets) return false;
    auto parent = GetEntityByUUID(GetRelationship(entity).Parent);
    if (!parent || !parent.HasComponent<MeshRendererComponent>()) return false;
    const auto &meshPath = parent.GetComponent<MeshRendererComponent>().Mesh;
    if (meshPath.empty()) return false;
    const auto mesh = m_Assets->Mesh(meshPath);
    if (!mesh.Accepted || !mesh.Accepted->Geometry.Skeleton) return false;
    const auto& rig = mesh.Accepted->Geometry.Skeleton;
    auto keys = rig->NodeKeys();
    if (std::find(keys.begin(),keys.end(),joint) == keys.end()) return false;
    for (auto id : GetSubtree(entity))
    {
        auto child = GetEntityByUUID(id);
        if (child.HasComponent<Rigidbody2DComponent>() || child.HasComponent<StaticCollider3DComponent>() ||
            child.HasComponent<CharacterControllerComponent>() || child.HasComponent<CapsuleProbe3DComponent>()) return false;
    }
    entity.AddOrReplaceComponent<JointAttachmentComponent>(JointAttachmentComponent{std::string(joint),rig->RigFingerprint()});
    m_JointAttachments.erase(entity.GetUUID());
    return true;
}

std::string Scene::JointAttachmentError(Entity entity) const
{
    const auto found = m_JointAttachments.find(entity.GetUUID());
    return found == m_JointAttachments.end() ? std::string{} : found->second.Error;
}

bool Scene::JointAttachmentPosition(Entity entity, glm::vec3& position) const
{
    if (!entity || !entity.BelongsTo(this) || !entity.HasComponent<JointAttachmentComponent>()) return false;
    const auto found = m_JointAttachments.find(entity.GetUUID());
    if (found == m_JointAttachments.end() || !found->second.Error.empty() ||
        found->second.Parent != GetRelationship(entity).Parent) return false;
    position = GetRenderWorldTransform(entity)[3];
    return true;
}

void Scene::UpdateJointAttachments()
{
    m_JointAttachments.clear();
    for (auto handle : m_Registry.view<JointAttachmentComponent>())
    {
        Entity child(handle,this);
        auto& frame = m_JointAttachments[child.GetUUID()];
        frame.Parent = GetRelationship(child).Parent;
        auto parent = GetEntityByUUID(frame.Parent);
        if (!m_Assets || !parent || !parent.HasComponent<MeshRendererComponent>())
        {
            frame.Error = "Joint attachment needs a skinned mesh parent";
            continue;
        }
        for (auto id : GetSubtree(child))
        {
            auto e = GetEntityByUUID(id);
            if (e.HasComponent<Rigidbody2DComponent>() || e.HasComponent<StaticCollider3DComponent>() ||
                e.HasComponent<CharacterControllerComponent>() || e.HasComponent<CapsuleProbe3DComponent>())
            {
                frame.Error = "Joint attachment contains a simulated entity";
                break;
            }
        }
        if (!frame.Error.empty()) continue;
        const auto &meshPath = parent.GetComponent<MeshRendererComponent>().Mesh;
        if (meshPath.empty())
        {
            frame.Error = "Assign the parent mesh to resolve the joint attachment";
            continue;
        }
        const auto mesh = m_Assets->Mesh(meshPath);
        const auto& binding = child.GetComponent<JointAttachmentComponent>();
        if (!mesh.Accepted || !mesh.Accepted->Geometry.Skeleton ||
            mesh.Accepted->Geometry.Skeleton->RigFingerprint() != binding.Rig)
        {
            frame.Error = "Incompatible attachment rig for " + binding.Joint;
            continue;
        }
        const auto keys = mesh.Accepted->Geometry.Skeleton->NodeKeys();
        const auto key = std::find(keys.begin(),keys.end(),binding.Joint);
        if (key == keys.end())
        {
            frame.Error = "Missing attachment joint " + binding.Joint;
            continue;
        }
        auto& instance = m_SkeletalInstances[frame.Parent];
        if (!instance.CaptureJoints)
        {
            instance.CaptureJoints = true;
            instance.Posed.reset();
        }
        PresentedSkin(parent,mesh.Accepted->Geometry);
        frame.Joint = instance.PresentedJoints.at(size_t(key - keys.begin()));
    }
}

Ref<const GeometryData> Scene::PosedGeometry(Entity entity, const GeometryData &source)
{
    auto pose=PresentedSkin(entity,source);
    return pose ? pose->CPU(source) : nullptr;
}

Ref<const SkinPose> Scene::ShareSkin(const GeometryData& source,const std::vector<glm::mat4>& model)
{
    Ref<const SkinEnvelope> envelope;
    for (auto it=m_PresentedSkins.begin();it!=m_PresentedSkins.end();)
    {
        auto pose=it->lock();
        if (!pose) { it=m_PresentedSkins.erase(it); continue; }
        if (pose->Envelope->Source==&source && pose->Envelope->Rig==source.Skeleton)
            envelope=pose->Envelope;
        ++it;
    }
    if (!envelope) envelope=CreateRef<SkinEnvelope>(source);
    auto next=CreateRef<SkinPose>(envelope,model);
    for (const auto& weak:m_PresentedSkins)
        if (auto existing=weak.lock(); existing && existing->Envelope==envelope &&
            existing->Palette==next->Palette) return existing;
    m_PresentedSkins.push_back(next);
    return next;
}

Ref<const SkinPose> Scene::PresentedSkin(Entity entity, const GeometryData &source)
{
    if (!source.Skeleton)
    {
        m_SkeletalInstances.erase(entity.GetUUID());
        return {};
    }
    auto &clock = AnimationTransport(entity);
    auto *graph = AnimationGraph(entity, source);
    auto &instance = m_SkeletalInstances[entity.GetUUID()];
    if (instance.Posed && (instance.Posed->Envelope->Source!=&source || instance.Posed->Envelope->Rig!=source.Skeleton))
        instance.Posed.reset();
    if (graph && (m_IsRunning || IsSimulating()))
    {
        if (instance.GraphFrame != m_SkeletalFrame || !instance.Posed)
        {
            const auto& pose = instance.CurrentPose
                ? graph->SampleLocalPose(*instance.CurrentPose, instance.PoseContinuous ? instance.PreviousPose.get() : nullptr,
                                         m_CharacterPresentationAlpha)
                : graph->Sample();
            if (instance.CaptureJoints) instance.PresentedJoints = pose;
            instance.Posed = ShareSkin(source,pose);
            instance.GraphFrame = m_SkeletalFrame;
        }
        return instance.Posed;
    }
    if (instance.Asset != source.Skeleton.get() || !instance.Playback)
    {
        instance.Time = -1;
        instance.Playback = CreateRef<SkeletalPlayback>(source.Skeleton);
        instance.Asset = source.Skeleton.get();
    }
    clock.Duration = source.Skeleton->Info().Duration;
    const double time = std::clamp(clock.Time, 0., clock.Duration);
    if (time == instance.Time && instance.Posed)
        return instance.Posed;
    instance.Playback->Advance(time - instance.Playback->Time());
    if (time != instance.Playback->Time())
        instance.Playback->Seek(time);
    const auto& pose = instance.Playback->Sample();
    if (instance.CaptureJoints) instance.PresentedJoints = pose;
    auto posed = ShareSkin(source,pose);
    instance.Time = time;
    instance.Posed = std::move(posed);
    return instance.Posed;
}
}
