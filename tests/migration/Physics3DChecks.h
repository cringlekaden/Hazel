#pragma once

#include <limits>
#include <glm/gtc/constants.hpp>

static void Physics3DChecks(const std::filesystem::path& course = {})
{
    using namespace Hazel;
    const auto interval = PhysicsClock3D::Interval;
    PhysicsClock3D clock;
    Check(clock.Advance(interval / 2, false) == 0, "3D advanced without a complete tick");
    Check(clock.Advance(0, true) == 1 && clock.Advance(interval / 2, false) == 1,
          "3D manual step consumed frame remainder");
    Check(clock.Advance(10 * interval + interval / 2, false) == 4 &&
          std::abs(clock.DroppedSeconds - 6 * interval) < 1e-8 &&
          clock.Advance(interval / 2, false) == 1 && clock.Ticks == 7,
          "3D catch-up cap or dropped-time remainder differs");

    auto scene = CreateRef<Scene>();
    auto add = [&](uint64_t id, glm::vec3 position) {
        auto entity = scene->CreateEntityWithUUID(id, "Physics 3D");
        entity.GetComponent<TransformComponent>().Translation = position;
        return entity;
    };
    auto floor = add(10, {0, -.5f, 0});
    floor.AddComponent<StaticCollider3DComponent>().HalfExtents = {8, .5f, 8};
    auto parent = add(11, {3, 0, -1});
    parent.GetComponent<TransformComponent>().Rotation.y = glm::half_pi<float>();
    auto box = add(12, {1, .5f, 0});
    box.AddComponent<StaticCollider3DComponent>().HalfExtents = {.2f, .5f, .7f};
    scene->Reparent(box, parent, TransformPolicy::KeepLocal);
    auto queryOnly = add(13, {3.8f, .5f, -2});
    queryOnly.AddComponent<StaticCollider3DComponent>().Layer = CollisionLayer3D::QueryOnly;
    auto first = add(14, {-3, .03f, 1});
    first.AddComponent<CapsuleProbe3DComponent>();
    const auto parentInverse = glm::inverse(scene->GetWorldTransform(parent));
    first.GetComponent<TransformComponent>().Translation = glm::vec3(parentInverse * glm::vec4(-3, .03f, 1, 1));
    scene->Reparent(first, parent, TransformPolicy::KeepLocal);
    auto second = add(15, {0, .03f, 4});
    second.AddComponent<CapsuleProbe3DComponent>();
    const auto root = std::filesystem::temp_directory_path() / ("hazel-3d-" + std::to_string(uint64_t(UUID())));
    std::filesystem::create_directories(root);
    struct Cleanup {
        std::filesystem::path Path;
        ~Cleanup() { std::error_code error; std::filesystem::remove_all(Path, error); }
    } cleanup{root};
    Prefab::Save(root, "Collider.hprefab", scene, parent);
    auto prefab = Prefab::Load(root, "Collider.hprefab", false, ResourceLoading::MetadataOnly);
    const auto children = prefab->GetChildren(Prefab::GetEntity(prefab).GetUUID());
    Check(children.size() == 2 && prefab->GetEntityByUUID(children.front()).HasComponent<StaticCollider3DComponent>(),
          "Physics 3D prefab lost collider authoring");

    const auto serialized = SceneSerializer(scene).SerializeText();
    auto loaded = CreateRef<Scene>();
    Check(SceneSerializer(loaded).DeserializeText(serialized) &&
          SceneSerializer(loaded).CaptureAuthoredState() == SceneSerializer(scene).CaptureAuthoredState(),
          "Physics 3D scene round trip differs");
    const auto projectPath = root / "Collision.hproj";
    const auto assets = root / "Assets";
    std::filesystem::create_directory(assets);
    SceneSerializer(loaded).Serialize((assets / "Collision.hazel").string());
    SceneSerializer(CreateRef<Scene>()).Serialize((assets / "Empty.hazel").string());
    std::ofstream(projectPath) << "Project: {Version: 1, Name: Collision, ScriptProject: Collision, "
                                 "StartScene: Collision.hazel, AssetDirectory: Assets, ScriptModulePath: Collision.dll}\n";
    const auto project = Project::LoadCandidate(projectPath);
    Check(bool(project), "Collision lifecycle project did not load");
    RuntimeSession session;
    for (int repeat = 0; repeat < 3; ++repeat)
    {
        session.Start({}, loaded);
        auto live = session.GetScene();
        auto& world = *live->GetPhysics3D();
        Check(world.Clock().Ticks == 0 && world.Capsule(14)->Feet.y > 0, "Play reused physics runtime state");
        const auto ray = world.RayCast({5, .5f, -2}, {-4, 0, 0});
        Check(ray && ray->Entity == 12 && std::abs(ray->Position.x - 3.7f) < .002f && ray->Normal.x > .99f,
              "Ray missed transformed solid box or returned wrong contact");
        const auto nearest = world.RayCast({5, .5f, -2}, {-4, 0, 0}, {CollisionAll3D});
        Check(nearest && nearest->Entity == 13, "Ray all-layer filter missed nearer query-only box");
        Check(!world.RayCast({5, .5f, -2}, {-4, 0, 0}, {CollisionSolid3D, 12}), "Ray ignored entity filter");
        const auto sweep = world.SweepSphere(.18f, {5, .5f, -2}, {-4, 0, 0});
        Check(sweep && sweep->Entity == 12 && std::abs(sweep->Position.x - 3.7f) < .002f &&
              sweep->Normal.x > .99f && sweep->Fraction < ray->Fraction, "Sweep contact or layer filter differs");
        const auto sweepAll = world.SweepSphere(.18f, {5, .5f, -2}, {-4, 0, 0}, {CollisionAll3D, 12});
        Check(sweepAll && sweepAll->Entity == 13 &&
              !world.SweepSphere(.18f, {5, .5f, -2}, {-4, 0, 0}, {CollisionSolid3D, 12}),
              "Sweep ignored entity filter or failed to admit query-only layer");
        Check(!world.RayCast({0, 0, 0}, {0, 0, 0}) &&
              !world.SweepSphere(-1, {0, 1, 0}, {0, -1, 0}), "Invalid casts were accepted");

        session.Update(float(interval / 2));
        live->SetPaused(true);
        session.Update(1.f);
        Check(world.Clock().Ticks == 0, "Paused update advanced 3D");
        live->Step();
        session.Update(1.f);
        session.Update(1.f);
        Check(world.Clock().Ticks == 1, "Paused step consumed wrong number of 3D ticks");
        live->SetPaused(false);
        session.Update(float(interval / 2));
        Check(world.Clock().Ticks == 2, "Pause or Step consumed the fractional frame");
        Check(world.SetIntent(14, {2, 0, 0}, false) && world.SetIntent(15, {0, 0, -2}, false),
              "Two actors could not hold independent intent");
        Check(!world.SetIntent(14, {std::numeric_limits<float>::quiet_NaN(), 0, 0}, true),
              "Invalid actor intent replaced valid intent");
        for (int frame = 0; frame < 30; ++frame) session.Update(float(2 * interval));
        const auto* a = world.Capsule(14);
        const auto* b = world.Capsule(15);
        Check(a->Feet.x > -1.1f && std::abs(a->Feet.z - 1) < .01f &&
              b->Feet.z < 2.1f && std::abs(b->Feet.x) < .01f && a->GroundEntity == 10 && b->GroundEntity == 10,
              "Probes did not resolve independent grounded movement");
        const auto liveFirst = live->GetEntityByUUID(14);
        Check(glm::distance(glm::vec3(live->GetWorldTransform(liveFirst)[3]), a->Feet) < .002f,
              "Rigid rotated parent changed resolved world translation");
        auto bad = live->GetEntityByUUID(11);
        auto scaled = bad.GetComponent<TransformComponent>();
        scaled.Scale.x = 2;
        bool rejected = false;
        try { live->SetLocalTransform(bad, scaled); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "Scene transform API accepted scale on a live capsule parent");
        bad.GetComponent<TransformComponent>().Scale.x = 2;
        const auto feet = a->Feet;
        session.Update(float(interval));
        Check(!live->GetPhysics3DDiagnostic(liveFirst).empty() && world.Capsule(14)->Feet == feet,
              "Live inadmissible scale did not suspend probe");
        bad.GetComponent<TransformComponent>().Scale.x = 1;
        session.Update(float(interval));
        Check(world.Capsule(14)->Feet.x > feet.x, "Probe failed to recover from a corrected rigid transform");

        live->DestroyEntity(live->GetEntityByUUID(13));
        session.Update(0);
        const auto afterDestroy = world.RayCast({5, .5f, -2}, {-4, 0, 0}, {CollisionAll3D});
        Check(afterDestroy && afterDestroy->Entity == 12, "Destroy left a query-only body in the world");
        live->GetEntityByUUID(12).RemoveComponent<StaticCollider3DComponent>();
        Check(!world.RayCast({5, .5f, -2}, {-4, 0, 0}), "Removing component left a live body");
        live->DestroyEntity(live->GetEntityByUUID(15));
        session.Update(0);
        Check(!world.Capsule(15), "Destroy left a live probe");
        session.Stop();
        Check(!live->GetPhysics3D() && !loaded->GetPhysics3D(), "Stop leaked a world into the next scene");
    }
    session.Start(project, loaded);
    auto old = session.GetScene();
    session.Update(float(interval));
    Check(session.RequestSceneLoad("Empty.hazel"), "Scene replacement did not enqueue");
    session.Update(0);
    Check(!old->GetPhysics3D() && !session.GetScene()->GetPhysics3D(), "Scene replacement retained old physics");
    Check(session.RequestSceneLoad("Collision.hazel"), "Collision scene replacement did not enqueue");
    session.Update(0);
    Check(session.GetScene()->GetPhysics3D() && session.GetScene()->GetPhysics3D()->Clock().Ticks == 0,
          "Returning to a collision scene inherited simulation time");
    session.Stop();
    std::cout << "PASS: 3D filters, transformed bodies, prefab and scene persistence, fixed clock, Pause/Step, repeated Play/Stop, replacement and independent probes\n";

    if (course.empty()) return;
    auto obstacleCourse = CreateRef<Scene>();
    Check(SceneSerializer(obstacleCourse).DeserializeText(FileDocument::Read(course), false, ResourceLoading::MetadataOnly),
          "Failed to load Capsule Course");
    const auto clone = CreateRef<Scene>();
    Check(SceneSerializer(clone).DeserializeText(SceneSerializer(obstacleCourse).SerializeText(), false, ResourceLoading::MetadataOnly) &&
          SceneSerializer(clone).CaptureAuthoredState() == SceneSerializer(obstacleCourse).CaptureAuthoredState(),
          "Capsule Course failed to save and relaunch");
    obstacleCourse->DestroyEntity(obstacleCourse->GetPrimaryCameraEntity());
    obstacleCourse->GetEntityByUUID(120).GetComponent<CapsuleProbe3DComponent>().ReviewControls = false;
    auto run = [&](glm::vec3 spawn, auto check) {
        obstacleCourse->GetEntityByUUID(120).GetComponent<TransformComponent>().Translation = spawn;
        session.Start({}, obstacleCourse);
        auto& world = *session.GetScene()->GetPhysics3D();
        auto move = [&](glm::vec3 velocity, bool jump = false) {
            world.SetIntent(120, velocity, jump);
            session.Update(float(interval));
            return *world.Capsule(120);
        };
        for (int i = 0; i < 12; ++i) move({0, 0, 0});
        Check(world.Capsule(120)->Ground == CapsuleState3D::Support::Grounded, "Course spawn lacks support");
        check(world, move);
        session.Stop();
    };
    run({0, .06f, 1.65f}, [](auto&, auto move) {
        bool slide = false;
        for (int i = 0; i < 30; ++i) {
            auto state = move({1.2f, 0, -3.f});
            slide |= state.Feet.z > 1.24f && state.Feet.z < 1.31f &&
                     state.Resolved.x > .012f && std::abs(state.Resolved.z) < .006f;
        }
        Check(slide, "Capsule did not slide tangentially along the wall");
    });
    for (float x : {-3.82f, -1.16f})
        run({x, .06f, .10f}, [x](auto&, auto move) {
            CapsuleState3D state;
            for (int i = 0; i < 31; ++i) state = move({0, 0, -2.5f});
            if (x < -2) Check(state.Feet.y > .17f && state.Feet.z < -.78f, "Low step failed to climb");
            else Check(state.Feet.y < .09f && state.Feet.z > -.37f, "Tall step failed to block");
        });
    for (float x : {1.6f, 4.2f})
        run({x, .06f, -2.9f}, [x](auto& world, auto move) {
            const auto hit = world.RayCast({x, 5, -4.8f}, {0, -6, 0});
            Check(hit && hit->Entity == (x < 2 ? 104 : 105) && hit->Normal.z > .4f,
                  "Cooked hull returned wrong contact");
            float maxY = 0;
            for (int i = 0; i < 54; ++i)
                maxY = std::max(maxY, move({0, 0, -2.5f}).Feet.y);
            if (x < 2) Check(maxY > .6f, "Walkable ramp did not climb");
            else Check(maxY < .25f, "Steep ramp allowed a climb");
        });
    run({-4.7f, .06f, -4.49f}, [](auto&, auto move) {
        bool head = move({0, 0, 0}, true).HeadContact;
        for (int i = 0; i < 30; ++i) head |= move({0, 0, 0}).HeadContact;
        Check(head, "Jump did not report low ceiling contact");
    });
    run({0, .06f, -5.6f}, [](auto& world, auto move) {
        bool airborne = false, landed = false;
        for (int i = 0; i < 65; ++i) {
            const auto state = move({0, 0, -2.5f});
            airborne |= state.Ground != CapsuleState3D::Support::Grounded;
            landed |= airborne && state.GroundEntity == 106 && state.Ground == CapsuleState3D::Support::Grounded;
        }
        Check(airborne && landed, "Drop failed to lose support and reach the landing");
        Check(world.RestartCapsule(120) && move({0, 0, 0}).Feet.z > -5.61f, "Restart failed to recover from drop");
    });
    run({4.8f, .06f, 2.2f}, [](auto& world, auto move) {
        const auto ray = world.RayCast({4.8f, .8f, 2.2f}, {0, 0, -1.5f}, {CollisionAll3D});
        Check(ray && ray->Entity == 108, "Course query-only fixture was not queryable");
        CapsuleState3D state;
        for (int i = 0; i < 33; ++i) state = move({0, 0, -2.5f});
        Check(state.Feet.z < .9f, "Capsule responded to query-only geometry");
    });
    std::cout << "PASS: Capsule Course wall slide, low/tall steps, walkable/steep hulls, ceiling hit, edge drop, restart, and query-only agreement\n";
}
