#pragma once

static void RigidBodyChecks()
{
    using namespace Hazel;
    const auto worldAt = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
    using Command = BodyCommand3D;

    for (bool crossing : {false, true})
    {
        std::vector<glm::dvec3> reference;
        for (unsigned count : {0u, 1u, 3u})
        {
            PhysicsWorld3D world;
            StaticCollider3DComponent wall, box;
            wall.HalfExtents = {.05f,1,2};
            wall.Translation = {{3.2f,0,0},1};
            box.Motion = BodyMotion3D::Dynamic;
            box.HalfExtents = glm::vec3(.2f);
            box.LinearDamping = box.AngularDamping = 0;
            box.GravityFactor = crossing ? 0.f : 1.f;
            Check(world.AddBody(10,wall,worldAt({-1.6f,1,0})).empty(), "Wall setup");
            Check(world.AddBody(30,box,worldAt(crossing ? glm::vec3(0,1,0) : glm::vec3(1000,100,0))).empty(), "Box setup");
            for (unsigned i = 0; i < count; ++i)
                Check(world.AddCapsule(40+i,{0,0,1.5f}).empty(), "Observer setup");
            const int ticks = crossing ? 1 : 60;
            for (int i = 0; i < ticks; ++i)
            {
                for (unsigned a = 0; a < count; ++a)
                    Check(world.TeleportCapsule(40+a,{0,0,1.5f}), "Reset observer");
                world.TickWorld();
                const auto p = world.MovingBody(30)->CurrentPosition;
                if (!count) reference.push_back(p);
                else Check(glm::length(p-reference[i]) < 1e-8, "Observer changed responding trajectory");
                if (crossing) Check(p.x >= 1.849, "Fast wall missed responding body");
                else Check(world.LastWork().RigidUpdates == 1 && world.LastWork().RigidCollisionSteps == 1, "Observer advanced world");
            }
        }
    }
    for (unsigned shape = 0; shape < 4; ++shape)
    {
        PhysicsWorld3D world;
        StaticCollider3DComponent body;
        body.Motion = BodyMotion3D::Dynamic;
        body.Primitive = shape < 3 ? Primitive3D(shape) : Primitive3D::Box;
        if (shape == 3)
            for (float x : {0.f,1.f}) for (float y : {-.5f,.5f}) for (float z : {-.5f,.5f})
                body.Hull.emplace_back(x,y,z);
        body.StartAwake = false;
        body.Mass = 2;
        body.GravityFactor = body.LinearDamping = body.AngularDamping = 0;
        Check(world.AddBody(7,body,glm::mat4(1)).empty(), "Primitive or hull rejected");
        glm::vec3 linear, angular;
        bool awake;
        Check(world.BodyVelocity(7,linear,angular,awake) && !awake, "Start asleep");
        Check(world.CommandBody(7,Command::AddImpulse,{2,0,0}) && world.CommandBody(7,Command::SetAngularVelocity,{0,1,0}), "Queue commands");
        Check(world.BodyVelocity(7,linear,angular,awake) && !awake, "Command advanced zero-tick world");
        world.TickWorld();
        Check(world.BodyVelocity(7,linear,angular,awake) && awake && std::abs(linear.x-1) < 1e-5f &&
              std::abs(angular.y-1) < 1e-4f, "Mass, wake or angular command");
        Check(world.CommandBody(7,Command::Teleport,{2,0,0}), "Queue teleport");
        world.TickWorld();
        Check(world.MovingBody(7)->Previous.x==2 && world.MovingBody(7)->Current.x==2, "Teleport smear");
        Check(world.CommandBody(7,Command::Reset), "Queue reset");
        world.TickWorld();
        Check(world.BodyVelocity(7,linear,angular,awake) && !awake && world.MovingBody(7)->Current.x==0, "Reset state");
        world.RemoveBody(7);
        Check(!world.MovingBody(7) && !world.CommandBody(7,Command::Wake), "Retired command target");
    }
    const auto materialResponse = [&](float friction, float restitution, float damping)
    {
        PhysicsWorld3D world;
        StaticCollider3DComponent floor, sphere;
        floor.HalfExtents = {10,.1f,10};
        floor.Friction = friction;
        sphere.Motion = BodyMotion3D::Dynamic;
        sphere.Primitive = Primitive3D::Sphere;
        sphere.Friction = friction;
        sphere.Restitution = restitution;
        sphere.LinearDamping = damping;
        Check(world.AddBody(1,floor,worldAt({0,-.1f,0})).empty() &&
              world.AddBody(2,sphere,worldAt({0,1.5f,0})).empty(), "Material setup");
        Check(world.CommandBody(2,Command::SetVelocity,{2,0,0}), "Initial material velocity");
        glm::vec3 linear, angular;
        float rebound = 0;
        bool awake;
        for (int tick = 0; tick < 60; ++tick)
        {
            world.TickWorld();
            Check(world.BodyVelocity(2,linear,angular,awake), "Material response lost body");
            rebound = std::max(rebound, linear.y);
        }
        return glm::vec2(linear.x,rebound);
    };
    const auto smooth = materialResponse(0,0,0);
    Check(materialResponse(1,0,0).x < smooth.x-.1f && materialResponse(0,0,1).x < smooth.x-.5f &&
          materialResponse(0,1,0).y > smooth.y+2, "Friction, damping or restitution had no physical effect");
    PhysicsWorld3D world;
    StaticCollider3DComponent mover;
    mover.Motion = BodyMotion3D::Kinematic;
    Check(world.AddBody(1,mover,glm::mat4(1)).empty() && world.MoveKinematic(1,{2,0,0}) &&
          !world.MoveKinematic(1,{4,0,0}), "Manual kinematic envelope");
    world.TickWorld();
    Check(world.MovingBody(1)->Current.x==2, "Manual kinematic did not reach target");
    world.TickWorld();
    Check(world.MovingBody(1)->Previous==world.MovingBody(1)->Current, "Manual kinematic drift");
    std::cout << "PASS: public 3D body commands, four shapes, 60 matched positions, crossing, sleep, cuts and teardown\n";
}
