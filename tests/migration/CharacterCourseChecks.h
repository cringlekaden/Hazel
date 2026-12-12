#pragma once

static void CharacterCourseChecks(const std::filesystem::path& course)
{
    using namespace Hazel;
    using Ground = CapsuleState3D::Support;
    constexpr double interval = PhysicsClock3D::Interval;
    auto authored = CreateRef<Scene>();
    authored->SetAssets(CreateRef<ProjectAssets>(course.parent_path()));
    Check(SceneSerializer(authored).DeserializeText(FileDocument::Read(course), false, ResourceLoading::MetadataOnly),
          "Character Course failed to load");
    auto reopened = CreateRef<Scene>();
    Check(SceneSerializer(reopened).DeserializeText(SceneSerializer(authored).SerializeText(), false, ResourceLoading::MetadataOnly) &&
          SceneSerializer(reopened).CaptureAuthoredState() == SceneSerializer(authored).CaptureAuthoredState(),
          "Character Course save and relaunch differ");
    authored->DestroyEntity(authored->GetPrimaryCameraEntity());
    auto spawn = authored->GetEntityByUUID(120);
    spawn.RemoveComponent<ScriptComponent>();
    authored->GetEntityByUUID(121).RemoveComponent<ScriptComponent>();
    const auto mesh = authored->GetAssets()->Mesh(authored->GetEntityByUUID(123).GetComponent<MeshRendererComponent>().Mesh).Accepted;
    Check(bool(mesh), "Character Course mesh unavailable");

    RuntimeSession session;
    auto begin = [&](glm::vec3 feet) {
        spawn.GetComponent<TransformComponent>().Translation = feet;
        session.Start({}, authored);
        auto runtime = session.GetScene();
        runtime->Presentation().SceneReferred = false; // The headless simulation has no display target.
        return runtime;
    };
    auto update = [&](unsigned ticks = 1) {
        for (unsigned step = 0; step < ticks; ++step) session.Update(float(interval));
    };
    auto effective = [](SkeletalGraphPlayback& graph) {
        const auto sample = graph.Inspect();
        return sample.Transitioning ? sample.Destination : sample.Active;
    };

    auto scene = begin({0, 0, 3.24f});
    auto player = scene->GetEntityByUUID(120);
    auto second = scene->GetEntityByUUID(121);
    auto motion = [&](Entity entity) {
        Scene::CharacterMotion value;
        Check(scene->GetCharacterMotion(entity, value), "Character instance missing");
        return value;
    };
    auto feet = [&](Entity entity) {
        return glm::vec3(scene->GetWorldTransform(entity)[3]);
    };
    auto phase = [&]() { return effective(*scene->AnimationGraph(scene->GetEntityByUUID(123), mesh->Geometry)); };
    Check(motion(player).JumpTick == 0 && motion(player).LandTick == 0, "Play inherited events");
    update(12);
    Check(motion(player).Ground == Ground::Grounded && motion(player).LandTick == 0,
          "Initial support emitted a landing");
    Check(!scene->SetCharacterMove(player, {NAN, 0, 1}, 3) &&
          !scene->SetCharacterMove(player, {0, 0, -1}, -1) && !scene->SetCharacterFacing(player, {0, 1, 0}) &&
          !scene->RequestCharacterJump(spawn), "Invalid or cross-scene intent was accepted");

    Check(scene->SetCharacterMove(player, {0, 0, -8}, 1.35f), "Walk command rejected");
    update(22);
    Check(std::abs(motion(player).Velocity.z + 1.35f) < .01f && phase() == SkeletalGraph::Walk,
          "Resolved walk failed to select Walk");
    Check(scene->SetCharacterMove(player, {0, 0, -2}, 3.5f), "Run command rejected");
    update(20);
    Check(phase() == SkeletalGraph::Run, "Resolved run failed to select Run");
    update(50);
    Check(feet(player).z > 1.24f && feet(player).z < 1.32f && std::abs(motion(player).Velocity.z) < .01f &&
          phase() == SkeletalGraph::Idle, "Wall allowed penetration or graph did not settle to Idle");
    Check(scene->SetCharacterMove(player, {1, 0, -3}, 3.5f) && scene->SetCharacterFacing(player, {1, 0, 0}),
          "Slide and turn commands rejected");
    const auto beforeSlide = feet(player);
    update(15);
    Check(feet(player).x > beforeSlide.x + .15f && std::abs(feet(player).z - beforeSlide.z) < .03f &&
          motion(player).Facing.x > .99f && phase() == SkeletalGraph::Walk, "Wall slide, turning or resolved speed graph differs");

    scene->SetCharacterMove(player, {}, 0);
    const auto secondStart = feet(second);
    Check(scene->SetCharacterMove(second, {-1, 0, 0}, 1.35f), "Second player command rejected");
    update(16);
    Check(phase() == SkeletalGraph::Idle && feet(second).x < secondStart.x - .25f &&
          glm::distance(feet(second), scene->GetPhysics3D()->Capsule(121)->Feet) < .001f &&
          effective(*scene->AnimationGraph(scene->GetEntityByUUID(124), mesh->Geometry)) == SkeletalGraph::Walk,
          "Second character lost independence or world pose through its rotated parent");
    scene->SetCharacterMove(second, {}, 0);
    const auto firstTick = scene->GetPhysics3D()->Clock().Ticks;
    Check(scene->RequestCharacterJump(player), "Jump press was rejected");
    session.Update(float(interval / 2));
    Check(scene->GetPhysics3D()->Clock().Ticks == firstTick && motion(player).JumpTick == 0,
          "A zero-tick frame consumed the jump");
    session.Update(float(8 * interval));
    const auto jump = motion(player).JumpTick;
    Check(jump == firstTick + 1 && scene->GetPhysics3D()->Clock().Ticks == firstTick + 4 &&
          motion(second).JumpTick == 0 && phase() == SkeletalGraph::Jump,
          "Catch-up dropped or repeated the jump, crossed instances, or missed Jump");
    bool fall = false, landClip = false;
    unsigned landings = 0;
    uint64_t lastLand = 0;
    for (int i = 0; i < 145; ++i)
    {
        update();
        fall |= phase() == SkeletalGraph::Fall;
        landClip |= phase() == SkeletalGraph::Land;
        if (const auto event = motion(player).LandTick; event != lastLand) { ++landings; lastLand = event; }
        Check(motion(player).JumpTick == jump, "Jump edge fired again without another press");
    }
    Check(fall && landClip && landings == 1 && phase() == SkeletalGraph::Idle,
          "Jump did not fall, land once, and leave the landing clip");

    scene->RequestCharacterJump(player);
    scene->SetCharacterMove(player, {1, 0, 0}, 3.5f);
    scene->ClearCharacterCommands();
    update(4);
    Check(motion(player).JumpTick == jump && glm::length(motion(player).Velocity) < .02f,
          "Input cancellation left an edge or held command active");
    Check(scene->RequestCharacterRestart(player), "Restart command rejected");
    update();
    Check(std::abs(feet(player).z - 3.24f) < .001f && motion(player).JumpTick == 0 &&
          motion(player).LandTick == 0 && phase() == SkeletalGraph::Idle,
          "Restart failed to restore authored spawn and reset signals");
    session.Stop();
    Scene::CharacterMotion retired;
    Check(!scene->GetPhysics3D() && !scene->GetCharacterMotion(player, retired),
          "Stop left character runtime available");

    auto station = [&](glm::vec3 spawnFeet) {
        scene = begin(spawnFeet);
        player = scene->GetEntityByUUID(120);
        update(12);
    };
    station({-3.82f, 0, .1f});
    scene->SetCharacterMove(player, {0, 0, -1}, 2.5f);
    update(31);
    Check(feet(player).y > .17f && feet(player).z < -.78f, "Controller failed the allowed step");
    session.Stop();
    station({-1.16f, 0, .1f});
    scene->SetCharacterMove(player, {0, 0, -1}, 2.5f);
    update(45);
    Check(feet(player).y < .09f && feet(player).z > -.37f && phase() == SkeletalGraph::Idle,
          "Controller or graph failed the blocked step");
    session.Stop();
    station({-4.7f, 0, -4.49f});
    scene->RequestCharacterJump(player);
    bool ceiling = false;
    for (int i = 0; i < 45; ++i)
    {
        update();
        ceiling |= scene->GetPhysics3D()->Capsule(120)->HeadContact;
    }
    Check(ceiling && motion(player).LandTick > motion(player).JumpTick,
          "Low ceiling did not stop the jump or allow a landing");
    session.Stop();
    station({0, 0, -5.6f});
    scene->SetCharacterMove(player, {0, 0, -1}, 2.5f);
    bool dropped = false;
    for (int i = 0; i < 65; ++i)
    {
        update();
        dropped |= phase() == SkeletalGraph::Fall;
    }
    Check(dropped && motion(player).JumpTick == 0 && motion(player).LandTick && feet(player).y < -.95f,
          "Ledge did not drive Fall and Land without a jump");
    session.Stop();

    SkeletalGraphPlayback preview(CompileSkeletalGraph(ReadSkeletalGraph(course.parent_path() / "CharacterCourse.hskgraph"),
                                                       mesh->Geometry.Clips));
    station({0, 0, 3.24f});
    const double warmTime = scene->AnimationGraph(scene->GetEntityByUUID(123), mesh->Geometry)->Inspect().SourceTime;
    for (unsigned i = 0; i < 12; ++i)
    {
        preview.SetCharacterMotion(0, 0, true, false, false, false);
        preview.Advance(interval);
    }
    Check(std::abs(preview.Inspect().SourceTime - warmTime) < 1e-9, "Preview and runtime idle clocks differ");
    scene->SetCharacterMove(player, {0, 0, -1}, 1.35f);
    for (unsigned i = 0; i < 7; ++i)
    {
        update();
        preview.SetCharacterMotion(1.35f, 1.35f, true, false, false, false);
        preview.Advance(interval);
    }
    auto* live = scene->AnimationGraph(scene->GetEntityByUUID(123), mesh->Geometry);
    Check(preview.Inspect().Weight == live->Inspect().Weight &&
          preview.Sample() == live->Sample(), "Preview and resolved runtime poses differ at the walk blend");
    update(20);
    const auto rootDisplay = [&] { return glm::vec3(scene->GetRenderWorldTransform(player)[3]); };
    const auto rig = scene->GetEntityByUUID(123);
    const auto poseAtTick = scene->PosedGeometry(rig, mesh->Geometry);
    const auto beforeSubstep = rootDisplay();
    const auto resolved = feet(player);
    const auto tick = scene->GetPhysics3D()->Clock().Ticks;
    session.Update(float(interval / 2));
    const auto half = rootDisplay();
    Check(scene->GetPhysics3D()->Clock().Ticks == tick && feet(player) == resolved &&
          half.z < beforeSubstep.z && half.z > resolved.z,
          "A substep frame failed to advance display motion independently of collision");
    const auto poseBetween = scene->PosedGeometry(rig, mesh->Geometry);
    Check(poseAtTick != poseBetween &&
          poseAtTick->Vertices.front().Position != poseBetween->Vertices.front().Position,
          "A substep frame reused the fixed-tick skin pose");
    scene->SetPaused(true);
    session.Update(1.f);
    Check(rootDisplay() == half && feet(player) == resolved, "Pause did not freeze display and simulation");
    scene->Step();
    session.Update(1.f);
    const auto stepped = rootDisplay();
    Check(scene->GetPhysics3D()->Clock().Ticks == tick + 1 && glm::distance(stepped, feet(player)) < .001f,
          "Step did not present the newly resolved pose");
    scene->SetPaused(false);
    session.Update(float(interval / 4));
    Check(glm::distance(rootDisplay(), stepped) < .001f, "Resume rewound a manually stepped pose");
    scene->RequestCharacterRestart(player);
    update();
    Check(glm::distance(rootDisplay(), feet(player)) < .001f && std::abs(rootDisplay().z - 3.24f) < .001f,
          "Restart blended across the spawn cut");
    session.Stop();
    std::cout << "PASS: Character Course persistence, resolved movement and graph, two actors, buffered jump, input cancellation, head hit, drop, landing, restart, Stop, and preview parity\n";
}
