#pragma once

// Native CharacterVirtual and shared-world controls. Positions and tolerances are metres.
static void MovingBodyChecks()
{
    using namespace Hazel;
    constexpr float dt = float(PhysicsClock3D::Interval);
    const auto addBox = [](PhysicsWorld3D& world, UUID id, glm::vec3 at, glm::vec3 half,
                           glm::vec3 travel, unsigned ticks, float yaw = 0.f, uint32_t mask = UINT32_MAX) {
        StaticCollider3DComponent box;
        box.HalfExtents = half;
        box.Translation = {travel, ticks};
        box.Mask = mask;
        const auto transform = glm::rotate(glm::translate(glm::mat4(1), at), yaw, glm::vec3(0,1,0));
        Check(world.AddStatic(id, box, transform).empty(), "Could not create moving-body control");
    };
    const auto tick = [](PhysicsWorld3D& world) -> const CapsuleState3D& {
        world.TickWorld();
        const auto& state = *world.Capsule(3);
        Check(glm::distance(state.Resolved, state.ActorDisplacement + state.ExternalDisplacement +
              state.SupportDisplacement) < .00002f, "Displacement attribution does not close");
        return state;
    };

    for (float speed : {-2.f, 2.f})
    {
        PhysicsWorld3D world;
        addBox(world,1,{0,0,0},{4,.25f,2},{1,0,0},60);
        Check(world.AddCapsule(3,{0,.25f,0}).empty(), "Rider setup failed");
        for (int i = 0; i < 10; ++i) tick(world);
        world.SetIntent(3,{speed,0,0},false);
        const auto& state = tick(world);
        Check(std::abs(state.ActorDisplacement.x - speed * dt) < .0001f &&
              std::abs(state.SupportDisplacement.x - dt) < .0001f &&
              std::abs(state.SupportRelative.x - speed * dt) < .0001f, "Signed rider travel changed");
    }
    {
        PhysicsWorld3D world;
        const float origin = 8000.f;
        addBox(world,1,{origin-1.6f,1,0},{.05f,1,2},{3.2f,0,0},1);
        Check(world.AddCapsule(3,{origin,0,0}).empty(), "Distant crossing setup failed");
        tick(world);
        const auto end = world.MovingBody(1)->Current.x;
        Check(std::abs(end - (origin + 1.6f)) <= .001f && world.Capsule(3)->Feet.x >= end + .349f &&
              world.LastWork().Intervals == 64, "Maximum-speed crossing missed its authored endpoint");
    }
    {
        PhysicsWorld3D world;
        addBox(world,1,{0,0,0},{2,.25f,2},{1,1,0},4);
        Check(world.AddCapsule(3,{0,.27f,0}).empty(), "Diagonal rider setup failed");
        glm::vec3 local(0);
        for (unsigned i = 0; i < 160; ++i)
        {
            const auto& rider = tick(world);
            const auto offset = rider.Feet - world.MovingBody(1)->Current;
            if (i == 8) local = offset;
            if (i > 8)
                Check(rider.GroundEntity == 1 && glm::distance(local, offset) < .0002f,
                      "Diagonal reversal accumulated support slip");
        }
    }
    enum class Test { Approach, Filtered, Oblique, Trap, Corner, Teleport };
    for (const auto test : {Test::Approach, Test::Filtered, Test::Oblique, Test::Trap, Test::Corner, Test::Teleport})
    {
        PhysicsWorld3D world;
        const float yaw = test == Test::Oblique ? .35f : 0.f;
        const glm::vec3 normal(std::cos(yaw),0,-std::sin(yaw));
        const glm::vec3 tangent(-normal.z,0,normal.x);
        addBox(world,1,glm::vec3(0,1,0)-normal,{.05f,1,2},2.f*normal,1,yaw,
               test == Test::Filtered ? 0 : UINT32_MAX);
        if (test == Test::Trap) addBox(world,2,{.65f,1,0},{.1f,1,2},{},0);
        if (test == Test::Corner) addBox(world,2,{0,1,-1},{2,1,.05f},{0,0,2},1);
        if (test == Test::Teleport) Check(world.RequestPlatformTeleport(1,{1,1,0}), "Platform cut rejected");
        Check(world.AddCapsule(3,{0,0,0}).empty(), "Unsupported actor setup failed");
        world.SetIntent(3,-6.f*normal + 3.f*tangent,false);
        const auto& state = tick(world);
        if (test == Test::Filtered || test == Test::Teleport)
            Check(glm::distance(glm::vec2(state.Feet.x,state.Feet.z),glm::vec2(-.1f,.05f)) < .0002f,
                  "Filtered or discontinuous movement pushed an actor");
        else if (test == Test::Trap)
        {
            Check(state.Obstructed && state.Feet == glm::vec3(0), "Infeasible contact escaped its starting pose");
            world.RemoveStatic(2);
            Check(tick(world).Obstructed, "Obstructed state lost before recovery");
            Check(world.TeleportCapsule(3,{4,0,0}) && !tick(world).Obstructed, "Teleport failed to recover obstruction");
        }
        else if (test == Test::Corner)
            Check(state.Feet.x >= 1.349f && state.Feet.z >= 1.349f, "Lost one of two moving contacts");
        else
            Check(glm::dot(state.Feet,normal) >= 1.349f && std::abs(glm::dot(state.Feet,tangent) - .05f) < .002f,
                  "Approaching or oblique moving contact lost separation or sliding");
    }
    std::cout << "PASS: shared-interval motion attribution, approaching, oblique, filtered, trapped, simultaneous contacts and cuts\n";
}

// A contacting mover and a reciprocally excluded distant mover must both preserve
// the command tangent to a wall. Compare against the unmodified one-tick solve.
static void MovingBodyPrecisionChecks()
{
    using namespace Hazel;
    enum class Mover { None, Remote, Crossing };
    const auto run = [](Mover mode, unsigned ticks) {
        PhysicsWorld3D world;
        StaticCollider3DComponent wall;
        wall.Translation = {{3.2f,0,0},1};
        wall.HalfExtents = {.05f,1,2};
        const glm::vec3 start(0,0,1024);
        if (mode != Mover::None)
        {
            const bool remote = mode == Mover::Remote;
            if (remote) wall.Mask = 0;
            const auto at = remote ? glm::vec3(100,10,100) : start + glm::vec3(-1.6f,1,0);
            Check(world.AddStatic(1,wall,glm::translate(glm::mat4(1),at)).empty(), "Precision mover setup failed");
        }
        Check(world.AddCapsule(3,start).empty(), "Precision actor setup failed");
        world.SetIntent(3,{0,0,.1f},false);
        for (unsigned tick = 0; tick < ticks; ++tick) world.TickWorld();
        return world.Capsule(3)->Feet - start;
    };
    const auto crossing = run(Mover::Crossing,1), free = run(Mover::None,1);
    const auto remote = run(Mover::Remote,240), alone = run(Mover::None,240);
    std::cout << "Z=1024 m. Tangent at crossing " << crossing.z << " m, free " << free.z
              << " m. Distant filtered mover " << remote.z << " m, alone " << alone.z << " m\n";
    Check(crossing.x >= 1.949f && std::abs(crossing.z-free.z) < .0002f &&
          std::abs(remote.z-alone.z) < .001f, "Collision subdivision changed tangential actor motion");

    constexpr double dt = PhysicsClock3D::Interval;
    for (const float offset : {0.f, 1023.75f, 1024.25f, -1024.f, 4096.f})
        for (const float speed : {-.1f,.1f})
            for (const float travel : {.4f, 3.2f})
            {
                PhysicsWorld3D world;
                StaticCollider3DComponent wall;
                wall.HalfExtents = {.05f,1,2};
                wall.Translation = {{travel,0,0},1};
                // Begin outside the capsule for the 64-interval crossing.
                const auto start = glm::vec3(-travel/2,1,offset);
                Check(world.AddStatic(1,wall,glm::translate(glm::mat4(1),start)).empty(), "Precision wall setup");
                const glm::vec3 feet(travel < 1.f ? .6f : 0.f,0,offset);
                Check(world.AddCapsule(3,feet).empty(), "Precision actor setup");
                Check(world.AddCapsule(4,{100,0,offset}).empty(), "Remote actor setup");
                world.SetIntent(3,{0,0,speed},false);
                world.SetIntent(4,{0,0,speed},false);
                world.TickWorld();
                const auto& contact = *world.Capsule(3);
                const auto& freeActor = *world.Capsule(4);
                if (offset == 1024.25f && speed > 0 && travel > 1)
                    std::printf("FP64 tangent %.10f free %.10f expected %.10f intervals %u/%u\n",
                                contact.Position.z-offset,freeActor.Position.z-offset,speed*dt,
                                contact.CollisionIntervals,freeActor.CollisionIntervals);
                Check(contact.CollisionIntervals == (travel < 1.f ? 8u : 64u) &&
                      freeActor.CollisionIntervals == 1, "Actor inherited an irrelevant interval schedule");
                Check(std::abs(contact.Position.z-offset-speed*dt) < 2e-7 &&
                      std::abs(freeActor.Position.z-contact.Position.z) < 2e-7 &&
                      std::abs(contact.ActorDisplacement.z-speed*dt) < 2e-7, "Lost signed subinterval travel");
            }
    {
        PhysicsWorld3D world;
        StaticCollider3DComponent masked;
        masked.HalfExtents = {.05f,1,2};
        masked.Mask = 0;
        masked.Translation = {{3.2f,0,0},1};
        Check(world.AddStatic(1,masked,glm::translate(glm::mat4(1),{-1.6f,1,1024})).empty(), "Masked precision wall setup");
        Check(world.AddCapsule(3,{0,0,1024}).empty(), "Long precision actor setup");
        world.SetIntent(3,{0,0,-.1f},false);
        for (int tick=0; tick<240; ++tick) world.TickWorld();
        const auto& state = *world.Capsule(3);
        std::printf("240 ticks FP64 Z travel %.10f m, intervals %u\n",state.Position.z-1024,state.CollisionIntervals);
        Check(state.CollisionIntervals == 1 && std::abs(state.Position.z-1023.6) < 2e-7,
              "Masked mover changed long-duration travel");
    }
    {
        PhysicsWorld3D world;
        StaticCollider3DComponent deck;
        deck.HalfExtents = {2,.25f,2};
        deck.Translation = {{.1f,0,0},60};
        Check(world.AddStatic(1,deck,glm::translate(glm::mat4(1),{1024,0,0})).empty(), "Translated deck setup");
        Check(world.AddCapsule(3,{1024,.25f,0}).empty(), "Precision rider setup");
        for (int tick=0;tick<12;++tick) world.TickWorld();
        const auto& rider = *world.Capsule(3);
        Check(rider.GroundEntity == 1 && std::abs(rider.SupportDisplacement.x-.1*dt)<2e-7 &&
              std::abs(world.MovingBody(1)->CurrentPosition.x-1024.02)<2e-7, "Translated support lost small increments");
        Check(world.RequestPlatformTeleport(1,{-1024,0,0}), "Cut precise support");
        world.TickWorld();
        Check(world.MovingBody(1)->PreviousPosition == world.MovingBody(1)->CurrentPosition &&
              world.Capsule(3)->RequestedSupport.x == 0, "Platform cut preserved previous support");
        Check(world.RequestPlatformReset(1), "Reset precise support");
        world.TickWorld();
        Check(world.MovingBody(1)->CurrentPosition.x == 1024, "Reset lost precise spawn");
    }
    {
        PhysicsWorld3D world;
        StaticCollider3DComponent floor, wall;
        floor.HalfExtents = {2,.25f,2};
        wall.HalfExtents = {1,1,.1f};
        Check(world.AddStatic(1,floor,glm::translate(glm::mat4(1),{0,-.25f,1024})).empty() &&
              world.AddStatic(2,wall,glm::translate(glm::mat4(1),{0,1,1024.5f})).empty() &&
              world.AddCapsule(3,{0,0,1024}).empty(), "Translated wall setup");
        world.SetIntent(3,{0,0,6},false);
        for (int i=0;i<30;++i) world.TickWorld();
        const double blocked = world.Capsule(3)->Position.z;
        Check(blocked > 1024.07 && blocked < 1024.09 && std::abs(world.Capsule(3)->ActorDisplacement.z) < 1e-7,
              "Rejected actor displacement crossed the wall");
        world.ClearIntent(3);
        world.RemoveStatic(2);
        world.TickWorld();
        Check(std::abs(world.Capsule(3)->Position.z-blocked)<1e-7, "Blocked displacement leaked after release");
        world.SetIntent(3,{0,0,.1f},false);
        world.TickWorld();
        Check(std::abs(world.Capsule(3)->Position.z-blocked-.1*dt)<2e-7, "Release did not consume exactly one command");
    }
    std::cout << "PASS: physical tangent reference, translated signed crossings, per-character schedules, accumulation and support cuts\n";
}
