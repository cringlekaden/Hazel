#include "hzpch.h"
#include "BodyAdmission.h"
#include <spdlog/fmt/fmt.h>

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/PhysicsStepListener.h>
#include <Jolt/Physics/StateRecorderImpl.h>
#include <Jolt/RegisterTypes.h>

#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace Hazel {
    namespace {
        constexpr JPH::uint MaxBodies = 16384;
        constexpr float Gravity = 9.81f;
        constexpr unsigned MaxContactIntervals = 64;
        constexpr float ContactTravel = .05f;
        constexpr JPH::ObjectLayer TrajectoryLayer = 3;
        constexpr uint32_t CharacterSolidLayers = CollisionSolid3D | (1u << TrajectoryLayer);
        constexpr JPH::BroadPhaseLayer StaticBroadPhase{0};

        class Registration
        {
        public:
            Registration()
            {
                static_assert(sizeof(JPH::Real) == sizeof(double));
                if (!JPH::VerifyJoltVersionID()) throw std::logic_error("Incompatible Jolt build configuration");
                JPH::RegisterDefaultAllocator();
                JPH::Factory::sInstance = new JPH::Factory();
                JPH::RegisterTypes();
            }
            ~Registration()
            {
                JPH::UnregisterTypes();
                delete JPH::Factory::sInstance;
                JPH::Factory::sInstance = nullptr;
            }
        };

        class BroadPhase final : public JPH::BroadPhaseLayerInterface
        {
        public:
            JPH::uint GetNumBroadPhaseLayers() const override { return 1; }
            JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer) const override { return StaticBroadPhase; }
        };

        class SolidPairs final : public JPH::ObjectLayerPairFilter, public JPH::ObjectVsBroadPhaseLayerFilter
        {
        public:
            bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override
            {
                return a == JPH::ObjectLayer(CollisionLayer3D::Solid) && a == b;
            }
            bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer) const override
            {
                return layer == JPH::ObjectLayer(CollisionLayer3D::Solid);
            }
        };

        class ReciprocalMasks final : public JPH::GroupFilter
        {
        public:
            bool CanCollide(const JPH::CollisionGroup& a, const JPH::CollisionGroup& b) const override
            {
                return (a.GetGroupID() & b.GetSubGroupID()) && (b.GetGroupID() & a.GetSubGroupID());
            }
        };

        class LayerMask final : public JPH::ObjectLayerFilter
        {
        public:
            explicit LayerMask(uint32_t mask) : m_Mask(mask) {}
            bool ShouldCollide(JPH::ObjectLayer layer) const override { return (m_Mask & (1u << layer)) != 0; }

        private:
            uint32_t m_Mask;
        };

        class IgnoreEntity final : public JPH::BodyFilter
        {
        public:
            explicit IgnoreEntity(const CollisionFilter3D& filter) : m_Entity(filter.Ignore), m_Categories(filter.Categories) {}
            bool ShouldCollideLocked(const JPH::Body& body) const override
            {
                return (body.GetCollisionGroup().GetGroupID() & m_Categories) && (!uint64_t(m_Entity) || body.GetUserData() != uint64_t(m_Entity));
            }

        private:
            UUID m_Entity;
            uint32_t m_Categories;
        };

        JPH::Vec3 ToJolt(glm::vec3 v) { return {v.x, v.y, v.z}; }
        glm::vec3 FromJolt(JPH::Vec3Arg v) { return {v.GetX(), v.GetY(), v.GetZ()}; }

        JPH::RVec3 WorldPoint(glm::dvec3 v) { return {v.x, v.y, v.z}; }
        glm::dvec3 FromWorld(JPH::RVec3Arg v) { return {v.GetX(), v.GetY(), v.GetZ()}; }

        bool Finite(glm::vec3 value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool ValidTrack(const TranslationTrack3D& track, glm::vec3 origin)
        {
            // At this scene extent the single-precision endpoint ULP stays below 1 mm.
            const glm::vec3 extent(8192.f);
            return Finite(track.Offset) && Finite(origin) &&
                glm::all(glm::lessThanEqual(glm::abs(origin), extent)) &&
                glm::all(glm::lessThanEqual(glm::abs(origin + track.Offset), extent)) &&
                (!track.TravelTicks || glm::length(track.Offset) / track.TravelTicks <= MaxContactIntervals * ContactTravel);
        }

        bool ValidCast(glm::vec3 origin, glm::vec3 delta)
        {
            const float distanceSquared = glm::dot(delta, delta);
            return Finite(origin) && Finite(delta) && std::isfinite(distanceSquared) && distanceSquared > 1e-12f;
        }
    }

    struct PhysicsWorld3D::Impl : JPH::PhysicsStepListener
    {
        struct Static
        {
            JPH::BodyID Body;
            bool Sensor;
            uint32_t Category, Mask;
            std::vector<Line> Lines;
        };
        struct RigidSample
        {
            float Time;
            JPH::RVec3 Position;
            JPH::Quat Rotation;
        };
        struct RespondingTrajectory
        {
            JPH::BodyID Source, QueryBody;
            std::vector<RigidSample> Samples;
            JPH::AABox Bounds;
            float Travel = 0;
            JPH::Vec3 LocalCenter = JPH::Vec3::sZero();
            JPH::Vec3 Linear = JPH::Vec3::sZero(), Angular = JPH::Vec3::sZero();
        };
        std::map<UUID, RespondingTrajectory> Trajectories;
        struct ContactPolicy final : JPH::CharacterContactListener
        {
            const JPH::BodyLockInterface* Locks = nullptr;
            const std::map<UUID, RespondingTrajectory>* Trajectories = nullptr;
            UUID FrozenSupport{0}, DescendingSupport{0};
            uint32_t Contacts = 0;
            void OnAdjustBodyVelocity(const JPH::CharacterVirtual*, const JPH::Body& body,
                                      JPH::Vec3& linear, JPH::Vec3& angular) override
            {
                if (body.GetObjectLayer() == TrajectoryLayer)
                {
                    const auto& path = Trajectories->at(UUID(body.GetUserData()));
                    linear = path.Linear;
                    angular = path.Angular;
                }
                if (FrozenSupport && body.GetUserData() == uint64_t(FrozenSupport))
                    linear = angular = JPH::Vec3::sZero();
                else if (DescendingSupport && body.GetUserData() == uint64_t(DescendingSupport))
                    linear.SetY(0);
            }
            void OnContactSolve(const JPH::CharacterVirtual*, const JPH::BodyID&, const JPH::SubShapeID&,
                JPH::RVec3Arg, JPH::Vec3Arg, JPH::Vec3Arg, const JPH::PhysicsMaterial*, JPH::Vec3Arg, JPH::Vec3&) override
            {
                ++Contacts;
            }
            void Configure(const JPH::BodyID& id, JPH::Vec3Arg normal, JPH::CharacterContactSettings& settings)
            {
                settings.mCanReceiveImpulses = false;
                JPH::BodyLockRead lock(*Locks, id);
                if (!lock.Succeeded() || !lock.GetBody().IsKinematic()) return;
                const auto& body = lock.GetBody();
                const auto velocity = body.GetObjectLayer() == TrajectoryLayer ?
                    Trajectories->at(UUID(body.GetUserData())).Linear : body.GetLinearVelocity();
                // A tangentially translating face imposes no normal velocity.
                // Tangential transport is supplied once through support ownership.
                if (!velocity.IsNearZero() && std::abs(velocity.Dot(normal)) <= 1e-5f * velocity.Length())
                    settings.mCanPushCharacter = false;
            }
            void OnContactAdded(const JPH::CharacterVirtual*, const JPH::BodyID& id, const JPH::SubShapeID&,
                JPH::RVec3Arg, JPH::Vec3Arg normal, JPH::CharacterContactSettings& settings) override
            {
                Configure(id, normal, settings);
            }
            void OnContactPersisted(const JPH::CharacterVirtual*, const JPH::BodyID& id, const JPH::SubShapeID&,
                JPH::RVec3Arg, JPH::Vec3Arg normal, JPH::CharacterContactSettings& settings) override
            {
                Configure(id, normal, settings);
            }
        } Contacts;
        // Jolt calls this under body locks. Cache only value identities here.
        // The scene uses single-threaded jobs and drains after TickWorld.
        struct BodyContacts final : JPH::ContactListener
        {
            using Pair = std::pair<UUID, UUID>;
            std::map<JPH::SubShapeIDPair, Pair> Features;
            std::map<Pair, unsigned> Counts;
            std::vector<BodyContactEvent> Events;
            void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold,
                                JPH::ContactSettings&) override
            {
                const auto first = a.GetUserData(), second = b.GetUserData();
                const Pair pair{std::min(first, second), std::max(first, second)};
                const JPH::SubShapeIDPair feature(a.GetID(), manifold.mSubShapeID1, b.GetID(), manifold.mSubShapeID2);
                if (Features.emplace(feature, pair).second && ++Counts[pair] == 1)
                    Events.push_back({pair.first, pair.second, true});
            }
            void OnContactRemoved(const JPH::SubShapeIDPair& feature) override
            {
                const auto it = Features.find(feature);
                if (it == Features.end()) return;
                const auto pair = it->second;
                Features.erase(it);
                const auto count = Counts.find(pair);
                if (--count->second == 0)
                {
                    Counts.erase(count);
                    Events.push_back({pair.first, pair.second, false});
                }
            }
            void Forget(UUID entity)
            {
                for (auto i = Features.begin(); i != Features.end();)
                    if (i->second.first == entity || i->second.second == entity)
                    {
                        Counts.erase(i->second);
                        i = Features.erase(i);
                    }
                    else ++i;
                Events.erase(std::remove_if(Events.begin(), Events.end(), [entity](const auto& event) {
                    return event.First == entity || event.Second == entity;
                }), Events.end());
            }
        } RigidContacts;
        PhysicsWorld3D::Work Work;
        struct QueryCounter final : JPH::BroadPhaseLayerFilter
        {
            mutable uint32_t Traversals = 0;
            bool ShouldCollide(JPH::BroadPhaseLayer) const override { ++Traversals; return true; }
        } QueryLayer;
        struct Moving
        {
            TranslationTrack3D Track;
            glm::vec3 Spawn, Origin;
            BodyPosition3D Position;
            JPH::BodyID Body;
            uint64_t Phase = 0;
            std::optional<glm::vec3> PendingOrigin, PendingTarget;
            glm::dvec3 TickTarget{0};
        };
        std::map<UUID, Moving> Movers;
        struct Dynamic
        {
            JPH::BodyID Body;
            BodyPosition3D Position;
            glm::vec3 Spawn;
            JPH::Quat SpawnRotation;
            bool StartAwake, AllowSleep;
            std::vector<std::pair<BodyCommand3D, glm::vec3>> Commands;
        };
        std::map<UUID, Dynamic> Dynamics;
        struct Probe
        {
            JPH::Ref<JPH::CharacterVirtual> Character;
            glm::vec3 Spawn{0}, Velocity{0};
            CapsuleState3D State, Pending;
            glm::vec3 CarryVelocity{0};
            UUID Support{0};
            float VerticalSpeed = 0;
            std::set<UUID> Sensors;
            uint32_t Mask = UINT32_MAX, Category = 0;
            bool Jump = false, Suspended = false;
            std::vector<float> Times;
            size_t Interval = 0;

            bool CanJump() const
            {
                return State.Ground == CapsuleState3D::Support::Grounded && VerticalSpeed <= 0;
            }
        };

        struct CharacterFilter final : JPH::BodyFilter
        {
            CharacterFilter(const Impl& world, const Probe& probe, UUID actor)
                : CharacterFilter(world, probe.Mask, probe.Category, actor) {}
            CharacterFilter(const Impl& world, uint32_t mask, uint32_t category, UUID actor)
                : World(world), Mask(mask), Category(category), Actor(actor) {}
            bool ShouldCollideLocked(const JPH::Body& body) const override
            {
                const UUID id(body.GetUserData());
                const auto found = World.Statics.find(id);
                if (body.IsDynamic() && World.Trajectories.count(id)) return false;
                return id != Actor && found != World.Statics.end() &&
                    (found->second.Category & Mask) && (found->second.Mask & Category);
            }
            const Impl& World;
            uint32_t Mask, Category;
            UUID Actor;
        };
        JPH::Ref<JPH::CharacterVirtual> Trial;
        JPH::StateRecorderImpl Saved;
        JPH::Ref<ReciprocalMasks> Groups = new ReciprocalMasks;
        BroadPhase BroadLayers;
        SolidPairs Pairs;
        JPH::PhysicsSystem System;
        JPH::TempAllocatorImpl Scratch{4 * 1024 * 1024};
        JPH::JobSystemSingleThreaded Jobs{JPH::cMaxPhysicsJobs};
        size_t SensorCount = 0;
        std::map<UUID, Static> Statics;
        std::map<UUID, Probe> Probes;
        std::map<UUID, std::set<UUID>> BodySensors;
        bool WithinSupportFootprint(const JPH::CharacterVirtual& character) const
        {
            // CharacterVirtual may retain a predictive contact in its padding.
            // Once the physical capsule's horizontal disc clears the body's
            // completed bounds there is no surface underneath it to provide carry.
            const auto mover = Movers.find(UUID(character.GetGroundUserData()));
            const auto path = Trajectories.find(UUID(character.GetGroundUserData()));
            if (mover == Movers.end() && path == Trajectories.end()) return true;
            JPH::BodyLockRead lock(System.GetBodyLockInterface(),
                mover != Movers.end() ? mover->second.Body : path->second.QueryBody);
            if (!lock.Succeeded()) return false;
            const auto& bounds = lock.GetBody().GetWorldSpaceBounds();
            const auto p = character.GetPosition();
            const double x = p.GetX() - std::clamp(p.GetX(), double(bounds.mMin.GetX()), double(bounds.mMax.GetX()));
            const double z = p.GetZ() - std::clamp(p.GetZ(), double(bounds.mMin.GetZ()), double(bounds.mMax.GetZ()));
            return x*x + z*z <= double(CapsuleRadius) * CapsuleRadius;
        }

        // Jolt's broadphase contains beginning poses. Pad the search by the
        // longest translation, then test each reciprocal candidate's swept box.
        // An admitted mover can push the capsule into another mover this tick.
        unsigned CharacterIntervals(Probe& probe, float longest, float dt)
        {
            if (longest == 0 || (longest <= ContactTravel && Trajectories.empty()) || probe.Pending.Obstructed) return 1;
            const auto feet = JPH::Vec3(probe.Character->GetPosition());
            JPH::AABox reach(feet, feet + JPH::Vec3(0, CapsuleHeight, 0));
            const float intent = (glm::length(probe.Velocity) + std::abs(probe.VerticalSpeed)) * dt;
            // Includes the stair probe, floor snap, predictive contacts and box rounding.
            reach.ExpandBy(JPH::Vec3::sReplicate(CapsuleRadius + StepHeight + .12f + intent));
            std::set<UUID> admitted;
            unsigned intervals = 1;
            for (;;)
            {
                JPH::AABox search = reach;
                search.ExpandBy(JPH::Vec3::sReplicate(longest + .001f));
                JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> hits;
                System.GetBroadPhaseQuery().CollideAABox(search, hits, QueryLayer, LayerMask(CharacterSolidLayers));
                float additionalReach = 0;
                std::vector<std::pair<UUID, float>> additions;
                for (const auto bodyID : hits.mHits)
                {
                    JPH::BodyLockRead lock(System.GetBodyLockInterface(), bodyID);
                    if (!lock.Succeeded() || !lock.GetBody().IsKinematic()) continue;
                    const UUID id(lock.GetBody().GetUserData());
                    if (admitted.count(id)) continue;
                    const auto& collider = Statics.at(id);
                    if (!(collider.Category & probe.Mask) || !(collider.Mask & probe.Category)) continue;
                    if (lock.GetBody().GetObjectLayer() == TrajectoryLayer)
                    {
                        const auto& path = Trajectories.at(id);
                        if (path.Bounds.Overlaps(reach) || id == probe.Support)
                        {
                            additions.emplace_back(id, path.Travel);
                            if (path.Travel > 0)
                                for (size_t i = 1; i + 1 < path.Samples.size(); ++i)
                                    probe.Times.push_back(path.Samples[i].Time);
                        }
                        continue;
                    }
                    const auto& mover = Movers.at(id);
                    const glm::vec3 delta(mover.TickTarget - mover.Position.PreviousPosition);
                    const auto& bounds = lock.GetBody().GetWorldSpaceBounds();
                    const auto travel = ToJolt(delta);
                    JPH::AABox swept = bounds;
                    swept.Encapsulate(JPH::AABox(bounds.mMin + travel, bounds.mMax + travel));
                    if (!swept.Overlaps(reach) && id != probe.Support) continue;
                    additions.emplace_back(id, glm::length(delta));
                }
                std::sort(additions.begin(), additions.end());
                for (const auto& [id, distance] : additions)
                {
                    admitted.insert(id);
                    additionalReach += distance;
                    while (intervals < MaxContactIntervals && intervals * ContactTravel < distance)
                        intervals *= 2;
                }
                if (additionalReach == 0 || (intervals == MaxContactIntervals && Trajectories.empty())) return intervals;
                reach.ExpandBy(JPH::Vec3::sReplicate(additionalReach));
            }
        }

        bool CreateTrajectory(UUID id, JPH::BodyID source)
        {
            auto& bodies = System.GetBodyInterface();
            const auto shape = bodies.GetShape(source);
            JPH::BodyCreationSettings query(shape, bodies.GetPosition(source), bodies.GetRotation(source),
                                            JPH::EMotionType::Kinematic, TrajectoryLayer);
            query.mUserData = uint64_t(id);
            const auto proxy = bodies.CreateAndAddBody(query, JPH::EActivation::DontActivate);
            if (proxy.IsInvalid()) return false;
            auto& path = Trajectories[id];
            path.Source = source;
            path.LocalCenter = shape->GetCenterOfMass();
            path.QueryBody = proxy;
            return true;
        }

        void BeginTrajectories()
        {
            if (Probes.empty()) return;
            auto& bodies = System.GetBodyInterface();
            for (auto& [id, path] : Trajectories)
            {
                const auto position = bodies.GetPosition(path.Source);
                const auto rotation = bodies.GetRotation(path.Source);
                bodies.SetPositionAndRotation(path.QueryBody, position, rotation, JPH::EActivation::DontActivate);
                path.Samples.clear();
                path.Samples.push_back({0, bodies.GetCenterOfMassPosition(path.Source), rotation});
                path.Bounds = bodies.GetTransformedShape(path.Source).GetWorldSpaceBounds();
                path.Travel = 0;
            }
        }

        float SegmentStart = 0, StepFraction = 0;
        unsigned StepIndex = 0;
        void OnStep(const JPH::PhysicsStepListenerContext&) override
        {
            if (StepIndex)
                RecordTrajectories(SegmentStart + StepIndex * StepFraction, System.GetBodyInterfaceNoLock());
            ++StepIndex;
        }

        void RecordTrajectories(float end, const JPH::BodyInterface& bodies)
        {
            if (Probes.empty()) return;
            for (auto& [id, path] : Trajectories)
            {
                const auto position = bodies.GetCenterOfMassPosition(path.Source);
                const auto& last = path.Samples.back();
                const auto bounds = bodies.GetTransformedShape(path.Source).GetWorldSpaceBounds();
                const auto rotation = bodies.GetRotation(path.Source);
                JPH::Vec3 axis;
                float angle;
                (rotation * last.Rotation.Conjugated()).GetAxisAngle(axis, angle);
                const float extent = bounds.GetExtent().Length();
                const float distance = float((position - last.Position).Length()) + extent * std::abs(angle);
                path.Travel = std::max(path.Travel, distance / (end - last.Time));
                path.Bounds.Encapsulate(bounds);
                path.Samples.push_back({end, position, rotation});
            }
        }

        void SampleTrajectories(float time, float dt)
        {
            if (Probes.empty()) return;
            auto& bodies = System.GetBodyInterface();
            for (auto& [id, path] : Trajectories)
            {
                if (path.Travel == 0)
                {
                    path.Linear = path.Angular = JPH::Vec3::sZero();
                    continue;
                }
                const auto& samples = path.Samples;
                auto it = std::upper_bound(samples.begin() + 1, samples.end(), time,
                    [](float t, const RigidSample& point) { return t < point.Time; });
                if (it == samples.end()) --it;
                const auto& before = *(it - 1);
                const float span = it->Time - before.Time;
                const float alpha = (time - before.Time) / span;
                const auto delta = it->Position - before.Position;
                const auto rotation = before.Rotation.SLERP(it->Rotation, alpha);
                bodies.SetPositionAndRotation(path.QueryBody, before.Position + delta * double(alpha) - rotation * path.LocalCenter,
                    rotation, JPH::EActivation::DontActivate);
                path.Linear = JPH::Vec3(delta) / (span * dt);
                JPH::Vec3 axis;
                float angle;
                (it->Rotation * before.Rotation.Conjugated()).GetAxisAngle(axis, angle);
                path.Angular = axis * (angle / (span * dt));
            }
        }

        glm::vec3 SupportVelocity(UUID support) const
        {
            const auto track = Movers.find(support);
            if (track != Movers.end()) return FromJolt(System.GetBodyInterface().GetLinearVelocity(track->second.Body));
            const auto path = Trajectories.find(support);
            return path == Trajectories.end() ? glm::vec3(0) : FromJolt(path->second.Linear);
        }

        void IntegrateBodies(float dt, float longest)
        {
            // Record rigid hit times and the maximum subsequent travel that
            // keeps the translating face inside the responding shape for CCD.
            std::vector<std::pair<float, float>> impacts;
            auto& bodies = System.GetBodyInterface();
            if (longest > 0 && System.GetBodyStats().mNumBodiesDynamic)
            {
                struct TrackCast
                {
                    JPH::TransformedShape Shape;
                    JPH::CollisionGroup Group;
                    JPH::Vec3 Travel;
                };
                std::vector<TrackCast> tracks;
                for (const auto& [id, mover] : Movers)
                {
                    const auto travel = ToJolt(glm::vec3(mover.TickTarget - mover.Position.PreviousPosition));
                    if (travel.IsNearZero() || bodies.GetObjectLayer(mover.Body) != JPH::ObjectLayer(CollisionLayer3D::Solid)) continue;
                    const auto& collider = Statics.at(id);
                    tracks.push_back({bodies.GetTransformedShape(mover.Body),
                                      JPH::CollisionGroup(Groups, collider.Category, collider.Mask), travel});
                }
                JPH::BodyIDVector ids;
                System.GetBodies(ids);
                for (const auto receiver : ids)
                {
                    JPH::BodyLockRead lock(System.GetBodyLockInterface(), receiver);
                    if (!lock.Succeeded()) continue;
                    const auto& body = lock.GetBody();
                    if (!body.IsDynamic() || body.IsSensor() || body.GetObjectLayer() != JPH::ObjectLayer(CollisionLayer3D::Solid)) continue;
                    const auto destination = body.GetTransformedShape();
                    const auto receiverTravel = body.GetLinearVelocity() * dt;
                    for (const auto& [shape, group, travel] : tracks)
                    {
                        if (!group.CanCollide(body.GetCollisionGroup())) continue;
                        const JPH::RShapeCast cast(shape.mShape, shape.GetShapeScale(), shape.GetCenterOfMassTransform(),
                                                   travel - receiverTravel);
                        auto swept = cast.mShapeWorldBounds;
                        swept.Encapsulate(JPH::AABox(swept.mMin + cast.mDirection, swept.mMax + cast.mDirection));
                        if (!swept.Overlaps(body.GetWorldSpaceBounds())) continue;
                        ++Work.RigidCasts;
                        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> hit;
                        destination.CastShape(cast, {}, shape.mShapePositionCOM, hit);
                        if (hit.HadHit())
                        {
                            const float radius = destination.mShape->GetInnerRadius();
                            impacts.emplace_back(std::clamp(hit.mHit.mFraction, 0.f, 1.f),
                                                 std::max(radius, ContactTravel) / travel.Length());
                        }
                    }
                }
            }
            std::sort(impacts.begin(), impacts.end());
            float elapsed = 0, maxFraction = 1;
            const auto advance = [&](float end)
            {
                const int steps = std::max(1, int(std::ceil((end - elapsed) / maxFraction)));
                if (steps > 1)
                {
                    SegmentStart = elapsed;
                    StepFraction = (end - elapsed) / steps;
                    StepIndex = 0;
                    System.AddStepListener(this);
                }
                const auto error = System.Update(end * dt - elapsed * dt, steps, &Scratch, &Jobs);
                if (steps > 1) System.RemoveStepListener(this);
                if (error != JPH::EPhysicsUpdateError::None)
                    throw std::runtime_error("Jolt rigid update exceeded scene capacity");
                RecordTrajectories(end, bodies);
                ++this->Work.RigidUpdates;
                this->Work.RigidCollisionSteps += steps;
                elapsed = end;
            };
            // Jolt's speculative contact range covers hits within this much
            // travel of a boundary. Coalesce them to avoid near-zero solver dt.
            const float merge = longest > 0 ? std::min(.01f, .001f / longest) : 0.f;
            for (const auto& [fraction, limit] : impacts)
            {
                if (fraction > elapsed + merge && fraction < 1 - merge) advance(fraction);
                maxFraction = std::min(maxFraction, limit);
            }
            advance(1);
        }

        void DetachRiders(UUID id)
        {
            for (auto& [actor, probe] : Probes)
                if (probe.State.GroundEntity == id)
                {
                    probe.State.GroundEntity = UUID(0);
                    probe.State.Ground = CapsuleState3D::Support::Airborne;
                    probe.State.SupportDisplacement = glm::vec3(0);
                }
        }

    };

    unsigned PhysicsClock3D::Advance(double seconds, bool singleStep)
    {
        unsigned consumed = 1;
        if (!singleStep)
        {
            if (!std::isfinite(seconds) || seconds <= 0)
                return 0;
            const double elapsed = m_Remainder + seconds;
            const double complete = std::floor((elapsed + 1e-10) * 60.0);
            consumed = unsigned(std::min(complete, double(MaxCatchUp)));
            if (complete > MaxCatchUp)
                DroppedSeconds += (complete - MaxCatchUp) * Interval;
            m_Remainder = std::max(0.0, elapsed - complete * Interval);
        }
        Ticks += consumed;
        return consumed;
    }

    float PhysicsClock3D::PresentationAlpha() const
    {
        return float(std::clamp(m_Remainder / Interval, 0., 1.));
    }

    static void EnsureRegistration()
    {
        static Registration registration;
    }

    PhysicsWorld3D::PhysicsWorld3D()
    {
        EnsureRegistration();
        m_Impl = std::make_unique<Impl>();
        m_Impl->System.Init(MaxBodies, 0, MaxBodies, 1024, m_Impl->BroadLayers, m_Impl->Pairs, m_Impl->Pairs);
        m_Impl->Contacts.Trajectories = &m_Impl->Trajectories;
        m_Impl->Contacts.Locks = &m_Impl->System.GetBodyLockInterface();
        m_Impl->System.SetContactListener(&m_Impl->RigidContacts);
        m_Impl->System.SetGravity({0, -Gravity, 0});
    }

    PhysicsWorld3D::~PhysicsWorld3D()
    {
        m_Impl->Trial = nullptr;
        m_Impl->Probes.clear();
        while (!m_Impl->Statics.empty())
            RemoveBody(m_Impl->Statics.begin()->first);
    }

    bool PhysicsWorld3D::IsRigid(const glm::mat4& world)
    {
        constexpr float tolerance = 0.0005f;
        for (int col = 0; col < 4; ++col)
        {
            if (!Finite(glm::vec3(world[col])) || !std::isfinite(world[col].w) ||
                std::abs(world[col].w - (col == 3 ? 1.f : 0.f)) > tolerance)
                return false;
        }
        const glm::mat3 basis(world);
        if (std::abs(glm::determinant(basis) - 1.f) > tolerance)
            return false;
        const auto gram = glm::transpose(basis) * basis;
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b)
                if (std::abs(gram[a][b] - (a == b ? 1.f : 0.f)) > tolerance)
                    return false;
        return true;
    }

    static std::string PrepareBodyShape(const StaticCollider3DComponent& collider, const glm::mat4& world,
                                        JPH::ShapeRefC& shape, std::vector<PhysicsWorld3D::Line>* lines)
    {
        if (!PhysicsWorld3D::IsRigid(world))
            return "Static collider requires a rigid transform. Author box dimensions or hull points instead of scale.";
        if (unsigned(collider.Layer) > unsigned(CollisionLayer3D::Sensor))
            return "Unknown collision layer";

        const bool dynamic = collider.Motion == BodyMotion3D::Dynamic;
        const bool moving = collider.Motion == BodyMotion3D::Kinematic || collider.Translation.TravelTicks != 0;
        if (unsigned(collider.Motion) > unsigned(BodyMotion3D::Dynamic) ||
            unsigned(collider.Primitive) > unsigned(Primitive3D::Capsule))
            return "Unknown 3D motion or primitive";
        if (dynamic && (moving || collider.Layer != CollisionLayer3D::Solid))
            return "Dynamic bodies require a solid shape and exclusive motion ownership";
        if (!std::isfinite(collider.Friction) || collider.Friction < 0 || !std::isfinite(collider.Restitution) ||
            collider.Restitution < 0 || collider.Restitution > 1)
            return "Friction must be nonnegative and restitution must be in [0,1]";
        if (dynamic && (!std::isfinite(collider.Mass) || collider.Mass <= 0 ||
            !std::isfinite(collider.LinearDamping) || collider.LinearDamping < 0 ||
            !std::isfinite(collider.AngularDamping) || collider.AngularDamping < 0 || !std::isfinite(collider.GravityFactor)))
            return "Dynamic mass must be positive, damping nonnegative and gravity finite";
        if (moving && !ValidTrack(collider.Translation, glm::vec3(world[3])))
            return "Kinematic track endpoints must be within 8192 m of origin and travel at most 3.2 m per tick";
        EnsureRegistration();
        auto addLine = [&](glm::vec3 a, glm::vec3 b) {
            if (lines && collider.ShowShape)
                lines->push_back({glm::vec3(world * glm::vec4(a, 1)), glm::vec3(world * glm::vec4(b, 1))});
        };
        if (collider.Primitive != Primitive3D::Box)
        {
            if (!collider.Hull.empty() || !std::isfinite(collider.Radius) || collider.Radius < .005f)
                return "Round primitives require a finite radius of at least 0.005 m and an empty hull";
            const bool capsule = collider.Primitive == Primitive3D::Capsule;
            const float half = capsule ? collider.HalfCylinder : 0;
            if (!std::isfinite(half) || (capsule && half <= 0)) return "Capsule half-cylinder height must be positive";
            if (capsule) shape = new JPH::CapsuleShape(half, collider.Radius);
            else shape = new JPH::SphereShape(collider.Radius);
            if (lines && collider.ShowShape)
                for (unsigned plane = 0; plane < 3; ++plane)
                    for (int i = 0; i < 32; ++i)
                    {
                        const auto point = [&](int j)
                        {
                            const float t = float(j) * 6.283185307f / 32.f;
                            glm::vec3 v(0);
                            v[plane] = collider.Radius * std::cos(t);
                            v[(plane+1)%3] = collider.Radius * std::sin(t);
                            v.y += v.y >= 0 ? half : -half;
                            return v;
                        };
                        addLine(point(i), point(i+1));
                    }
        }
        else if (collider.Hull.empty())
        {
            const auto h = collider.HalfExtents;
            if (!Finite(h) || glm::any(glm::lessThan(h, glm::vec3(0.005f))))
                return "Box half extents must be finite and at least 0.005 m";
            shape = new JPH::BoxShape(ToJolt(h), 0.0f);
            for (unsigned corner = 0; corner < 8; ++corner)
            {
                glm::vec3 start;
                for (unsigned axis = 0; axis < 3; ++axis)
                    start[axis] = (corner & (1u << axis)) ? h[axis] : -h[axis];
                for (unsigned axis = 0; axis < 3; ++axis)
                    if ((corner & (1u << axis)) == 0)
                    {
                        auto end = start;
                        end[axis] = h[axis];
                        addLine(start, end);
                    }
            }
        }
        else
        {
            if (collider.Hull.size() < 4 || collider.Hull.size() > StaticCollider3DComponent::MaxHullPoints)
                return "Convex hull requires 4–64 points";
            JPH::Array<JPH::Vec3> points;
            for (auto point : collider.Hull)
            {
                if (!Finite(point)) return "Nonfinite convex hull point";
                points.push_back(ToJolt(point));
            }
            auto cooked = JPH::ConvexHullShapeSettings(points, 0.0f).Create();
            if (cooked.HasError()) return std::string("Hull: ") + cooked.GetError().c_str() + ". Use four or more non-coplanar points.";
            shape = cooked.Get();
            const auto& hull = static_cast<const JPH::ConvexHullShape&>(*shape);
            if (hull.GetNumFaces() < 4 || !std::isfinite(hull.GetVolume()) || hull.GetVolume() <= 0)
                return "Convex hull requires non-coplanar points";
            if (lines && collider.ShowShape)
                for (JPH::uint face = 0; face < hull.GetNumFaces(); ++face)
                {
                    std::array<JPH::uint, StaticCollider3DComponent::MaxHullPoints> indices{};
                    const auto count = hull.GetFaceVertices(face, JPH::uint(indices.size()), indices.data());
                    for (JPH::uint i = 0; i < count; ++i)
                    {
                        auto point = [&](JPH::uint n) { return FromJolt(hull.GetPoint(indices[n]) + hull.GetCenterOfMass()); };
                        addLine(point(i), point((i + 1) % count));
                    }
                }
        }

        if (dynamic && shape->GetInnerRadius() < ContactTravel)
            return fmt::format("Dynamic inner radius {:.5g} m is below {:.2f} m. Increase the shape dimensions or use a static collider.",
                               shape->GetInnerRadius(), ContactTravel);
        return {};
    }

    std::string AssessBody(const StaticCollider3DComponent& collider, const glm::mat4& world)
    {
        JPH::ShapeRefC shape;
        return PrepareBodyShape(collider, world, shape, nullptr);
    }

    std::string PhysicsWorld3D::AddBody(UUID id, const StaticCollider3DComponent& collider, const glm::mat4& world)
    {
        if (!uint64_t(id) || m_Impl->Statics.count(id) || m_Impl->Probes.count(id))
            return "Invalid or duplicate collider identity";
        JPH::ShapeRefC shape;
        std::vector<Line> lines;
        auto error = PrepareBodyShape(collider, world, shape, &lines);
        if (!error.empty()) return error;
        const bool dynamic = collider.Motion == BodyMotion3D::Dynamic;
        const bool moving = collider.Motion == BodyMotion3D::Kinematic || collider.Translation.TravelTicks != 0;
        const auto rot = glm::normalize(glm::quat_cast(glm::mat3(world)));
        JPH::BodyCreationSettings settings(shape, WorldPoint(glm::vec3(world[3])), {rot.x, rot.y, rot.z, rot.w},
                                           dynamic ? JPH::EMotionType::Dynamic : moving ? JPH::EMotionType::Kinematic : JPH::EMotionType::Static, JPH::ObjectLayer(collider.Layer));
        settings.mIsSensor = collider.Layer == CollisionLayer3D::Sensor;
        settings.mUserData = uint64_t(id);
        settings.mFriction = collider.Friction;
        settings.mRestitution = collider.Restitution;
        if (dynamic)
        {
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = collider.Mass;
            settings.mLinearDamping = collider.LinearDamping;
            settings.mAngularDamping = collider.AngularDamping;
            settings.mGravityFactor = collider.GravityFactor;
            settings.mAllowSleeping = collider.AllowSleep;
            settings.mMotionQuality = JPH::EMotionQuality::LinearCast;
            settings.mMaxLinearVelocity = MaxContactIntervals * ContactTravel / float(PhysicsClock3D::Interval);
        }
        const auto category = settings.mIsSensor ? BodyCategory3D::Sensor :
            dynamic ? BodyCategory3D::Dynamic : moving ? BodyCategory3D::Kinematic : BodyCategory3D::Static;
        const auto bits = collider.Category ? collider.Category : CategoryBit(category);
        settings.mCollisionGroup = JPH::CollisionGroup(m_Impl->Groups, bits, collider.Mask);
        auto& bodies = m_Impl->System.GetBodyInterface();
        auto [entry, inserted] = m_Impl->Statics.try_emplace(id);
        if (!inserted) return "Duplicate collider identity";
        const auto body = bodies.CreateAndAddBody(settings, dynamic && collider.StartAwake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        if (body.IsInvalid())
        {
            m_Impl->Statics.erase(entry);
            return "3D body capacity exhausted";
        }
        entry->second = {body, settings.mIsSensor, bits, collider.Mask, std::move(lines)};
        if (moving)
        {
            const glm::vec3 origin(world[3]);
            m_Impl->Movers.emplace(id, Impl::Moving{collider.Translation, origin, origin, {origin, origin, origin, origin}, body, 0, {}, {}});
        }
        if (dynamic)
        {
            const glm::vec3 origin(world[3]);
            if (!m_Impl->CreateTrajectory(id, body))
            {
                RemoveBody(id);
                return "3D trajectory body capacity exhausted";
            }
            m_Impl->Dynamics.emplace(id, Impl::Dynamic{body, {origin, origin, origin, origin, rot, rot}, origin,
                settings.mRotation, collider.StartAwake, collider.AllowSleep, {}});
        }
        if (settings.mIsSensor) ++m_Impl->SensorCount;
        return {};
    }

    void PhysicsWorld3D::RemoveBody(UUID id)
    {
        const auto found = m_Impl->Statics.find(id);
        if (found == m_Impl->Statics.end()) return;
        auto& bodies = m_Impl->System.GetBodyInterface();
        if (found->second.Sensor)
        {
            --m_Impl->SensorCount;
            for (auto& probe : m_Impl->Probes) probe.second.Sensors.erase(id);
        }
        m_Impl->BodySensors.erase(id);
        for (auto& [body, sensors] : m_Impl->BodySensors) sensors.erase(id);
        const auto path = m_Impl->Trajectories.find(id);
        if (path != m_Impl->Trajectories.end())
        {
            bodies.RemoveBody(path->second.QueryBody);
            bodies.DestroyBody(path->second.QueryBody);
            m_Impl->Trajectories.erase(path);
        }
        m_Impl->RigidContacts.Forget(id);
        m_Impl->Dynamics.erase(id);
        m_Impl->Movers.erase(id);
        m_Impl->DetachRiders(id);
        bodies.RemoveBody(found->second.Body);
        bodies.DestroyBody(found->second.Body);
        m_Impl->Statics.erase(found);
    }

    std::vector<PhysicsWorld3D::SensorEvent> PhysicsWorld3D::UpdateSensors(uint64_t tick)
    {
        std::vector<SensorEvent> events;
        if (!m_Impl->SensorCount) return events;
        const auto update = [&](UUID actor, const JPH::Shape* shape, JPH::RMat44Arg transform,
                                const Impl::CharacterFilter& filter, std::set<UUID>& previous)
        {
            std::set<UUID> current;
            JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> hits;
            if (shape)
                m_Impl->System.GetNarrowPhaseQuery().CollideShape(shape, JPH::Vec3::sOne(), transform, {},
                    transform.GetTranslation(), hits, {}, LayerMask(CollisionSensor3D), filter);
            for (const auto& hit : hits.mHits)
                current.emplace(m_Impl->System.GetBodyInterface().GetUserData(hit.mBodyID2));
            for (auto id : previous)
                if (!current.count(id)) events.push_back({id, actor, tick, false});
            for (auto id : current)
                if (!previous.count(id)) events.push_back({id, actor, tick, true});
            previous.swap(current);
        };
        for (auto& [actor, probe] : m_Impl->Probes)
            update(actor, probe.Suspended || probe.State.Obstructed ? nullptr : probe.Character->GetShape(),
                   probe.Character->GetCenterOfMassTransform(), Impl::CharacterFilter(*m_Impl, probe, actor), probe.Sensors);
        auto& bodies = m_Impl->System.GetBodyInterface();
        for (const auto& [id, body] : m_Impl->Statics)
        {
            if (bodies.GetMotionType(body.Body) != JPH::EMotionType::Dynamic) continue;
            const auto shape = bodies.GetTransformedShape(body.Body);
            update(id, shape.mShape, shape.GetCenterOfMassTransform(),
                   Impl::CharacterFilter(*m_Impl, body.Mask, body.Category, id), m_Impl->BodySensors[id]);
        }
        return events;
    }

    const std::vector<PhysicsWorld3D::BodyContactEvent>& PhysicsWorld3D::BodyContacts() const
    {
        return m_Impl->RigidContacts.Events;
    }

    void PhysicsWorld3D::OptimizeStatics()
    {
        m_Impl->System.OptimizeBroadPhase();
    }

    std::string PhysicsWorld3D::AddCapsule(UUID id, glm::vec3 feet, uint32_t mask, uint32_t category)
    {
        if (!uint64_t(id) || !Finite(feet) || m_Impl->Statics.count(id) || m_Impl->Probes.count(id))
            return "Invalid or duplicate capsule";
        JPH::CharacterVirtualSettings settings;
        // Impact knots can split a 60 Hz character interval below Jolt's
        // default 100 microsecond cutoff. Keep that part of the commanded move.
        settings.mMinTimeRemaining = 1.e-8f;
        settings.mShape = new JPH::CapsuleShape(CapsuleHeight * 0.5f - CapsuleRadius, CapsuleRadius);
        settings.mShapeOffset = {0, CapsuleHeight * 0.5f, 0};
        settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -CapsuleRadius);
        settings.mMaxSlopeAngle = glm::radians(SlopeDegrees);
        auto& probe = m_Impl->Probes[id];
        probe.Mask = mask;
        probe.Category = category;
        probe.Character = new JPH::CharacterVirtual(&settings, WorldPoint(feet), JPH::Quat::sIdentity(),
                                                    uint64_t(id), &m_Impl->System);
        probe.Character->SetListener(&m_Impl->Contacts);
        probe.Character->SetMass(0);
        if (!m_Impl->Trial)
        {
            m_Impl->Trial = new JPH::CharacterVirtual(&settings, WorldPoint(feet), JPH::Quat::sIdentity(), 0, &m_Impl->System);
            m_Impl->Trial->SetMass(0);
            m_Impl->Trial->SetListener(&m_Impl->Contacts);
        }
        probe.State.Position = probe.State.PreviousPosition = feet;
        probe.State.Feet = probe.Spawn = feet;
        probe.Pending = probe.State;
        return {};
    }

    void PhysicsWorld3D::RemoveCapsule(UUID id)
    {
        m_Impl->Probes.erase(id);
    }

    void PhysicsWorld3D::SetCapsuleSuspended(UUID id, bool suspended)
    {
        const auto found = m_Impl->Probes.find(id);
        if (found != m_Impl->Probes.end())
            found->second.Suspended = suspended;
    }

    bool PhysicsWorld3D::SetIntent(UUID id, glm::vec3 velocity, bool jump)
    {
        const auto found = m_Impl->Probes.find(id);
        if (found == m_Impl->Probes.end() || !Finite(velocity)) return false;
        found->second.Velocity = glm::clamp(glm::vec3(velocity.x, 0, velocity.z), glm::vec3(-30), glm::vec3(30));
        found->second.Jump |= jump;
        return true;
    }

    void PhysicsWorld3D::RequestJump(UUID id)
    {
        const auto found = m_Impl->Probes.find(id);
        if (found != m_Impl->Probes.end()) found->second.Jump = true;
    }

    bool PhysicsWorld3D::CanJump(UUID id) const
    {
        const auto found = m_Impl->Probes.find(id);
        return found != m_Impl->Probes.end() && found->second.CanJump();
    }

    void PhysicsWorld3D::ClearIntent(UUID id)
    {
        const auto found = m_Impl->Probes.find(id);
        if (found == m_Impl->Probes.end()) return;
        found->second.Velocity = glm::vec3(0);
        found->second.Jump = false;
    }

    bool PhysicsWorld3D::RestartCapsule(UUID id)
    {
        const auto found = m_Impl->Probes.find(id);
        if (found == m_Impl->Probes.end()) return false;
        return TeleportCapsule(id, found->second.Spawn);
    }

    bool PhysicsWorld3D::TeleportCapsule(UUID id, glm::vec3 feet)
    {
        const auto found = m_Impl->Probes.find(id);
        if (found == m_Impl->Probes.end() || !Finite(feet)) return false;
        const auto spawn = found->second.Spawn;
        const auto mask = found->second.Mask, category = found->second.Category;
        RemoveCapsule(id);
        if (!AddCapsule(id, feet, mask, category).empty()) return false;
        m_Impl->Probes.at(id).Spawn = spawn;
        return true;
    }

    const CapsuleState3D* PhysicsWorld3D::Capsule(UUID id) const
    {
        const auto found = m_Impl->Probes.find(id);
        return found == m_Impl->Probes.end() ? nullptr : &found->second.State;
    }

    void PhysicsWorld3D::TickCapsule(UUID)
    {
        // Legacy callers follow TickWorld with this hook. TickWorld has already
        // published the full scene, including every capsule.
    }

    const PhysicsWorld3D::Work& PhysicsWorld3D::LastWork() const { return m_Impl->Work; }

    static void FinishCapsule(JPH::CharacterVirtual& character, CapsuleState3D& state,
                              CapsuleState3D::Support previousGround, float& verticalSpeed, bool withinFootprint)
    {
        const auto feet = state.Feet;
        using Ground = JPH::CharacterBase::EGroundState;
        using Support = CapsuleState3D::Support;
        switch (character.GetGroundState())
        {
            case Ground::OnGround: state.Ground = Support::Grounded; break;
            case Ground::OnSteepGround: state.Ground = Support::Steep; break;
            case Ground::NotSupported: state.Ground = Support::Unsupported; break;
            case Ground::InAir: state.Ground = Support::Airborne; break;
        }
        if (!withinFootprint) state.Ground = Support::Airborne;
        state.Landed = previousGround != Support::Grounded && state.Ground == Support::Grounded;
        const bool supported = state.Ground == Support::Grounded || state.Ground == Support::Steep;
        state.GroundNormal = supported ? FromJolt(character.GetGroundNormal()) : glm::vec3(0);
        state.GroundPoint = supported ? glm::vec3(FromWorld(character.GetGroundPosition())) : feet;
        state.GroundEntity = UUID(supported ? character.GetGroundUserData() : 0);
        state.HeadContact = false;
        for (const auto& contact : character.GetActiveContacts())
            if (contact.mHadCollision && !contact.mWasDiscarded && contact.mSurfaceNormal.GetY() < -0.5f)
                state.HeadContact = true;
        if (state.HeadContact)
        {
            state.RecentCeilingTicks = 15;
            if (verticalSpeed > 0) verticalSpeed = 0;
        }
        else if (state.RecentCeilingTicks)
            --state.RecentCeilingTicks;
    }

    void PhysicsWorld3D::TickWorld()
    {
        auto& bodies = m_Impl->System.GetBodyInterface();
        constexpr float dt = float(PhysicsClock3D::Interval);
        unsigned intervals = 1;
        float longest = 0;
        m_Impl->Work = {};
        m_Impl->RigidContacts.Events.clear();
        m_Impl->Contacts.Contacts = 0;
        m_Impl->QueryLayer.Traversals = 0;
        for (auto& [id, mover] : m_Impl->Movers)
        {
            if (mover.PendingOrigin)
            {
                mover.Origin = *mover.PendingOrigin;
                mover.PendingOrigin.reset();
                mover.Phase = 0;
                mover.Position.Previous = mover.Position.Current = mover.Origin;
                mover.TickTarget = mover.Position.PreviousPosition = mover.Position.CurrentPosition = mover.Origin;
                bodies.SetPosition(mover.Body, WorldPoint(mover.Origin), JPH::EActivation::Activate);
                bodies.SetLinearVelocity(mover.Body, JPH::Vec3::sZero());
                m_Impl->DetachRiders(id);
                continue;
            }
            const uint64_t leg = mover.Track.TravelTicks;
            auto target = mover.Position.CurrentPosition;
            if (leg)
            {
                mover.Phase = (mover.Phase + 1) % (2 * leg);
                const auto progress = double(std::min(mover.Phase, 2 * leg - mover.Phase)) / double(leg);
                target = glm::dvec3(mover.Origin) + progress * glm::dvec3(mover.Track.Offset);
            }
            else if (mover.PendingTarget)
            {
                target = *mover.PendingTarget;
                mover.PendingTarget.reset();
            }
            mover.Position.Previous = mover.Position.Current;
            mover.Position.PreviousPosition = mover.Position.CurrentPosition;
            mover.TickTarget = target;
            const float distance = glm::distance(target, mover.Position.PreviousPosition);
            longest = std::max(longest, distance);
            bodies.MoveKinematic(mover.Body, WorldPoint(target), bodies.GetRotation(mover.Body), float(PhysicsClock3D::Interval));
        }
        for (auto& [id, dynamic] : m_Impl->Dynamics)
        {
            const auto body = dynamic.Body;
            auto& pose = dynamic.Position;
            pose.PreviousPosition = pose.CurrentPosition;
            pose.Previous = pose.Current;
            pose.PreviousRotation = pose.CurrentRotation;
            for (const auto& [command, value] : dynamic.Commands)
            {
                switch (command)
                {
                    case BodyCommand3D::SetVelocity: bodies.SetLinearVelocity(body, ToJolt(value)); break;
                    case BodyCommand3D::SetAngularVelocity: bodies.SetAngularVelocity(body, ToJolt(value)); break;
                    case BodyCommand3D::AddImpulse: bodies.AddImpulse(body, ToJolt(value)); break;
                    case BodyCommand3D::Wake: bodies.ActivateBody(body); break;
                    case BodyCommand3D::Sleep: bodies.DeactivateBody(body); break;
                    case BodyCommand3D::Teleport:
                    case BodyCommand3D::Reset:
                    {
                        const bool reset = command == BodyCommand3D::Reset;
                        const auto rotation = reset ? dynamic.SpawnRotation : bodies.GetRotation(body);
                        pose.Previous = reset ? dynamic.Spawn : value;
                        pose.PreviousPosition = pose.Previous;
                        pose.PreviousRotation = {rotation.GetW(), rotation.GetX(), rotation.GetY(), rotation.GetZ()};
                        bodies.SetPositionAndRotation(body, WorldPoint(pose.Previous), rotation, JPH::EActivation::Activate);
                        bodies.SetLinearAndAngularVelocity(body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                        if (reset && !dynamic.StartAwake) bodies.DeactivateBody(body);
                        m_Impl->DetachRiders(id);
                        break;
                    }
                }
            }
            dynamic.Commands.clear();
        }
        m_Impl->BeginTrajectories();
        m_Impl->IntegrateBodies(dt, longest);
        auto& contacts = m_Impl->RigidContacts.Events;
        std::stable_sort(contacts.begin(), contacts.end(), [](const auto& a, const auto& b) {
            return std::tie(a.First, a.Second) < std::tie(b.First, b.Second);
        });
        if (!m_Impl->Probes.empty())
        {
            for (const auto& [id, mover] : m_Impl->Movers)
                bodies.SetPosition(mover.Body, WorldPoint(mover.Position.PreviousPosition), JPH::EActivation::DontActivate);
            m_Impl->SampleTrajectories(0, dt);
            for (const auto& [id, path] : m_Impl->Trajectories) longest = std::max(longest, path.Travel);
        }
        std::vector<float> times;
        for (auto& [id, probe] : m_Impl->Probes)
        {
            auto& sample = probe.Pending;
            sample = probe.State;
            if (probe.Suspended) continue;
            sample.ActorDisplacement = sample.ExternalDisplacement = sample.SupportDisplacement = glm::vec3(0);
            const bool grounded = probe.CanJump();
            sample.Jumped = grounded && probe.Jump;
            probe.Jump = false;
            // A supported capsule already has a floor constraint. A downward ballistic
            // command projects onto rounded tread edges as unintended lateral travel.
            probe.VerticalSpeed = grounded ? (sample.Jumped ? 4.8f : 0.f)
                : std::max(-40.f, probe.VerticalSpeed - Gravity * dt);
            probe.Support = grounded && !sample.Jumped ? sample.GroundEntity : UUID(0);
            probe.CarryVelocity = m_Impl->SupportVelocity(probe.Support);
            probe.Interval = 0;
            probe.Times.clear();
            const auto regular = m_Impl->CharacterIntervals(probe, longest, dt);
            const bool hasRigidCuts = !probe.Times.empty();
            times.insert(times.end(), probe.Times.begin(), probe.Times.end());
            intervals = std::max(intervals, regular);
            for (unsigned i = 0; i <= regular; ++i) probe.Times.push_back(float(i) / regular);
            if (hasRigidCuts)
            {
                std::sort(probe.Times.begin(), probe.Times.end());
                probe.Times.erase(std::unique(probe.Times.begin(), probe.Times.end()), probe.Times.end());
            }
            sample.CollisionIntervals = unsigned(probe.Times.size() - 1);
            sample.RequestedActor = probe.Velocity * dt;
            sample.RequestedSupport = glm::vec3(0);
            sample.Requested = (probe.Velocity + glm::vec3(0,probe.VerticalSpeed,0)) * dt;
        }
        const bool hasRigidCuts = !times.empty();
        for (unsigned i = 0; i <= intervals; ++i) times.push_back(float(i) / intervals);
        if (hasRigidCuts)
        {
            std::sort(times.begin(), times.end());
            times.erase(std::unique(times.begin(), times.end()), times.end());
        }
        intervals = unsigned(times.size() - 1);
        m_Impl->Work.Intervals = intervals;
        // The scene thread exclusively owns these prescribed translations. Query
        // the track at sample time and restore its completed pose before publication.
        const auto setTrackSample = [&](unsigned index)
        {
            for (const auto& [id, mover] : m_Impl->Movers)
            {
                const auto start = mover.Position.PreviousPosition;
                const auto position = index == intervals ? mover.TickTarget :
                    start + (mover.TickTarget - start) * (double(times[index]));
                bodies.SetPosition(mover.Body, WorldPoint(position), JPH::EActivation::DontActivate);
            }
        };

        for (unsigned step = 0; step < intervals; ++step)
        {
            for (auto& [id, probe] : m_Impl->Probes)
            {
                auto& character = *probe.Character;
                auto& sample = probe.Pending;
                if (probe.Suspended || sample.Obstructed || times[step] != probe.Times[probe.Interval]) continue;
                const float subDt = dt * (probe.Times[probe.Interval + 1] - times[step]);
                if (step)
                {
                    probe.Support = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && m_Impl->WithinSupportFootprint(character)
                        ? UUID(character.GetGroundUserData()) : UUID(0);
                }
                if (intervals > 1)
                {
                    probe.CarryVelocity = m_Impl->SupportVelocity(probe.Support);
                }
                sample.RequestedSupport += probe.CarryVelocity * subDt;
                JPH::CharacterVirtual::ExtendedUpdateSettings motion;
                motion.mWalkStairsStepUp = {0, StepHeight, 0};
                motion.mStickToFloorStepDown = {0, -StepHeight, 0};
                const Impl::CharacterFilter filter(*m_Impl,probe,id);
                const auto start = character.GetPosition();
                const auto solve = [&](JPH::CharacterVirtual& controller, glm::vec3 velocity)
                {
                    ++m_Impl->Work.CharacterSolves;
                    controller.SetLinearVelocity(ToJolt(velocity));
                    controller.ExtendedUpdate(subDt, m_Impl->System.GetGravity(), motion, m_Impl->QueryLayer, LayerMask(CharacterSolidLayers),
                                              filter, {}, m_Impl->Scratch);
                    return glm::vec3(FromWorld(controller.GetPosition() - start));
                };
                const glm::vec3 ballistic(0,probe.VerticalSpeed,0);
                // Cast along the old support plane first. Its downward travel
                // settles against the completed world after the body interval.
                auto planarOrRisingCarry = probe.CarryVelocity;
                planarOrRisingCarry.y = std::max(0.f, planarOrRisingCarry.y);
                m_Impl->Contacts.DescendingSupport = probe.CarryVelocity.y < 0 ? probe.Support : UUID(0);
                const bool carry = probe.CarryVelocity != glm::vec3(0);
                const bool commanded = probe.Velocity != glm::vec3(0);
                glm::vec3 passive(0), transported(0);
                if (carry || commanded)
                {
                    auto& saved = m_Impl->Saved;
                    saved.Clear();
                    character.SaveState(saved);
                    const auto trial = [&](glm::vec3 velocity, UUID frozen)
                    {
                        saved.Rewind();
                        m_Impl->Trial->RestoreState(saved);
                        m_Impl->Contacts.FrozenSupport = frozen;
                        const auto delta = solve(*m_Impl->Trial, velocity);
                        m_Impl->Contacts.FrozenSupport = UUID(0);
                        return delta;
                    };
                    passive = trial(ballistic, probe.Support);
                    transported = carry && commanded ? trial(ballistic + planarOrRisingCarry, UUID(0)) : passive;
                }
                const auto actual = solve(character, ballistic + planarOrRisingCarry + probe.Velocity);
                m_Impl->Contacts.DescendingSupport = UUID(0);
                if (!commanded) transported = actual;
                if (!carry) passive = transported;
                sample.ExternalDisplacement += passive;
                sample.SupportDisplacement += transported - passive;
                sample.ActorDisplacement += actual - transported;
            }
            setTrackSample(step + 1);
            m_Impl->SampleTrajectories(times[step + 1], dt);
            for (auto& [id, probe] : m_Impl->Probes)
            {
                // The start-pose sweep can stop descent on the old deck plane.
                // Snap to the nearest eligible completed surface within the commanded drop.
                if (probe.Suspended || probe.Pending.Obstructed || times[step + 1] != probe.Times[probe.Interval + 1]) continue;
                const float subDt = dt * (times[step + 1] - probe.Times[probe.Interval]);
                ++probe.Interval;
                if (probe.CarryVelocity.y < 0)
                {
                    auto& character = *probe.Character;
                    const auto before = character.GetPosition();
                    const float padding = character.GetCharacterPadding();
                    ++m_Impl->Work.FloorCasts;
                    character.StickToFloor({0, probe.CarryVelocity.y * subDt - 2 * padding, 0}, m_Impl->QueryLayer,
                        LayerMask(CharacterSolidLayers), Impl::CharacterFilter(*m_Impl,probe,id), {}, m_Impl->Scratch);
                    probe.Pending.SupportDisplacement += glm::vec3(FromWorld(character.GetPosition() - before));
                }
                const auto& character = *probe.Character;
                const auto& contacts = character.GetActiveContacts();
                const bool drivenContact = std::any_of(contacts.begin(), contacts.end(), [](const auto& contact) {
                    return contact.mMotionTypeB == JPH::EMotionType::Kinematic && !contact.mWasDiscarded &&
                        contact.mLinearVelocity.Dot(contact.mContactNormal) > 0;
                });
                if (!drivenContact) continue;

                // Check feasibility at common time. Detection and response happened
                // in the predictive solve. An unresolved body overlap retires this
                // sample until gameplay explicitly places the character again.
                ++m_Impl->Work.SettlementQueries;
                JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> residual;
                m_Impl->System.GetNarrowPhaseQuery().CollideShape(character.GetShape(), JPH::Vec3::sOne(),
                    character.GetCenterOfMassTransform(), {}, character.GetPosition(), residual, m_Impl->QueryLayer,
                    LayerMask(CharacterSolidLayers), Impl::CharacterFilter(*m_Impl,probe,id));
                if (std::any_of(residual.mHits.begin(), residual.mHits.end(), [](const auto& hit) {
                    return hit.mPenetrationDepth > .001f;
                }) || character.GetMaxHitsExceeded())
                {
                    probe.Pending.Obstructed = true;
                    probe.Character->SetPosition(WorldPoint(probe.State.Position));
                    probe.Pending.ActorDisplacement = probe.Pending.SupportDisplacement =
                        probe.Pending.ExternalDisplacement = glm::vec3(0);
                }
            }
        }
        for (auto& [id, probe] : m_Impl->Probes)
        {
            auto& sample = probe.Pending;
            if (probe.Suspended) continue;
            sample.PreviousPosition = probe.State.Position;
            sample.Position = FromWorld(probe.Character->GetPosition());
            sample.Feet = glm::vec3(sample.Position);
            sample.Resolved = glm::vec3(sample.Position - sample.PreviousPosition);
            sample.SupportRelative = sample.Resolved - sample.RequestedSupport;
            if (sample.Obstructed)
            {
                sample.Ground = CapsuleState3D::Support::Unsupported;
                sample.GroundEntity = UUID(0);
                sample.HeadContact = sample.Jumped = sample.Landed = false;
                sample.GroundNormal = glm::vec3(0);
                sample.GroundPoint = sample.Feet;
            }
            else FinishCapsule(*probe.Character, sample, probe.State.Ground, probe.VerticalSpeed,
                               m_Impl->WithinSupportFootprint(*probe.Character));
        }
        // All comparisons have finished. Apply the supported character load
        // once per settled actor in UUID order, ready for the next rigid update.
        for (const auto& [id, probe] : m_Impl->Probes)
        {
            if (probe.Suspended || probe.Pending.Ground != CapsuleState3D::Support::Grounded) continue;
            const auto support = m_Impl->Statics.find(probe.Pending.GroundEntity);
            if (support == m_Impl->Statics.end()) continue;
            const auto body = support->second.Body;
            if (!body.IsInvalid() && bodies.GetMotionType(body) == JPH::EMotionType::Dynamic)
            {
                constexpr float characterMassKg = 70.f;
                bodies.AddImpulse(body, m_Impl->System.GetGravity() * (characterMassKg * dt),
                    probe.Character->GetGroundPosition());
                ++m_Impl->Work.SupportImpulses;
            }
        }
        m_Impl->Work.ContactSolves = m_Impl->Contacts.Contacts;
        m_Impl->Work.QueryTraversals = m_Impl->QueryLayer.Traversals;
        for (auto& [id, probe] : m_Impl->Probes)
            probe.State = probe.Pending;
        for (auto& [id, mover] : m_Impl->Movers)
        {
            mover.Position.CurrentPosition = FromWorld(bodies.GetPosition(mover.Body));
            mover.Position.Current = glm::vec3(mover.Position.CurrentPosition);
        }
        for (auto& [id, dynamic] : m_Impl->Dynamics)
        {
            auto& pose = dynamic.Position;
            pose.CurrentPosition = FromWorld(bodies.GetPosition(dynamic.Body));
            pose.Current = glm::vec3(pose.CurrentPosition);
            const auto q = bodies.GetRotation(dynamic.Body);
            pose.CurrentRotation = {q.GetW(), q.GetX(), q.GetY(), q.GetZ()};
        }
    }

    bool PhysicsWorld3D::RequestPlatformTeleport(UUID id, glm::vec3 newOrigin)
    {
        const auto found = m_Impl->Movers.find(id);
        if (found == m_Impl->Movers.end() || !ValidTrack(found->second.Track, newOrigin)) return false;
        found->second.PendingTarget.reset();
        found->second.PendingOrigin = newOrigin;
        return true;
    }

    bool PhysicsWorld3D::RequestPlatformReset(UUID id)
    {
        const auto found = m_Impl->Movers.find(id);
        return found != m_Impl->Movers.end() && RequestPlatformTeleport(id, found->second.Spawn);
    }

    bool PhysicsWorld3D::CommandBody(UUID id, BodyCommand3D command, glm::vec3 value)
    {
        const auto found = m_Impl->Dynamics.find(id);
        if (!Finite(value) || unsigned(command) > unsigned(BodyCommand3D::Reset)) return false;
        if (found == m_Impl->Dynamics.end())
        {
            if (command == BodyCommand3D::Teleport) return RequestPlatformTeleport(id, value);
            if (command == BodyCommand3D::Reset) return RequestPlatformReset(id);
            return false;
        }
        if (command == BodyCommand3D::Sleep && !found->second.AllowSleep) return false;
        if (command == BodyCommand3D::SetVelocity && glm::length(value) > MaxContactIntervals * ContactTravel / float(PhysicsClock3D::Interval)) return false;
        found->second.Commands.emplace_back(command, value);
        return true;
    }

    bool PhysicsWorld3D::MoveKinematic(UUID id, glm::vec3 destination)
    {
        const auto found = m_Impl->Movers.find(id);
        if (found == m_Impl->Movers.end() || found->second.Track.TravelTicks || found->second.PendingOrigin ||
            !ValidTrack({}, destination) || glm::distance(glm::dvec3(destination), found->second.Position.CurrentPosition) > MaxContactIntervals * ContactTravel) return false;
        found->second.PendingTarget = destination;
        return true;
    }

    bool PhysicsWorld3D::BodyVelocity(UUID id, glm::vec3& linear, glm::vec3& angular, bool& awake) const
    {
        const auto found = m_Impl->Statics.find(id);
        if (found == m_Impl->Statics.end()) return false;
        auto& bodies = m_Impl->System.GetBodyInterface();
        linear = FromJolt(bodies.GetLinearVelocity(found->second.Body));
        angular = FromJolt(bodies.GetAngularVelocity(found->second.Body));
        awake = bodies.IsActive(found->second.Body);
        return true;
    }

    const BodyPosition3D* PhysicsWorld3D::MovingBody(UUID id) const
    {
        const auto found = m_Impl->Movers.find(id);
        if (found != m_Impl->Movers.end()) return &found->second.Position;
        const auto dynamic = m_Impl->Dynamics.find(id);
        return dynamic == m_Impl->Dynamics.end() ? nullptr : &dynamic->second.Position;
    }

    std::optional<CollisionHit3D> PhysicsWorld3D::RayCast(glm::vec3 origin, glm::vec3 displacement,
                                                        CollisionFilter3D filter) const
    {
        if (!ValidCast(origin, displacement)) return {};
        JPH::RRayCast cast(WorldPoint(origin), ToJolt(displacement));
        JPH::RayCastResult hit;
        const auto& query = m_Impl->System.GetNarrowPhaseQuery();
        if (!query.CastRay(cast, hit, {}, LayerMask(filter.Layers & CollisionAll3D), IgnoreEntity(filter))) return {};
        JPH::BodyLockRead body(m_Impl->System.GetBodyLockInterface(), hit.mBodyID);
        if (!body.Succeeded()) return {};
        const auto point = cast.GetPointOnRay(hit.mFraction);
        return CollisionHit3D{UUID(body.GetBody().GetUserData()), glm::vec3(FromWorld(point)),
                              FromJolt(body.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point)), hit.mFraction};
    }

    std::optional<CollisionHit3D> PhysicsWorld3D::SweepSphere(float radius, glm::vec3 origin, glm::vec3 displacement,
                                                             CollisionFilter3D filter) const
    {
        if (!ValidCast(origin, displacement) || !std::isfinite(radius) || radius <= 0) return {};
        JPH::SphereShape sphere(radius);
        sphere.SetEmbedded();
        const JPH::RShapeCast cast(&sphere, JPH::Vec3::sReplicate(1), JPH::RMat44::sTranslation(WorldPoint(origin)),
                                   ToJolt(displacement));
        JPH::ShapeCastSettings settings;
        settings.mReturnDeepestPoint = true;
        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
        m_Impl->System.GetNarrowPhaseQuery().CastShape(cast, settings, WorldPoint(origin), collector, {},
                                                      LayerMask(filter.Layers & CollisionAll3D), IgnoreEntity(filter));
        if (!collector.HadHit()) return {};
        const auto& hit = collector.mHit;
        JPH::BodyLockRead body(m_Impl->System.GetBodyLockInterface(), hit.mBodyID2);
        if (!body.Succeeded()) return {};
        return CollisionHit3D{UUID(body.GetBody().GetUserData()), glm::vec3(glm::dvec3(origin) + glm::dvec3(FromJolt(hit.mContactPointOn2))),
                              FromJolt(-hit.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero())), hit.mFraction};
    }

    const std::vector<PhysicsWorld3D::Line>* PhysicsWorld3D::StaticLines(UUID id) const
    {
        const auto found = m_Impl->Statics.find(id);
        return found == m_Impl->Statics.end() ? nullptr : &found->second.Lines;
    }
}
