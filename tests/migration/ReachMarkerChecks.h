#pragma once
#include "Hazel/Assets/ImportedAsset.h"
#include "Hazel/Scene/Prefab.h"

static void ReachMarkerChecks(const std::filesystem::path& assets)
{
    using namespace Hazel;
    const auto graphFile = assets / "ReachReview.hskgraph";
    const auto graph = ReadSkeletalGraph(graphFile);
    auto projectAssets = CreateRef<ProjectAssets>(assets);
    const auto course = ReadImport(assets / "Characters/Course/Import.himport");
    Check(course.Meshes.size() == 1, "Expected one imported Character Course mesh");
    const auto mesh = projectAssets->Mesh(course.Meshes.front().Output).Accepted;
    Check(bool(mesh) && graph.Reach.has_value(), "Missing reach oracle rig");
    const auto node = *graph.Reach;
    const auto clip = mesh->Geometry.Clips.front().Animation;
    const auto chain = clip->ResolveReachChain(node);
    Check(bool(chain), "Reach chain stable IDs did not resolve");
    SkeletalPlayback clock(clip);
    std::shared_ptr<SkeletalLocalPose> pose;
    clock.CaptureLocalPose(pose, nullptr, 0);
    const auto original = clock.SampleLocalPose(*pose, nullptr, 1);
    const auto shoulder = glm::vec3(original[(*chain)[0]][3]);
    const auto a = glm::distance(shoulder, glm::vec3(original[(*chain)[1]][3]));
    const auto b = glm::distance(glm::vec3(original[(*chain)[2]][3]), glm::vec3(original[(*chain)[1]][3]));
    const auto maximum = a + b;
    const auto solve = [&](std::string_view name, glm::vec3 target, float weight, float min = 0, float max = 180) {
        auto authored = node;
        authored.MinAngle = min;
        authored.MaxAngle = max;
        clock.CaptureLocalPose(pose, nullptr, 0);
        const auto result = clock.ApplyReach(*pose, authored, weight, *chain, {target, shoulder + glm::vec3(0, 0, 1), 1, {}});
        const auto matrices = clock.SampleLocalPose(*pose, nullptr, 1);
        for (const auto& matrix : matrices) Finite(matrix);
        Check(result.HasLimb, "Could not inspect original arm");
        Check(std::abs(glm::distance(result.Solved[0], result.Solved[1]) - a) < .00025f &&
              std::abs(glm::distance(result.Solved[1], result.Solved[2]) - b) < .00025f, "Reach changed segment lengths");
        std::cout << name << " residual " << result.Residual << " | lengths " << a << " " << b
                  << " | " << result.Status << '\n';
        return result;
    };
    const auto target = shoulder + glm::vec3(maximum * .7f, 0, 0);
    Check(solve("Reachable", target, 1).Residual < .002f, "Reachable target missed");
    Check(solve("Far", shoulder + glm::vec3(maximum + .5f, 0, 0), 1).Residual > .5f,
          "Unreachable target did not clamp");
    Check(solve("Nearly straight", shoulder + glm::vec3(maximum * .997f, 0, 0), 1).Residual < .01f,
          "Near-extension reach is unstable");
    const auto folded = solve("Folded at root", shoulder, 1);
    Check(folded.Residual >= std::abs(a - b) - .00025f &&
          folded.Residual < std::abs(a - b) + .001f, "Folded reach exceeded its geometric limit");
    const auto axial = shoulder + glm::vec3(0, 0, maximum * .7f);
    const auto poleAligned = solve("Collinear pole", axial, 1);
    Check(poleAligned.Residual < .002f && poleAligned.Solved == solve("Repeated pole", axial, 1).Solved,
          "Collinear pole fallback is unstable");
    const auto zero = solve("Weight zero", target, 0);
    Check(zero.Original == zero.Solved && clock.SampleLocalPose(*pose, nullptr, 1) == original,
          "Weight zero altered the pose");
    const auto half = solve("Weight half", target, .5f);
    Check(half.Solved != half.Original && half.Residual > .002f, "Partial weight did not blend");
    const auto bad = solve("Nonfinite", {NAN, 0, 0}, 1);
    Check(!bad.HasTarget && clock.SampleLocalPose(*pose, nullptr, 1) == original, "Invalid target changed the pose");
    const auto angleLimited = solve("Elbow limit", target, 1, 0, 50);
    const auto angle = glm::degrees(std::acos(glm::dot(glm::normalize(angleLimited.Solved[0] - angleLimited.Solved[1]),
                                                     glm::normalize(angleLimited.Solved[2] - angleLimited.Solved[1]))));
    Check(angle <= 50.2f, "Authored angle limit was exceeded");
    Check(!clip->ResolveReachChain(TwoBoneReach{{node.Joints[2], node.Joints[1], "missing"}}),
          "Missing or reversed chain accepted");

    auto scenes = CreateRef<Scene>();
    auto parent = scenes->CreateEntity("rotated parent");
    parent.GetComponent<TransformComponent>().Rotation.y = .73f;
    auto actor = scenes->CreateEntity("actor");
    scenes->Reparent(actor, parent, TransformPolicy::KeepLocal);
    auto worldReach = node;
    worldReach.TargetEntity = 0;
    worldReach.Target = glm::vec3(scenes->GetWorldTransform(actor) * glm::vec4(target, 1));
    worldReach.Pole = glm::vec3(scenes->GetWorldTransform(actor) * glm::vec4(shoulder + glm::vec3(0, 0, 1), 1));
    auto resolved = scenes->ResolveReachInputs(actor, worldReach);
    Check(resolved.Target && glm::distance(*resolved.Target, target) < .0001f, "Rotated parent conversion is incorrect");
    auto& parentTransform = parent.GetComponent<TransformComponent>();
    parentTransform.Translation = {3, 2, -1};
    parentTransform.Scale = glm::vec3(1.6f);
    worldReach.Target = glm::vec3(scenes->GetWorldTransform(actor) * glm::vec4(target, 1));
    const auto scaled = scenes->ResolveReachInputs(actor, worldReach);
    Check(scaled.Target && glm::distance(*scaled.Target, target) < .0001f &&
          std::abs(scaled.WorldUnitsPerModelUnit - 1.6f) < .00001f, "Uniform parent conversion is incorrect");
    parentTransform.Scale.x = 2;
    Check(!scenes->ResolveReachInputs(actor, worldReach).Target, "Nonuniform world transform was accepted");
    parentTransform.Scale.x = -1.6f;
    Check(!scenes->ResolveReachInputs(actor, worldReach).Target, "Mirrored world transform was accepted");
    parentTransform.Scale.x = 1.6f;
    auto external = scenes->CreateEntity("Shared beacon");
    external.GetComponent<TransformComponent>().Translation = {2,3,4};
    worldReach.TargetEntity = external.GetUUID();
    auto duplicate = scenes->DuplicateEntity(actor);
    auto detached = Scene::ExtractSubtree(actor);
    auto firstRig = scenes->InstantiateEntity(Prefab::GetEntity(detached), {});
    TransformComponent offset;
    offset.Translation.x = 2;
    auto secondRig = scenes->InstantiateEntity(Prefab::GetEntity(detached), offset);
    for (auto rig : {actor, duplicate, firstRig, secondRig}) {
        auto input = scenes->ResolveReachInputs(rig, worldReach);
        Check(input.Target && glm::distance(glm::vec3(scenes->GetWorldTransform(rig) * glm::vec4(*input.Target,1)),
                                           glm::vec3(2,3,4)) < .0001f, "Shared external reach changed on instance");
    }
    auto alternate = scenes->CreateEntity("Other beacon");
    auto independent = worldReach;
    independent.TargetEntity = alternate.GetUUID();
    scenes->DestroyEntity(external);
    const auto missing = scenes->ResolveReachInputs(secondRig, worldReach);
    Check(!missing.Target && missing.Error.find("Position") != std::string::npos &&
          scenes->ResolveReachInputs(secondRig, independent).Target, "Stale shared target was retargeted");
    auto restored = scenes->CreateEntityWithUUID(worldReach.TargetEntity, "Restored beacon");
    restored.GetComponent<TransformComponent>().Translation = {2,3,4};
    auto reopened = CreateRef<Scene>();
    Check(SceneSerializer(reopened).DeserializeText(SceneSerializer(scenes).SerializeText()) &&
          reopened->ResolveReachInputs(reopened->GetEntityByUUID(firstRig.GetUUID()), worldReach).Target,
          "Restored world target lost after reopen");
    worldReach.TargetEntity = 9999;
    Check(!scenes->ResolveReachInputs(actor, worldReach).Target, "Missing entity resolved to an arbitrary point");
    std::cout << "PASS: rotated, translated and positively uniform parents; nonuniform, mirrored and missing target fallback\n";

    SkeletalGraph events;
    events.States[0].Clip = mesh->Geometry.Clips[0].ID;
    events.States[1].Clip = mesh->Geometry.Clips[1].ID;
    events.States[2].Clip = events.States[0].Clip;
    const double duration = mesh->Geometry.Clips[0].Animation->Info().Duration;
    const auto markers = [&](const auto&) {
        return ClipMarkerLibrary{{events.States[0].Clip, {{"Entry", 0}, {"B", .5}, {"A", .5}, {"End", duration}}},
                                 {events.States[1].Clip, {{"Fade entry", 0}, {"Fade advance", .25}}}};
    };
    SkeletalGraphPlayback first(CompileSkeletalGraph(events, mesh->Geometry.Clips, {}, markers));
    SkeletalGraphPlayback second(CompileSkeletalGraph(events, mesh->Geometry.Clips, {}, markers));
    const auto expect = [](std::string_view tag, SkeletalGraphPlayback& playback, std::vector<std::string> wanted) {
        std::vector<std::string> seen;
        for (auto hit : playback.MarkerHits())
            seen.push_back(playback.Graph().Markers[hit.State][hit.Marker].Name);
        std::cout << tag << ':';
        for (const auto& name : seen) std::cout << ' ' << name;
        std::cout << '\n';
        Check(seen == wanted, "Unexpected marker sequence");
    };
    first.Advance(.5, false, true);
    expect("Exact entry and equal-time ordering", first, {"Entry", "B", "A"});
    first.Advance(.125, false, true);
    expect("Open left endpoint", first, {});
    first.Advance(duration - .625, false, true);
    expect("Loop end then zero", first, {"End", "Entry"});
    second.Advance(.25, false, true);
    expect("Independent instance", second, {"Entry"});
    second.Advance(.25, false, true);
    expect("Independent boundary", second, {"B", "A"});
    first.Reset();
    first.Sample();
    expect("Reset and inspect pose", first, {});
    first.Advance(.5);
    expect("Preview stepping", first, {});
    first.Reset();
    first.Advance(.5, false, true);
    expect("Restart", first, {"Entry", "B", "A"});
    events.Transitions = {{0, 1, 0, true, 1, .5}};
    SkeletalGraphPlayback fade(CompileSkeletalGraph(events, mesh->Geometry.Clips, {}, markers));
    fade.Advance(.25, false, true);
    fade.SetFloat("Speed", 1);
    fade.Advance(.25, true, true);
    expect("Fade activation with source boundary suppressed", fade, {"Fade entry"});
    fade.Advance(.25, true, true);
    expect("Fade destination advances", fade, {"Fade advance"});
    fade.Advance(.25, true, true);
    expect("Fade completion", fade, {});
    events.Transitions.clear();
    events.States[0].Loop = false;
    events.States[0].Start = .5;
    SkeletalGraphPlayback oneShot(CompileSkeletalGraph(events, mesh->Geometry.Clips, {}, markers));
    oneShot.Advance(duration - .5, false, true);
    expect("Offset entry and one-shot end", oneShot, {"B", "A", "End"});
    oneShot.Advance(.5, false, true);
    expect("Held one-shot", oneShot, {});
    std::cout << "PASS: reach numerics and ordered tick markers\n";
}
