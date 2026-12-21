#include "hzpch.h"
#include "Scene.h"
#include "RuntimeReadiness.h"
#include "Hazel/Physics/BodyAdmission.h"
#include "Entity.h"
#include "Hazel/Animation/SkeletalGraph.h"

#include "Hazel/Core/Application.h"
#include "Hazel/Core/Input.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Assets/Geometry.h"
#include "Hazel/Renderer/Drawing/Renderer2D.h"
#include "Hazel/Renderer/Scene/SceneSubmission.h"
#include "Hazel/Renderer/Text/Font.h"

#include <glm/gtc/constants.hpp>
#include <cmath>
#include <cstdio>
#include <spdlog/fmt/fmt.h>

namespace Hazel {
    namespace {
        const char* GroundLabel(CapsuleState3D::Support state)
        {
            switch (state)
            {
                case CapsuleState3D::Support::Grounded: return "Grounded";
                case CapsuleState3D::Support::Steep: return "Steep";
                case CapsuleState3D::Support::Unsupported: return "Unsupported";
                case CapsuleState3D::Support::Airborne: return "Airborne";
            }
            return "Unknown";
        }

        glm::vec3 SteerAirborne(glm::vec3 resolved, glm::vec3 intent, float dt)
        {
            const float inputSpeed = glm::length(intent);
            if (inputSpeed == 0) return resolved;
            const auto desired = intent * (std::min(inputSpeed, glm::length(resolved)) / inputSpeed);
            const auto change = desired - resolved;
            const float length = glm::length(change);
            constexpr float acceleration = 6.f;
            const float limit = acceleration * dt;
            return resolved + (length > limit ? change * (limit / length) : change);
        }

        void DrawCapsule(glm::vec3 feet, glm::vec4 color)
        {
            constexpr auto radius = PhysicsWorld3D::CapsuleRadius;
            constexpr auto height = PhysicsWorld3D::CapsuleHeight;
            constexpr int segments = 24;
            for (auto axis : {glm::vec3(1, 0, 0), glm::vec3(0, 0, 1)})
            {
                for (unsigned cap = 0; cap < 2; ++cap)
                {
                    const auto center = feet + glm::vec3(0, cap ? height - radius : radius, 0);
                    auto point = [&](int i) {
                        const float angle = (float(i) / segments + float(cap)) * glm::pi<float>();
                        return center + radius * (std::cos(angle) * axis - glm::vec3(0, std::sin(angle), 0));
                    };
                    for (int i = 0; i < segments; ++i)
                        Renderer2D::DrawLine(point(i), point(i + 1), color);
                    if (!cap)
                        for (float side : {-1.f, 1.f})
                        {
                            const auto lower = center + side * radius * axis;
                            Renderer2D::DrawLine(lower, lower + glm::vec3(0, height - 2 * radius, 0), color);
                        }
                }
            }
        }
    }

    static ReadinessError PhysicsError(Scene& scene, Entity entity, const std::string& reason)
    {
        const char* component = entity.HasComponent<StaticCollider3DComponent>() ? "StaticCollider3DComponent" :
            entity.HasComponent<CharacterControllerComponent>() ? "CharacterControllerComponent" : "CapsuleProbe3DComponent";
        return {entity.GetUUID(), component, fmt::format("{} / {} ({}), {}: {}", scene.GetName(),
            entity.GetName(), uint64_t(entity.GetUUID()), component, reason)};
    }

    void ValidatePhysicsReadiness(Scene& scene)
    {
        auto validate = [&](Entity entity) {
            auto reason = scene.GetPhysics3DDiagnostic(entity);
            if (reason.empty() && entity.HasComponent<StaticCollider3DComponent>())
                reason = AssessBody(entity.GetComponent<StaticCollider3DComponent>(), scene.GetWorldTransform(entity));
            if (!reason.empty()) throw PhysicsError(scene, entity, reason);
        };
        for (auto h : scene.GetAllEntitiesWith<StaticCollider3DComponent>()) validate({h,&scene});
        for (auto h : scene.GetAllEntitiesWith<CapsuleProbe3DComponent>()) validate({h,&scene});
        for (auto h : scene.GetAllEntitiesWith<CharacterControllerComponent>()) validate({h,&scene});
    }

    void Scene::StartPhysics3D()
    {
        m_Physics3DActive = m_Physics3DDirty = true;
        SynchronizePhysics3D();
    }

    void Scene::StopPhysics3D()
    {
        m_Physics3D.reset();
        m_Physics3DActive = m_Physics3DDirty = false;
        m_ProbeJumpHeld = m_ProbeRestartHeld = m_ProbeRestartPending = false;
        m_Physics3DErrors.clear();
        m_Static3DTransforms.clear();
        m_MovingBodyIDs.clear();
        m_Characters.clear();
        m_FollowCharacter = m_FollowCamera = UUID(0);
        m_FollowBlocker = UUID(0);
        m_FollowSweepTick = 0;
        m_FollowPoseWritten = false;
        m_FollowCut = false;
        m_CharacterPresentationAlpha = 1;
    }

    void Scene::RemovePhysics3D(UUID id, bool capsule)
    {
        if (!m_Physics3D) return;
        m_PhysicsEvents.erase(std::remove_if(m_PhysicsEvents.begin(), m_PhysicsEvents.end(),
            [id](const auto& e){ return e.Receiver == id || e.Other == id; }), m_PhysicsEvents.end());
        if (capsule)
        {
            m_Physics3D->RemoveCapsule(id);
            m_Characters.erase(id);
            if (id == m_FollowCharacter)
            {
                m_FollowCharacter = m_FollowCamera = m_FollowBlocker = UUID(0);
                m_FollowSweepTick = 0;
                m_FollowPoseWritten = false;
            }
        }
        else
        {
            if (id == m_FollowBlocker)
            {
                m_FollowBlocker = UUID(0);
                m_FollowSweepTick = 0;
            }
            m_Physics3D->RemoveBody(id);
            m_Static3DTransforms.erase(id);
            m_MovingBodyIDs.erase(std::remove(m_MovingBodyIDs.begin(), m_MovingBodyIDs.end(), id), m_MovingBodyIDs.end());
        }
        m_Physics3DErrors.erase(id);
        m_Physics3DDirty = true;
    }

    std::string Scene::GetPhysics3DDiagnostic(Entity entity) const
    {
        const auto id = entity.GetUUID();
        const bool probe = entity.HasComponent<CapsuleProbe3DComponent>();
        const bool character = entity.HasComponent<CharacterControllerComponent>();
        if ((probe || character) && (entity.HasComponent<Rigidbody2DComponent>() ||
            entity.HasComponent<StaticCollider3DComponent>() || (probe && character)))
            return "A capsule requires exclusive ownership of its transform. Use a separate entity for the other physics component.";
        if (entity.HasComponent<StaticCollider3DComponent>() &&
            entity.GetComponent<StaticCollider3DComponent>().Simulated() &&
            (GetRelationship(entity).Parent || entity.HasComponent<Rigidbody2DComponent>()))
            return "A simulated body requires an independently simulated scene root.";
        for (auto parent = GetRelationship(entity).Parent; parent; parent = m_Relationships.at(parent).Parent)
        {
            const auto ancestor = m_EntityMap.at(parent);
            if (m_Registry.has<StaticCollider3DComponent>(ancestor) &&
                m_Registry.get<StaticCollider3DComponent>(ancestor).Simulated())
                return "Simulated shapes cannot also inherit a platform transform.";
            if (character && (m_Registry.has<CharacterControllerComponent>(ancestor) ||
                m_Registry.has<CapsuleProbe3DComponent>(ancestor) || m_Registry.has<Rigidbody2DComponent>(ancestor)))
                return "A character requires a parent without simulated motion.";
        }
        const auto world = GetWorldTransform(entity);
        const auto parent = GetRelationship(entity).Parent;
        if (!PhysicsWorld3D::IsRigid(world) ||
            ((probe || character) && uint64_t(parent) &&
             !PhysicsWorld3D::IsRigid(World(parent, m_Relationships, {}))))
            return "Physics 3D requires a rigid world transform. Reset scale to 1 on this entity and its parents, then edit collider dimensions.";
        const auto transform = m_Static3DTransforms.find(id);
        if (transform != m_Static3DTransforms.end() && !m_Physics3D->MovingBody(id) && world != transform->second)
            return "Static collider retains its initial pose during Play. Restart to apply the new transform.";
        const auto error = m_Physics3DErrors.find(id);
        return error == m_Physics3DErrors.end() ? std::string{} : error->second;
    }

    void Scene::SynchronizePhysics3D()
    {
        if (!m_Physics3DActive || !m_Physics3DDirty) return;
        m_Physics3DDirty = false;
        const auto statics = m_Registry.view<StaticCollider3DComponent>();
        const auto probes = m_Registry.view<CapsuleProbe3DComponent>();
        const auto characters = m_Registry.view<CharacterControllerComponent>();
        if (statics.empty() && probes.empty() && characters.empty()) return;
        if (!m_Physics3D)
        {
            m_Physics3D = CreateScope<PhysicsWorld3D>();
            if (m_IsRunning) m_Physics3D->Clock() = m_StandaloneAnimationClock;
        }

        auto registerShape = [&](Entity entity, auto create) {
            const auto id = entity.GetUUID();
            if (!IsEntityValid(id) || m_Physics3DErrors.count(id)) return;
            auto error = GetPhysics3DDiagnostic(entity);
            if (error.empty())
                error = create(id, GetWorldTransform(entity));
            if (!error.empty())
            {
                throw PhysicsError(*this, entity, error);
            }
        };
        for (auto handle : statics)
        {
            Entity entity(handle, this);
            if (m_Physics3D->StaticLines(entity.GetUUID())) continue;
            registerShape(entity, [&](UUID id, const glm::mat4& world) {
                auto error = m_Physics3D->AddBody(id, entity.GetComponent<StaticCollider3DComponent>(), world);
                if (error.empty())
                {
                    m_Static3DTransforms[id] = world;
                    if (m_Physics3D->MovingBody(id)) m_MovingBodyIDs.push_back(id);
                }
                return error;
            });
        }
        for (auto handle : probes)
        {
            Entity entity(handle, this);
            if (m_Physics3D->Capsule(entity.GetUUID())) continue;
            registerShape(entity, [&](UUID id, const glm::mat4& world) {
                return m_Physics3D->AddCapsule(id, glm::vec3(world[3]));
            });
        }
        for (auto handle : characters)
        {
            Entity entity(handle, this);
            if (m_Characters.count(entity.GetUUID())) continue;
            registerShape(entity, [&](UUID id, const glm::mat4& world) {
                const auto& controller = entity.GetComponent<CharacterControllerComponent>();
                auto error = m_Physics3D->AddCapsule(id, glm::vec3(world[3]), controller.Mask, controller.Category);
                if (error.empty())
                {
                    const auto yaw = std::atan2(world[2].x, world[2].z);
                    auto& instance = m_Characters[id];
                    instance.PreviousFeet = instance.Feet = glm::vec3(world[3]);
                    instance.SpawnYaw = instance.PreviousYaw = instance.Yaw = instance.WantedYaw = yaw;
                    instance.Motion.Facing = {-std::sin(yaw), 0, -std::cos(yaw)};
                }
                return error;
            });
        }
        m_Physics3D->OptimizeStatics();
        if (!m_FollowCharacter)
        {
            auto camera = GetPrimaryCameraEntity();
            if (camera && !GetRelationship(camera).Parent && !camera.HasComponent<CharacterControllerComponent>())
            {
                for (auto handle : characters)
                {
                    Entity entity(handle, this);
                    const auto id = entity.GetUUID();
                    if (m_Characters.count(id) && entity.GetComponent<CharacterControllerComponent>().FollowWithPrimaryCamera &&
                        (!m_FollowCharacter || uint64_t(id) < uint64_t(m_FollowCharacter)))
                        m_FollowCharacter = id;
                }
                if (m_FollowCharacter)
                {
                    m_FollowCamera = camera.GetUUID();
                    m_PreviousFollowPosition = m_FollowPosition = glm::vec3(GetWorldTransform(camera)[3]);
                    m_InitialFollowYaw = camera.GetComponent<TransformComponent>().Rotation.y;
                    m_FollowOffset = m_FollowPosition - m_Physics3D->Capsule(m_FollowCharacter)->Feet;
                    m_FollowCut = true;
                }
            }
        }
    }

    void Scene::AdvancePhysics3D(double seconds, bool reviewInput)
    {
        SynchronizePhysics3D();
        if (!m_Physics3D) return;
        const auto probes = m_Registry.view<CapsuleProbe3DComponent>();
        const bool focused = reviewInput && Application::TryGet() && Input::IsFocused();
        const bool jump = focused && Input::IsKeyPressed(Key::Space);
        const bool restart = focused && Input::IsKeyPressed(Key::R);
        auto pressed = [focused](KeyCode key) { return focused && Input::IsKeyPressed(key) ? 1.f : 0.f; };
        auto movement = glm::vec3(pressed(Key::D) - pressed(Key::A), 0, pressed(Key::S) - pressed(Key::W));
        if (auto length = glm::length(movement); length > 0) movement *= 3.5f / length;
        for (auto handle : probes)
        {
            Entity entity(handle, this);
            const auto id = entity.GetUUID();
            m_Physics3D->SetCapsuleSuspended(id, !IsEntityValid(id) || !GetPhysics3DDiagnostic(entity).empty());
            if (!entity.GetComponent<CapsuleProbe3DComponent>().ReviewControls) continue;
            if (focused) m_Physics3D->SetIntent(id, movement, jump && !m_ProbeJumpHeld);
            else m_Physics3D->ClearIntent(id);
        }
        m_ProbeRestartPending = focused && (m_ProbeRestartPending || (restart && !m_ProbeRestartHeld));
        m_ProbeJumpHeld = jump;
        m_ProbeRestartHeld = restart;

        const auto count = m_Physics3D->Clock().Advance(seconds, m_IsPaused);
        for (unsigned step = 0; step < count; ++step)
        {
            if (m_ProbeRestartPending)
                for (auto handle : probes)
                {
                    Entity entity(handle, this);
                    if (entity.GetComponent<CapsuleProbe3DComponent>().ReviewControls)
                        m_Physics3D->RestartCapsule(entity.GetUUID());
                }
            m_ProbeRestartPending = false;
            const auto tick = m_Physics3D->Clock().Ticks - count + step + 1;
            TickCharacters(tick);
            for (auto handle : probes)
            {
                Entity entity(handle, this);
                const auto id = entity.GetUUID();
                if (!IsEntityValid(id) || !m_Physics3D->Capsule(id) || !GetPhysics3DDiagnostic(entity).empty())
                    continue;
                const auto feet = m_Physics3D->Capsule(id)->Feet;
                const auto parent = GetRelationship(entity).Parent;
                auto local = feet;
                if (uint64_t(parent))
                    local = glm::vec3(glm::inverse(GetWorldTransform(GetEntityByUUID(parent))) * glm::vec4(feet, 1));
                entity.GetComponent<TransformComponent>().Translation = local;
            }
            TickSkeletalOutputs(tick);
            if (m_IsRunning)
            {
                for (const auto& e : m_Physics3D->BodyContacts())
                {
                    m_PhysicsEvents.push_back({e.First, e.Second, tick, e.Began, true});
                    m_PhysicsEvents.push_back({e.Second, e.First, tick, e.Began, true});
                }
                for (const auto& e : m_Physics3D->UpdateSensors(tick))
                    m_PhysicsEvents.push_back({e.Sensor, e.Actor, tick, e.Entered, false});
            }
        }
        m_CharacterPresentationAlpha = m_IsPaused ? 1.f : m_Physics3D->Clock().PresentationAlpha();
    }

    bool Scene::SetCharacterMove(Entity entity, glm::vec3 direction, float speed)
    {
        CharacterMotion motion;
        if (!GetCharacterMotion(entity, motion) || !std::isfinite(speed) || speed < 0 || speed > 30 ||
            !std::isfinite(direction.x) || !std::isfinite(direction.y) || !std::isfinite(direction.z))
            return false;
        const double length = std::hypot(double(direction.x), double(direction.z));
        const auto velocity = length > 0
            ? glm::vec3(float(direction.x / length), 0, float(direction.z / length)) * speed : glm::vec3(0);
        m_Characters.at(entity.GetUUID()).HeldVelocity = velocity;
        return true;
    }

    bool Scene::SetCharacterFacing(Entity entity, glm::vec3 direction)
    {
        CharacterMotion motion;
        if (!GetCharacterMotion(entity, motion) || !std::isfinite(direction.x) || !std::isfinite(direction.y) ||
            !std::isfinite(direction.z) || (direction.x == 0 && direction.z == 0))
            return false;
        m_Characters.at(entity.GetUUID()).WantedYaw = std::atan2(-direction.x, -direction.z);
        return true;
    }

    bool Scene::RequestCharacterJump(Entity entity)
    {
        CharacterMotion motion;
        if (!GetCharacterMotion(entity, motion)) return false;
        m_Characters.at(entity.GetUUID()).JumpPending = true;
        return true;
    }

    bool Scene::SetCharacterRootMotion(Entity entity, bool enabled)
    {
        CharacterMotion motion;
        if (!GetCharacterMotion(entity, motion)) return false;
        auto& instance = m_Characters.at(entity.GetUUID());
        if (instance.RootEnabled != enabled)
        {
            instance.RootEnabled = enabled;
            instance.PolicyChanged = true;
        }
        return true;
    }

    bool Scene::RequestCharacterTurn(Entity entity, int direction)
    {
        CharacterMotion motion;
        if (!GetCharacterMotion(entity, motion) || (direction != -1 && direction != 1)) return false;
        m_Characters.at(entity.GetUUID()).TurnPending = direction;
        return true;
    }

    bool Scene::RequestCharacterTeleport(Entity entity, glm::vec3 feet, float yaw)
    {
        CharacterMotion motion;
        if (!GetCharacterMotion(entity, motion) || !std::isfinite(feet.x) || !std::isfinite(feet.y) ||
            !std::isfinite(feet.z) || !std::isfinite(yaw)) return false;
        auto& actor = m_Characters.at(entity.GetUUID());
        actor.TeleportPending = CharacterInstance::Teleport{feet, std::remainder(yaw, glm::two_pi<float>())};
        actor.RestartPending = false;
        return true;
    }

    bool Scene::RequestCharacterRestart(Entity entity)
    {
        CharacterMotion motion;
        if (!GetCharacterMotion(entity, motion)) return false;
        m_Characters.at(entity.GetUUID()).TeleportPending.reset();
        m_Characters.at(entity.GetUUID()).RestartPending = true;
        return true;
    }

    bool Scene::GetCharacterMotion(Entity entity, CharacterMotion& motion) const
    {
        motion = {};
        if (!entity || !entity.BelongsTo(this) || !IsEntityValid(entity.GetUUID()) ||
            !entity.HasComponent<CharacterControllerComponent>()) return false;
        const auto found = m_Characters.find(entity.GetUUID());
        if (found == m_Characters.end()) return false;
        motion = found->second.Motion;
        return true;
    }

    void Scene::ClearCharacterCommands()
    {
        for (auto& [id, instance] : m_Characters)
        {
            m_Physics3D->ClearIntent(id);
            instance.WantedYaw = instance.Yaw;
            instance.HeldVelocity = {};
            instance.TurnPending = 0;
            instance.TeleportPending.reset();
            instance.JumpPending = instance.RestartPending = false;
        }
    }

    void Scene::TickCharacters(uint64_t tick)
    {
        m_FollowBlocker = UUID(0);
        m_FollowSweepTick = 0;
        constexpr auto interval = float(PhysicsClock3D::Interval);
        static const bool trace = FileSystem::GetEnvironmentPath("HAZEL_CHARACTER_TRACE") == "1";
        struct CharacterCommand
        {
            UUID ID, Rig;
            SkeletalGraphPlayback* Graph;
            glm::vec3 Velocity;
            float Yaw;
            int Turn;
            bool Cut, Restart;
        };
        std::vector<CharacterCommand> commands;
        commands.reserve(m_Characters.size());
        for (auto handle : m_Registry.view<CharacterControllerComponent>())
        {
            Entity entity(handle, this);
            const auto id = entity.GetUUID();
            auto found = m_Characters.find(id);
            if (found == m_Characters.end()) continue;
            const bool suspended = !IsEntityValid(id) || !GetPhysics3DDiagnostic(entity).empty();
            m_Physics3D->SetCapsuleSuspended(id, suspended);
            if (suspended)
                continue;
            auto& instance = found->second;
            instance.PreviousFeet = instance.Feet;
            instance.PreviousYaw = instance.Yaw;
            const bool restart = std::exchange(instance.RestartPending, false);
            const auto teleport = std::exchange(instance.TeleportPending, {});
            if (restart || teleport)
            {
                m_PhysicsEvents.erase(std::remove_if(m_PhysicsEvents.begin(), m_PhysicsEvents.end(),
                    [id](const auto& event){ return event.Other == id; }), m_PhysicsEvents.end());
                if (teleport) m_Physics3D->TeleportCapsule(id, teleport->Feet);
                else m_Physics3D->RestartCapsule(id);
                instance.WantedYaw = instance.Yaw = teleport ? teleport->Yaw : instance.SpawnYaw;
                instance.HeldVelocity = {};
                instance.TurnPending = 0;
                instance.JumpPending = instance.HasTicked = false;
                instance.GroundedTicks = instance.UnsupportedTicks = 0;
                instance.PreviousJumped = instance.PreviousLanded = instance.PreviousRising = false;
                instance.Motion = {};
                if (id == m_FollowCharacter) m_FollowCut = true;
            }
            const bool cut = std::exchange(instance.PolicyChanged, false) || restart || bool(teleport);
            const bool jump = std::exchange(instance.JumpPending, false) && !cut;
            const int turn = std::exchange(instance.TurnPending, 0);
            auto& motion = instance.Motion;
            const float inputSpeed = std::hypot(instance.HeldVelocity.x, instance.HeldVelocity.z);
            UUID motionRig{0};
            SkeletalGraphPlayback* motionGraph = nullptr;
            if (m_IsRunning || IsSimulating())
            {
                const auto consider = [&](Entity rig) {
                    if (motionGraph || !rig) return;
                    auto* graph = CharacterAnimation(rig);
                    if (graph && graph->ExtractsRootMotion())
                    {
                        motionRig = rig.GetUUID();
                        motionGraph = graph;
                    }
                };
                consider(entity);
                for (const auto child : GetChildrenView(id))
                    if (IsEntityValid(child)) consider(GetEntityByUUID(child));
            }

            motion.RootDriven = instance.RootEnabled && motionGraph;
            glm::vec3 velocity = cut ? glm::vec3(0) : instance.HeldVelocity;
            constexpr float maxTurn = glm::radians(900.f) * interval;
            const float steering = std::remainder(instance.WantedYaw - instance.Yaw, glm::two_pi<float>());
            float yaw = cut ? 0 : std::clamp(steering, -maxTurn, maxTurn);
            if (motion.RootDriven)
            {
                motionGraph->RequestTurn(turn);
                const bool wasTurning = motionGraph->IsTurning();
                AdvanceCharacterAnimation(GetEntityByUUID(motionRig), *motionGraph, motion, inputSpeed, instance.PreviousJumped,
                                          instance.PreviousLanded, instance.PreviousRising, cut, true);
                const auto delta = motionGraph->ConsumeRootMotion();
                const bool turning = wasTurning || motionGraph->IsTurning();
                // Steering aims translating strides along the held travel
                // direction. Authored turns compose from the resolved yaw.
                const auto playback = motionGraph->Inspect();
                const auto& states = motionGraph->Graph().Definition.States;
                const bool directional = states[playback.Active].Directional ||
                    (playback.Transitioning && states[playback.Destination].Directional);
                const float basis = turning || directional || inputSpeed == 0 ? instance.Yaw :
                    std::atan2(-instance.HeldVelocity.x, -instance.HeldVelocity.z);
                const auto world = glm::rotate(glm::mat4(1), basis, glm::vec3(0, 1, 0)) *
                                   glm::vec4(float(delta.Translation.x), 0, float(delta.Translation.y), 0);
                velocity = glm::vec3(world) / interval;
                const auto& definition = motionGraph->Graph().Definition;
                if (!cut && definition.HasAirborne())
                {
                    const auto sample = motionGraph->Inspect();
                    const unsigned phase = sample.Transitioning ? sample.Destination : sample.Active;
                    const auto lacksAirMotion = [&](unsigned state) {
                        return (state == definition.Role(SkeletalGraph::Jump) || state == definition.Role(SkeletalGraph::Fall)) &&
                            definition.States[state].Root.Policy != RootPolicy::Extract;
                    };
                    const auto resolved = motion.ResolvedPlanar / interval;
                    const bool takeoff = jump && m_Physics3D->CanJump(id);
                    if (takeoff && lacksAirMotion(definition.Role(SkeletalGraph::Jump)))
                        velocity = resolved;
                    else if (!motion.LocomotionGrounded && lacksAirMotion(phase))
                        velocity = SteerAirborne(resolved, instance.HeldVelocity, interval);
                    else if (sample.Transitioning && lacksAirMotion(sample.Active) &&
                             definition.GroundRole(sample.Destination) && inputSpeed > 0)
                        velocity += (1.f - sample.Weight) * resolved;
                }
                yaw = (turning ? 0.f : yaw) + float(delta.Yaw);
                if (turning && inputSpeed == 0)
                    instance.WantedYaw = std::remainder(instance.Yaw + yaw, glm::two_pi<float>());
            }

            m_Physics3D->SetIntent(id, velocity, jump);
            commands.push_back({id, motionRig, motionGraph, velocity, yaw, turn, cut, restart});
        }

        m_Physics3D->TickWorld();
        for (const auto id : m_MovingBodyIDs)
        {
            auto entity = GetEntityByUUID(id);
            auto& transform = entity.GetComponent<TransformComponent>();
            const auto& body = *m_Physics3D->MovingBody(id);
            transform.Translation = body.Current;
            if (entity.GetComponent<StaticCollider3DComponent>().Motion == BodyMotion3D::Dynamic)
                transform.Rotation = glm::eulerAngles(body.CurrentRotation);
        }
        for (const auto& command : commands)
        {
            const auto id = command.ID, motionRig = command.Rig;
            auto* motionGraph = command.Graph;
            const auto velocity = command.Velocity;
            const auto yaw = command.Yaw;
            const auto turn = command.Turn;
            const bool cut = command.Cut, restart = command.Restart;
            auto entity = GetEntityByUUID(id);
            auto& instance = m_Characters.at(id);
            auto& motion = instance.Motion;
            const auto& state = *m_Physics3D->Capsule(id);
            // The upright capsule is invariant under yaw.
            motion.RequestedYaw = motion.ResolvedYaw = yaw;
            instance.Yaw = std::remainder(instance.Yaw + yaw, glm::two_pi<float>());
            const auto world = glm::rotate(glm::translate(glm::mat4(1), state.Feet), instance.Yaw, glm::vec3(0, 1, 0));
            SetWorldTransform(entity, world);
            instance.Feet = state.Position;
            if (cut || m_IsPaused)
            {
                instance.PreviousFeet = instance.Feet;
                instance.PreviousYaw = instance.Yaw;
            }
            if (id == m_FollowCharacter && IsEntityValid(m_FollowCamera))
            {
                constexpr float response = 12.f;
                auto offset = m_FollowOffset;
                const bool orbit = entity.GetComponent<CharacterControllerComponent>().OrbitFollowCamera;
                if (orbit) {
                    auto camera = GetEntityByUUID(m_FollowCamera);
                    const float yaw = camera.GetComponent<TransformComponent>().Rotation.y - m_InitialFollowYaw;
                    offset = glm::rotate(glm::mat4(1), yaw, glm::vec3(0,1,0)) * glm::vec4(offset,0);
                }
                const auto target = state.Feet + offset;
                m_PreviousFollowPosition = m_FollowPosition;
                m_FollowPosition = cut ? target : glm::mix(m_FollowPosition, target, 1.f - std::exp(-response * interval));
                if (orbit) {
                    const auto anchor = state.Feet + glm::vec3(0,1.35f,0);
                    const auto ray = m_FollowPosition - anchor;
                    const auto hit = m_Physics3D->SweepSphere(.12f,anchor,ray,{CollisionSolid3D,id});
                    // A collapsed arm does not make a measurable cast. Keep
                    // the same cutoff as ValidCast in Physics3D.cpp.
                    const float distanceSquared = glm::dot(ray, ray);
                    if (std::isfinite(distanceSquared) && distanceSquared > 1e-12f)
                        m_FollowSweepTick = tick;
                    if (hit)
                    {
                        m_FollowBlocker = hit->Entity;
                        m_FollowPosition = anchor + ray * glm::clamp(hit->Fraction-.01f,0.f,1.f);
                    }
                }
                if (cut || m_IsPaused) m_PreviousFollowPosition = m_FollowPosition;
                if (cut) m_FollowCut = true;
            }

            motion.RequestedPlanar = velocity * interval;
            const auto relative = state.ActorDisplacement;
            motion.RequestedSupport = state.RequestedSupport;
            motion.SupportDisplacement = state.SupportDisplacement;
            motion.ExternalDisplacement = state.ExternalDisplacement;
            motion.SupportRelative = state.SupportRelative;
            motion.Obstructed = state.Obstructed;
            motion.ResolvedPlanar = {relative.x, 0, relative.z};
            // Ignore recovery and tiny numerical drift when no step was requested.
            motion.Blocked = glm::length(motion.RequestedPlanar) > .001f &&
                             glm::length(motion.RequestedPlanar - motion.ResolvedPlanar) > .001f;
            motion.Velocity = state.Resolved / interval;
            motion.Facing = -glm::vec3(world[2]);
            motion.Ground = state.Ground;
            // Keep physical contacts for gameplay queries. A separate
            // support history qualifies the graph phase and landing edge.
            constexpr unsigned settleTicks = 3;
            constexpr unsigned graceTicks = 14;
            constexpr float shallowDrop = .24f;
            if (!instance.HasTicked) instance.LastSupportY = instance.PreviousFeet.y;
            bool landed = false;
            if (state.Ground == CapsuleState3D::Support::Grounded && !state.Jumped)
            {
                instance.GroundedTicks = std::min(instance.GroundedTicks + 1, settleTicks);
                if (instance.GroundedTicks == settleTicks)
                {
                    landed = instance.HasTicked && !motion.LocomotionGrounded;
                    motion.LocomotionGrounded = true;
                    instance.LastSupportY = state.Feet.y;
                    instance.UnsupportedTicks = 0;
                }
            }
            else
            {
                instance.GroundedTicks = 0;
                instance.UnsupportedTicks = std::min(instance.UnsupportedTicks + 1, graceTicks);
                if (state.Jumped || instance.UnsupportedTicks == graceTicks ||
                    instance.LastSupportY - state.Feet.y >= shallowDrop)
                    motion.LocomotionGrounded = false;
            }
            instance.HasTicked = true;
            if (state.Jumped) motion.JumpTick = tick;
            if (landed) motion.LandTick = tick;
            const bool rising = !state.HeadContact && (state.Resolved.y - state.SupportDisplacement.y) / interval > .05f;
            instance.PreviousJumped = state.Jumped;
            instance.PreviousLanded = landed;
            instance.PreviousRising = rising;
            if (m_IsRunning || IsSimulating())
            {
                const auto advance = [&](Entity rig) {
                    if (!rig || (motion.RootDriven && rig.GetUUID() == motionRig)) return;
                    if (auto* graph = CharacterAnimation(rig))
                    {
                        if (graph == motionGraph) graph->RequestTurn(turn);
                        AdvanceCharacterAnimation(rig, *graph, motion, glm::length(motion.ResolvedPlanar) / interval,
                                                  state.Jumped, landed, rising, cut, false);
                    }
                };
                advance(entity);
                for (const auto child : GetChildrenView(id))
                    if (IsEntityValid(child)) advance(GetEntityByUUID(child));
            }
            if (trace && entity.GetComponent<CharacterControllerComponent>().ShowDiagnostics)
            {
                const auto* playback = CharacterGraphForDiagnostics(id);
                const auto sample = playback ? playback->Inspect() : SkeletalGraphPlayback::Evaluation{};
                const auto name = playback ? playback->Graph().Definition.States[sample.Active].Name : "-";
                HZ_CORE_INFO("Character {} tick {} feet {:.3f} {:.3f} {:.3f} yaw {:.6f} speed {:.2f} {} clip {} blend {:.2f} jump {} land {} ceiling {} restart {} | velocity {:.3f} {:.3f} {:.3f} locomotionSupported {} graphSupported {} rawLand {}",
                    uint64_t(id), tick, state.Feet.x, state.Feet.y, state.Feet.z, instance.Yaw, std::hypot(motion.Velocity.x, motion.Velocity.z),
                    GroundLabel(state.Ground), name, sample.Weight, state.Jumped, landed, state.HeadContact, restart,
                    motion.Velocity.x, motion.Velocity.y, motion.Velocity.z, motion.LocomotionGrounded, sample.Grounded, state.Landed);
                if (motionGraph)
                    HZ_CORE_INFO("Root {} tick {} {} time {:.6f}/{:.6f} input {:.2f} req {:.6f} {:.6f} {:.6f} resolved {:.6f} {:.6f} {:.6f} blocked {} cut {}",
                        uint64_t(id), tick, motion.RootDriven ? "Extract" : "InPlace", sample.SourceTime, sample.DestinationTime,
                        sample.Speed, motion.RequestedPlanar.x, motion.RequestedPlanar.z, motion.RequestedYaw,
                        motion.ResolvedPlanar.x, motion.ResolvedPlanar.z, motion.ResolvedYaw, motion.Blocked, cut);
            }
        }
    }

    glm::mat4 Scene::GetRenderWorldTransform(Entity entity) const
    {
        if (!m_JointAttachments.empty())
        {
            glm::mat4 local(1);
            for (auto id = entity.GetUUID(); id; id = m_Relationships.at(id).Parent)
            {
                local = m_Registry.get<TransformComponent>(m_EntityMap.at(id)).GetTransform() * local;
                const auto found = m_JointAttachments.find(id);
                if (found == m_JointAttachments.end()) continue;
                const auto& frame = found->second;
                if (frame.Parent && frame.Parent == m_Relationships.at(id).Parent && frame.Error.empty())
                {
                    Entity parent(m_EntityMap.at(frame.Parent),entity.m_Scene);
                    return GetRenderWorldTransform(parent) * frame.Joint * local;
                }
            }
        }
        const auto resolved = GetWorldTransform(entity);
        if ((!m_IsRunning && !IsSimulating()) || !m_Physics3D || (m_MovingBodyIDs.empty() && m_Characters.empty())) return resolved;

        auto owner = entity.GetUUID();
        for (; owner; owner = m_Relationships.at(owner).Parent)
        {
            if (const auto* body = m_Physics3D->MovingBody(owner))
            {
                if (m_Registry.get<StaticCollider3DComponent>(m_EntityMap.at(owner)).Motion == BodyMotion3D::Dynamic)
                {
                    const auto position = glm::vec3(glm::mix(body->PreviousPosition, body->CurrentPosition, double(m_CharacterPresentationAlpha)));
                    const auto rotation = glm::slerp(body->PreviousRotation, body->CurrentRotation, m_CharacterPresentationAlpha);
                    const auto display = glm::translate(glm::mat4(1), position) * glm::mat4_cast(rotation);
                    return owner == entity.GetUUID() ? display : display * glm::inverse(World(owner, m_Relationships, {})) * resolved;
                }
                auto display = resolved;
                display[3] += glm::vec4(glm::vec3(glm::mix(body->PreviousPosition, body->CurrentPosition, double(m_CharacterPresentationAlpha))) - body->Current, 0);
                return display;
            }
            const auto found = m_Characters.find(owner);
            if (found == m_Characters.end()) continue;
            const auto& character = found->second;
            if (!character.HasTicked) break;
            const auto alpha = m_CharacterPresentationAlpha;
            const glm::vec3 feet(glm::mix(character.PreviousFeet, character.Feet, double(alpha)));
            const auto turn = std::remainder(character.Yaw - character.PreviousYaw, glm::two_pi<float>());
            const auto yaw = character.PreviousYaw + alpha * turn;
            const auto display = glm::rotate(glm::translate(glm::mat4(1), feet), yaw, glm::vec3(0, 1, 0));
            if (owner == entity.GetUUID()) return display;
            const auto root = World(owner, m_Relationships, {});
            if (!PhysicsWorld3D::IsRigid(root)) break;
            return display * glm::inverse(root) * resolved;
        }
        return resolved;
    }

    bool Scene::UpdateCharacterCamera()
    {
        m_FollowPoseWritten = false;
        if (!IsEntityValid(m_FollowCharacter) || !IsEntityValid(m_FollowCamera)) return false;
        auto camera = GetPrimaryCameraEntity();
        if (!camera || camera.GetUUID() != m_FollowCamera || GetRelationship(camera).Parent) return false;
        camera.GetComponent<TransformComponent>().Translation =
            glm::mix(m_PreviousFollowPosition, m_FollowPosition, m_CharacterPresentationAlpha);
        m_FollowPoseWritten = true;
        return std::exchange(m_FollowCut, false);
    }

    void Scene::TraceCharacterView(const SceneSubmission& frame, glm::vec2 extent) const
    {
        static const bool enabled = FileSystem::GetEnvironmentPath("HAZEL_CHARACTER_FRAME_TRACE") == "1";
        if (!enabled || !m_IsRunning || !m_Physics3D || !m_FollowCharacter) return;
        for (const auto& draw : frame.Meshes)
        {
            const auto parent = m_Relationships.at(UUID(draw.Identity)).Parent;
            if ((!draw.Posed || draw.GeometryForDraw().Vertices.empty()) ||
                (UUID(draw.Identity) != m_FollowCharacter && parent != m_FollowCharacter))
                continue;
            const auto project = [&](glm::vec3 local) {
                const auto clip = frame.Camera.ViewProjection * draw.World * glm::vec4(local, 1);
                return (glm::vec2(clip) / clip.w * .5f + .5f) * extent;
            };
            const auto anchor = project({0, .84f, 0});
            const auto vertex = project(draw.GeometryForDraw().Vertices.front().Position);
            const auto body = glm::vec3(draw.World[3]);
            const auto camera = frame.Camera.Position;
            // Keep this in stream order with the Metal submission serial.
            std::printf("CHARACTER_VIEW tick=%llu alpha=%.6f world=%.6f,%.6f,%.6f camera=%.6f,%.6f,%.6f anchor=%.5f,%.5f vertex=%.5f,%.5f taa=%d\n",
                static_cast<unsigned long long>(m_Physics3D->Clock().Ticks), m_CharacterPresentationAlpha,
                body.x, body.y, body.z, camera.x, camera.y, camera.z, anchor.x, anchor.y,
                vertex.x, vertex.y, int(frame.Presentation.TemporalAA));
            break;
        }
    }

    void Scene::DrawPhysics3D()
    {
        if (!m_Physics3D) return;
        for (auto handle : m_Registry.view<StaticCollider3DComponent>())
        {
            Entity entity(handle, this);
            if (const auto* lines = m_Physics3D->StaticLines(entity.GetUUID()))
            {
                const auto layer = entity.GetComponent<StaticCollider3DComponent>().Layer;
                const auto color = layer == CollisionLayer3D::Solid
                    ? glm::vec4(.34f, .49f, .65f, 1) : glm::vec4(.72f, .45f, .82f, 1);
                glm::mat4 pose(1);
                if (m_Physics3D->MovingBody(entity.GetUUID()))
                    pose = GetRenderWorldTransform(entity) * glm::inverse(m_Static3DTransforms.at(entity.GetUUID()));
                for (const auto& line : *lines)
                    Renderer2D::DrawLine(glm::vec3(pose * glm::vec4(line.Start, 1)), glm::vec3(pose * glm::vec4(line.End, 1)), color);
            }
        }
        for (auto handle : m_Registry.view<CapsuleProbe3DComponent>())
        {
            Entity entity(handle, this);
            const auto* probe = m_Physics3D->Capsule(entity.GetUUID());
            if (!probe) continue;
            const auto yellow = glm::vec4(1, .72f, .25f, 1);
            const auto mint = glm::vec4(.24f, 1, .67f, 1);
            const auto pink = glm::vec4(1, .36f, .59f, 1);
            DrawCapsule(probe->Feet, probe->Ground == CapsuleState3D::Support::Grounded ? mint : yellow);
            const auto start = probe->Feet + glm::vec3(0, .85f, 0);
            Renderer2D::DrawLine(start, start + 13.f * probe->Requested, yellow);
            const auto end = start + glm::vec3(0, .08f, 0);
            Renderer2D::DrawLine(end, end + 13.f * probe->Resolved, mint);
            if (uint64_t(probe->GroundEntity))
                Renderer2D::DrawLine(probe->GroundPoint, probe->GroundPoint + .65f * probe->GroundNormal, mint);
            const auto ray = probe->Feet + glm::vec3(.42f, .8f, 0);
            if (const auto hit = m_Physics3D->RayCast(ray, {0, -2, 0}))
            {
                Renderer2D::DrawLine(ray, hit->Position, pink);
                Renderer2D::DrawLine(hit->Position, hit->Position + .45f * hit->Normal, pink);
            }
            const auto sweep = start + glm::vec3(-.42f, 0, 0);
            if (const auto hit = m_Physics3D->SweepSphere(.15f, sweep, {0, -2, 0}))
            {
                const auto cyan = glm::vec4(.30f, .85f, 1, 1);
                Renderer2D::DrawLine(sweep, hit->Position, cyan);
                Renderer2D::DrawLine(hit->Position, hit->Position + .45f * hit->Normal, cyan);
            }
        }
    }

    void Scene::DrawPhysics3DHUD()
    {
        if (!m_Physics3D || !m_ViewportWidth || !m_ViewportHeight) return;
        unsigned line = 0;
        for (auto handle : m_Registry.view<CharacterControllerComponent>())
        {
            Entity entity(handle, this);
            if (!entity.GetComponent<CharacterControllerComponent>().ShowDiagnostics) continue;
            const auto* capsule = m_Physics3D->Capsule(entity.GetUUID());
            CharacterMotion motion;
            if (!capsule || !GetCharacterMotion(entity, motion)) continue;
            std::string clip, planar;
            if (const auto* playback = CharacterGraphForDiagnostics(entity.GetUUID()))
            {
                const auto sample = playback->Inspect();
                const auto& graph = playback->Graph();
                clip = fmt::format("{} / {}", graph.Definition.States[sample.Active].Name,
                                   graph.Clips[sample.Active]->Info().Name);
                if (playback->ExtractsRootMotion())
                {
                    clip += fmt::format("  @ {:.2f} s", sample.SourceTime);
                    planar = fmt::format("{}{}  |  XZ cm / yaw deg  |  req {:+.2f}, {:+.2f}, {:+.2f}  |  resolved {:+.2f}, {:+.2f}, {:+.2f}",
                        motion.RootDriven ? "Extract XZ + Yaw" : "In Place", motion.Blocked ? " / Blocked" : "",
                        motion.RequestedPlanar.x * 100, motion.RequestedPlanar.z * 100, glm::degrees(motion.RequestedYaw),
                        motion.ResolvedPlanar.x * 100, motion.ResolvedPlanar.z * 100, glm::degrees(motion.ResolvedYaw));
                }
                if (sample.Transitioning)
                    clip += fmt::format(" to {} ({:.0f}%)", graph.Definition.States[sample.Destination].Name,
                                        sample.Weight * 100);
            }
            const char* contactPhase = motion.LocomotionGrounded ? "Locomotion" : "Air recovery";
            const auto status = fmt::format("{}  |  {:.2f} m/s  |  Jolt {} / {}{}  |  Jump {}  Land {}",
                entity.GetName(), std::hypot(motion.Velocity.x, motion.Velocity.z), GroundLabel(motion.Ground), contactPhase,
                capsule->RecentCeilingTicks ? " / Ceiling" : "", motion.JumpTick, motion.LandTick);
            const float aspect = float(m_ViewportWidth) / float(m_ViewportHeight);
            Renderer2D::BeginScene(glm::ortho(0.f, aspect, 0.f, 1.f));
            Renderer2D::TextParams text;
            text.Color = glm::vec4(.9f, .95f, 1.f, 1.f);
            auto transform = glm::scale(glm::translate(glm::mat4(1), glm::vec3(.032f, .95f - .077f * float(line), 0)),
                                        glm::vec3(.031f));
            Renderer2D::DrawString(status, Font::GetDefault(), transform, text);
            transform[3].y -= .034f;
            Renderer2D::DrawString(clip, Font::GetDefault(), transform, text);
            if (!planar.empty())
            {
                transform[3].y -= .034f;
                transform = glm::scale(transform, glm::vec3(.78f));
                Renderer2D::DrawString(planar, Font::GetDefault(), transform, text);
                ++line;
            }
            Renderer2D::EndScene();
            ++line;
        }
        for (auto handle : m_Registry.view<CapsuleProbe3DComponent>())
        {
            Entity entity(handle, this);
            const auto error = GetPhysics3DDiagnostic(entity);
            const auto* probe = m_Physics3D->Capsule(entity.GetUUID());
            const auto& clock = m_Physics3D->Clock();
            std::string status = error;
            if (status.empty() && probe)
                status = fmt::format("{}{}  |  Tick {}  |  Dropped {:.0f} ms",
                                     GroundLabel(probe->Ground), probe->RecentCeilingTicks ? " / Ceiling contact" : "",
                                     clock.Ticks, clock.DroppedSeconds * 1000);
            auto movement = [](glm::vec3 delta) {
                return fmt::format("{:+.3f}, {:+.3f}, {:+.3f}", delta.x, delta.y, delta.z);
            };
            const auto detail = probe ? fmt::format("Requested  {}    Resolved  {}  m/tick",
                                                     movement(probe->Requested), movement(probe->Resolved)) : std::string{};
            const float aspect = float(m_ViewportWidth) / float(m_ViewportHeight);
            Renderer2D::BeginScene(glm::ortho(0.f, aspect, 0.f, 1.f));
            const auto font = Font::GetDefault();
            const auto label = [&](const std::string& value, float y, float size, glm::vec4 color) {
                Renderer2D::TextParams text;
                text.Color = color;
                const auto transform = glm::scale(glm::translate(glm::mat4(1), glm::vec3(.035f, y, 0)),
                                                  glm::vec3(size));
                Renderer2D::DrawString(value, font, transform, text);
            };
            const bool review = entity.GetComponent<CapsuleProbe3DComponent>().ReviewControls;
            label(entity.GetName() + (review ? "    WASD move   Space jump   R restart" : ""), .95f, .033f, glm::vec4(1));
            label(status, .905f, .027f, glm::vec4(.53f, 1, .78f, 1));
            label(detail, .866f, .025f, glm::vec4(.85f, .89f, 1, 1));
            label("Amber request   Mint resolution / support   Pink ray   Cyan sweep", .035f, .024f,
                  glm::vec4(.86f, .90f, 1, 1));
            Renderer2D::EndScene();
            break;
        }
    }
}
