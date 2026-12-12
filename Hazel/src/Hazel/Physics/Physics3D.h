#pragma once

#include "Hazel/Core/UUID.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Hazel {
    enum class CollisionLayer3D : uint8_t { Solid, QueryOnly, Sensor };
    constexpr uint32_t CollisionSolid3D = 1u << unsigned(CollisionLayer3D::Solid);
    constexpr uint32_t CollisionSensor3D = 1u << unsigned(CollisionLayer3D::Sensor);
    constexpr uint32_t CollisionAll3D = CollisionSolid3D | CollisionSensor3D | (1u << unsigned(CollisionLayer3D::QueryOnly));

    enum class BodyCategory3D : uint8_t { Static, Kinematic, Dynamic, Character, Sensor };
    constexpr uint32_t CategoryBit(BodyCategory3D category) { return 1u << unsigned(category); }

    struct TranslationTrack3D
    {
        glm::vec3 Offset{0};
        uint32_t TravelTicks = 0;
    };

    struct BodyPosition3D
    {
        glm::vec3 Previous{0}, Current{0};
        glm::dvec3 PreviousPosition{0}, CurrentPosition{0};
        glm::quat PreviousRotation{1,0,0,0}, CurrentRotation{1,0,0,0};
    };

    enum class BodyMotion3D : uint8_t { Static, Kinematic, Dynamic };
    enum class Primitive3D : uint8_t { Box, Sphere, Capsule };
    enum class BodyCommand3D : uint8_t { SetVelocity, SetAngularVelocity, AddImpulse, Wake, Sleep, Teleport, Reset };

    struct StaticCollider3DComponent
    {
        static constexpr size_t MaxHullPoints = 64;
        glm::vec3 HalfExtents{0.5f};
        // An empty list selects a box. Otherwise Jolt cooks these local points into a convex hull.
        std::vector<glm::vec3> Hull;
        CollisionLayer3D Layer = CollisionLayer3D::Solid;
        bool ShowShape = false;
        TranslationTrack3D Translation;
        uint32_t Mask = UINT32_MAX;
        // Zero selects the category of the authored body type.
        uint32_t Category = 0;
        BodyMotion3D Motion = BodyMotion3D::Static;
        Primitive3D Primitive = Primitive3D::Box;
        float Radius = .5f, HalfCylinder = .5f;
        float Mass = 1, Friction = .2f, Restitution = 0;
        float LinearDamping = .05f, AngularDamping = .05f, GravityFactor = 1;
        bool AllowSleep = true, StartAwake = true;
        bool Simulated() const { return Motion != BodyMotion3D::Static || Translation.TravelTicks != 0; }
    };

    struct CapsuleProbe3DComponent
    {
        bool ReviewControls = false;
    };

    struct CharacterControllerComponent
    {
        bool FollowWithPrimaryCamera = false;
        bool ShowDiagnostics = false;
        bool OrbitFollowCamera = false;
        uint32_t Mask = UINT32_MAX;
        uint32_t Category = CategoryBit(BodyCategory3D::Character);
    };

    struct CollisionFilter3D
    {
        uint32_t Layers = CollisionSolid3D;
        UUID Ignore{0};
        uint32_t Categories = UINT32_MAX;
    };

    struct CollisionHit3D
    {
        UUID Entity{0};
        glm::vec3 Position{0}, Normal{0};
        float Fraction = 0;
    };

    struct CapsuleState3D
    {
        enum class Support { Grounded, Steep, Unsupported, Airborne };
        glm::vec3 Feet{0}, Requested{0}, Resolved{0}, GroundNormal{0}, GroundPoint{0};
        glm::vec3 RequestedActor{0}, RequestedSupport{0}, SupportDisplacement{0}, ActorDisplacement{0}, ExternalDisplacement{0};
        glm::dvec3 Position{0}, PreviousPosition{0};
        glm::vec3 SupportRelative{0};
        unsigned CollisionIntervals = 1;
        bool Obstructed = false;
        UUID GroundEntity{0};
        Support Ground = Support::Airborne;
        bool HeadContact = false;
        bool Jumped = false;
        bool Landed = false;
        uint8_t RecentCeilingTicks = 0;
    };

    struct PhysicsClock3D
    {
        static constexpr double Interval = 1.0 / 60.0;
        static constexpr unsigned MaxCatchUp = 4;
        uint64_t Ticks = 0;
        double DroppedSeconds = 0;

        unsigned Advance(double seconds, bool singleStep);
        float PresentationAlpha() const;

    private:
        double m_Remainder = 0;
    };

    // Scene-thread API. Directions are finite displacements in world metres.
    class PhysicsWorld3D
    {
    public:
        static constexpr float CapsuleRadius = 0.30f;
        static constexpr float CapsuleHeight = 1.70f;
        static constexpr float StepHeight = 0.32f;
        static constexpr float SlopeDegrees = 45.0f;

        PhysicsWorld3D();
        ~PhysicsWorld3D();
        PhysicsWorld3D(const PhysicsWorld3D&) = delete;
        PhysicsWorld3D& operator=(const PhysicsWorld3D&) = delete;

        static bool IsRigid(const glm::mat4& world);
        std::string AddBody(UUID id, const StaticCollider3DComponent& collider, const glm::mat4& world);
        std::string AddStatic(UUID id, const StaticCollider3DComponent& collider, const glm::mat4& world)
        { return AddBody(id, collider, world); }
        bool CommandBody(UUID id, BodyCommand3D command, glm::vec3 value = {});
        bool MoveKinematic(UUID id, glm::vec3 destination);
        bool BodyVelocity(UUID id, glm::vec3& linear, glm::vec3& angular, bool& awake) const;
        void RemoveBody(UUID id);
        void RemoveStatic(UUID id) { RemoveBody(id); }
        void OptimizeStatics();
        const BodyPosition3D* MovingBody(UUID id) const;
        bool RequestPlatformTeleport(UUID id, glm::vec3 newOrigin);
        bool RequestPlatformReset(UUID id);
        std::string AddCapsule(UUID id, glm::vec3 feet, uint32_t mask = UINT32_MAX,
                               uint32_t category = CategoryBit(BodyCategory3D::Character));
        void RemoveCapsule(UUID id);
        void SetCapsuleSuspended(UUID id, bool suspended);
        bool SetIntent(UUID id, glm::vec3 feetVelocity, bool jump);
        void ClearIntent(UUID id);
        void RequestJump(UUID id);
        bool CanJump(UUID id) const;
        bool TeleportCapsule(UUID id, glm::vec3 feet);
        bool RestartCapsule(UUID id);
        const CapsuleState3D* Capsule(UUID id) const;
        // Compatibility hook for callers that previously settled capsules after TickWorld.
        void TickCapsule(UUID id);
        struct Work { uint32_t RigidUpdates = 0, SupportImpulses = 0, RigidCollisionSteps = 0, RigidCasts = 0, Intervals = 0, CharacterSolves = 0, ContactSolves = 0, SettlementQueries = 0, FloorCasts = 0, QueryTraversals = 0; };
        const Work& LastWork() const;
        void TickWorld();
        struct BodyContactEvent { UUID First, Second; bool Began; };
        const std::vector<BodyContactEvent>& BodyContacts() const;
        struct SensorEvent { UUID Sensor, Actor; uint64_t Tick; bool Entered; };
        std::vector<SensorEvent> UpdateSensors(uint64_t tick);

        std::optional<CollisionHit3D> RayCast(glm::vec3 origin, glm::vec3 displacement, CollisionFilter3D filter = {}) const;
        std::optional<CollisionHit3D> SweepSphere(float radius, glm::vec3 origin, glm::vec3 displacement,
                                                  CollisionFilter3D filter = {}) const;
        struct Line { glm::vec3 Start, End; };
        const std::vector<Line>* StaticLines(UUID id) const;
        PhysicsClock3D& Clock() { return m_Clock; }
        const PhysicsClock3D& Clock() const { return m_Clock; }

    private:
        struct Impl;
        std::unique_ptr<Impl> m_Impl;
        PhysicsClock3D m_Clock;
    };
}
