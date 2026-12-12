#pragma once

static void RootMotionChecks(const std::filesystem::path& analytic, const std::filesystem::path& course)
{
    using namespace Hazel;
    constexpr double tick = PhysicsClock3D::Interval;
    constexpr double pi = 3.14159265358979323846;
    auto mesh = ReadMeshAsset(course.parent_path(), analytic.lexically_relative(course.parent_path()));
    const auto clip = [&](std::string_view name) -> const SkeletalLibraryClip& {
        const auto found = std::find_if(mesh.Geometry.Clips.begin(), mesh.Geometry.Clips.end(),
            [&](const auto& entry) { return entry.Animation->Info().Name == name; });
        Check(found != mesh.Geometry.Clips.end(), "Analytic motion clip missing");
        return *found;
    };
    double maxPositionError = 0, maxYawError = 0;
    const auto check = [&](PlanarMotion measured, glm::dvec2 position, double yaw, const char* message) {
        const double pe = glm::distance(measured.Translation, position), ye = std::abs(measured.Yaw - yaw);
        Check(pe < .001 && ye < .001, message);
        maxPositionError = std::max(maxPositionError, pe);
        maxYawError = std::max(maxYawError, ye);
    };
    SkeletalPlayback walk(clip("Linear").Animation);
    walk.SetRootMotion({"node:0", RootPolicy::Extract, 0});
    check(walk.AdvanceRoot(1.75), {1.75, 0}, 0, "Linear root motion lost the nonzero start origin");
    check(walk.AdvanceRoot(.25), {.25, 0}, 0, "Exact endpoint double counted the cycle");
    check(walk.AdvanceRoot(6.5), {6.5, 0}, 0, "Three full wraps and residual did not compose");
    walk.Seek(1.25);
    check(walk.AdvanceRoot(.25), {.25, 0}, 0, "Seek replayed skipped motion");
    Check(std::abs(walk.Sample()[3][3].x - 1.f) < .001f && std::abs(walk.Sample()[3][3].y - 1.375f) < .001f,
          "Residual pose changed planar attachment origin or authored Y");
    walk.SetRootMotion({"node:0", RootPolicy::KeepInPose, 0});
    Check(std::abs(walk.Sample()[3][3].x - 2.5f) < .001f, "Keep in Pose stripped the preview trajectory");
    walk.SetRootMotion({"node:0", RootPolicy::InPlace, 0});
    const auto inPlace = walk.AdvanceRoot(tick);
    check(inPlace, {0, 0}, 0, "In-place clip contributed movement");

    for (const auto name : {"Left", "Right"})
    {
        const double sign = name == std::string_view("Left") ? 1 : -1;
        SkeletalPlayback turn(clip(name).Animation);
        turn.SetRootMotion({"node:0", RootPolicy::Extract, 0});
        // P(0) is (1, 0). A(2) maps that origin to (1.5, 0),
        // so the cycle's translation is (1.5, sign). The second
        // copy contributes (1, -1.5*sign), after the quarter turn.
        check(turn.AdvanceRoot(4), {2.5, -.5 * sign}, sign * pi, "Quarter turn composition differs");
        turn.Seek(0);
        turn.SetLoop(false);
        check(turn.AdvanceRoot(2.5), {1.5, sign}, sign * pi / 2, "One-shot turn did not clamp");
        check(turn.AdvanceRoot(1), {0, 0}, 0, "Ended turn advanced twice");
    }
    SkeletalPlayback winding(clip("Winding").Animation);
    winding.SetRootMotion({"node:0", RootPolicy::Extract, 0});
    check(winding.AdvanceRoot(4), {0, 0}, 4 * pi, "Full yaw revolutions were wrapped away");

    SkeletalGraph blend;
    for (auto& state : blend.States) state.Clip = clip("Linear").ID;
    blend.States[0].Root = {"node:0", RootPolicy::Extract, pi / 2};
    blend.States[1].Root = {"node:0", RootPolicy::InPlace, 0};
    blend.Transitions = {{0, 1, 0, true, 1, 2 * tick}};
    SkeletalGraphPlayback playback(CompileSkeletalGraph(blend, mesh.Geometry.Clips));
    playback.SetFloat("Speed", 1);
    playback.Advance(tick, true);
    check(playback.RootDelta(), {0, -tick}, 0, "Fade entry dropped the source interval or moved its destination");
    Check(playback.Inspect().Weight == 0 && playback.Inspect().DestinationTime == 0,
          "New destination did not sample its entry time");
    playback.Advance(tick, true);
    check(playback.RootDelta(), {0, -tick / 2}, 0, "Crossfade intervals were not weighted in actor space");
    playback.Advance(tick, true);
    check(playback.RootDelta(), {0, 0}, 0, "In-place destination kept source motion");
    playback.Reset();
    check(playback.RootDelta(), {0, 0}, 0, "Reset retained an interval");
    std::cout << "PASS planar oracle: max " << maxPositionError * 1000 << " mm, "
              << maxYawError * 180 / pi << " degrees\n";

    auto authored = CreateRef<Scene>();
    authored->SetAssets(CreateRef<ProjectAssets>(course.parent_path()));
    Check(SceneSerializer(authored).DeserializeText(FileDocument::Read(course), false, ResourceLoading::MetadataOnly),
          "Cannot open root-motion course");
    auto restored = CreateRef<Scene>();
    restored->SetAssets(authored->GetAssets());
    Check(SceneSerializer(restored).DeserializeText(SceneSerializer(authored).SerializeText(), false, ResourceLoading::MetadataOnly),
          "Cannot reload root-motion course");
    authored = restored;
    authored->DestroyEntity(authored->GetPrimaryCameraEntity());
    authored->GetEntityByUUID(120).RemoveComponent<ScriptComponent>();
    authored->GetEntityByUUID(121).RemoveComponent<ScriptComponent>();
    RuntimeSession session;
    session.Start({}, authored);
    const auto scene = session.GetScene();
    scene->Presentation().SceneReferred = false;
    const auto player = scene->GetEntityByUUID(120), second = scene->GetEntityByUUID(121);
    const auto motion = [&](Entity actor) {
        Scene::CharacterMotion result;
        Check(scene->GetCharacterMotion(actor, result), "Missing root-motion capsule");
        return result;
    };
    const auto feet = [&](Entity actor) { return glm::vec3(scene->GetWorldTransform(actor)[3]); };
    const auto frames = [&](int count) {
        for (int i = 0; i < count; ++i) session.Update(float(tick));
    };
    frames(12);
    scene->SetCharacterMove(player, {0, 0, -1}, 1.35f);
    frames(32);
    const auto requested = motion(player).RequestedPlanar;
    Check(motion(player).RootDriven && std::abs(requested.z + 1.35 * tick) < .001 &&
          glm::distance(requested, motion(player).ResolvedPlanar) < .001, "Free walk differs from the stride oracle");
    scene->SetCharacterMove(second, {-1, 0, 0}, 1.35f);
    scene->SetCharacterFacing(second, {-1, 0, 0});
    const auto start = feet(second);
    session.Update(float(tick * 4.001));
    frames(27);
    Check(feet(second).x < start.x - .45f && std::abs(feet(second).z - start.z) < .001f &&
          glm::distance(feet(second), scene->GetPhysics3D()->Capsule(121)->Feet) < .001f,
          "Multiple fixed ticks or rotated parent applied a duplicate or misoriented step");
    scene->SetCharacterMove(second, {}, 0);
    scene->SetCharacterMove(player, {0, 0, -1}, 3.5f);
    frames(100);
    const auto wall = feet(player);
    const auto blocked = motion(player);
    Check(blocked.Blocked && std::abs(wall.z - 1.28f) < .05f && blocked.RequestedPlanar.z < -.055f &&
          std::abs(blocked.ResolvedPlanar.z) < .001f, "Blocked root motion tunneled or discarded its diagnostic");
    scene->SetCharacterMove(player, {0, 0, 1}, 3.5f);
    frames(1);
    const auto reverse = motion(player);
    Check(std::abs(reverse.ResolvedPlanar.z - 3.5 * tick) < .001, "Wall retained motion after direction change");
    scene->SetCharacterMove(player, {0, 0, -1}, 3.5f);
    frames(12);
    Check(motion(player).Blocked, "Second wall approach failed to block");
    scene->DestroyEntity(scene->GetEntityByUUID(101));
    frames(1);
    const auto released = motion(player);
    Check(!released.Blocked && std::abs(released.ResolvedPlanar.z + 3.5 * tick) < .001,
          "Removing the wall applied displacement rejected on earlier ticks");
    scene->SetCharacterRootMotion(player, false);
    frames(1);
    Check(!motion(player).RootDriven && glm::length(motion(player).RequestedPlanar) == 0.f &&
          glm::length(motion(player).ResolvedPlanar) < .001f, "Mode change replayed root movement");
    scene->SetCharacterRootMotion(player, true);
    scene->RequestCharacterRestart(player);
    frames(1);
    Check(glm::distance(feet(player), glm::vec3(0, 0, 3.24f)) < .002f &&
          glm::length(motion(player).RequestedPlanar) == 0, "Restart retained a step from the wall");
    frames(3);
    scene->RequestCharacterTurn(player, 1);
    double turnYaw = 0;
    for (int i = 0; i < 120; ++i)
    {
        frames(1);
        turnYaw += motion(player).ResolvedYaw;
        Check(std::abs(motion(player).RequestedYaw - motion(player).ResolvedYaw) < .0001f,
              "Symmetric capsule rejected clip yaw");
    }
    Check(std::abs(turnYaw - pi / 2) < .002, "Authored left turn did not resolve 90 degrees");
    const auto turnEnd = feet(player);
    scene->RequestCharacterJump(player);
    frames(120);
    Check(motion(player).JumpTick && motion(player).LandTick > motion(player).JumpTick &&
          glm::distance(glm::vec2(feet(player).x, feet(player).z), glm::vec2(turnEnd.x, turnEnd.z)) < .001f,
          "Stationary jump or landing emitted planar root movement");
    std::cout << "PASS controller oracle: free walk " << -requested.z << " m/tick, wall Z " << wall.z
              << ", requested " << blocked.RequestedPlanar.z << ", resolved " << blocked.ResolvedPlanar.z
              << ", reversal " << reverse.ResolvedPlanar.z << ", wall removed " << released.ResolvedPlanar.z << ", turn " << turnYaw * 180 / pi << " degrees\n";
    session.Stop();

    // Fresh wall, followed by a free-flight steering check after restart.
    session.Start({}, authored);
    const auto flight = session.GetScene();
    flight->Presentation().SceneReferred = false;
    const auto flyer = flight->GetEntityByUUID(120);
    const auto sample = [&] {
        Scene::CharacterMotion value;
        Check(flight->GetCharacterMotion(flyer, value), "Missing airborne controller");
        return value;
    };
    frames(12);
    flight->SetCharacterMove(flyer, {0, 0, -1}, 3.5f);
    frames(23);
    const float beforeJump = sample().Velocity.z;
    Check(beforeJump < -3.45f && flight->RequestCharacterJump(flyer), "Could not stage moving wall jump");
    frames(1);
    Check(sample().JumpTick && std::abs(sample().Velocity.z - beforeJump) < .01f,
          "Accepted takeoff did not carry resolved speed");
    bool blockedInAir = false;
    for (int i = 0; i < 38; ++i)
    {
        frames(1);
        const auto motion = sample();
        if (!motion.LocomotionGrounded && motion.Blocked && std::abs(motion.Velocity.z) < .03f)
        {
            blockedInAir = true;
            break;
        }
    }
    Check(blockedInAir, "Airborne wall did not stop planar travel");
    flight->SetCharacterMove(flyer, {}, 0);
    flight->DestroyEntity(flight->GetEntityByUUID(101));
    const auto wallFeet = flight->GetPhysics3D()->Capsule(120)->Feet;
    frames(6);
    const auto afterWall = flight->GetPhysics3D()->Capsule(120)->Feet;
    Check(std::abs(wallFeet.z - afterWall.z) < .001f && std::abs(sample().Velocity.z) < .03f,
          "Removing the wall restored rejected airborne velocity");

    flight->RequestCharacterRestart(flyer);
    frames(7);
    flight->SetCharacterMove(flyer, {1, 0, 0}, 1.35f);
    flight->SetCharacterFacing(flyer, {1, 0, 0});
    frames(25);
    flight->RequestCharacterJump(flyer);
    frames(1);
    const auto beforeSteer = sample().ResolvedPlanar / float(tick);
    Check(beforeSteer.x > 1.3f && sample().JumpTick, "Air steering did not start with resolved lateral speed");
    flight->SetCharacterMove(flyer, {0, 0, 1}, 1.35f);
    frames(1);
    const auto afterSteer = sample().ResolvedPlanar / float(tick);
    const float steering = glm::length(afterSteer - beforeSteer);
    Check(afterSteer.z > .04f && steering <= 6.f * float(tick) + .001f &&
          glm::length(afterSteer) <= glm::length(beforeSteer) + .001f,
          "Air steering exceeded its acceleration or resolved-speed bound");
    std::cout << "PASS airborne controller: planar wall release " << afterWall.z - wallFeet.z
              << " m across six ticks, one-tick steering change " << steering << " m/s\n";
    session.Stop();
}
