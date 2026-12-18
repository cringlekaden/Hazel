#pragma once

#include "Hazel/Animation/SkeletalGraph.h"

// Compare the complete submission with the independently timed, transport-driven reference
// using the same accepted rig. SkeletalMetalChecks owns the analytic per-pixel raster oracle.
static int SkeletalFixedMetalChecks(const std::filesystem::path& output, const std::filesystem::path& descriptor)
{
    using namespace Hazel;
    Log::Init();
    auto spec = Specification(output);
    spec.RendererMode = RendererInitialization::Drawing;
    Application app(spec);
    const auto copy = output / ("fixed-course-" + std::to_string(uint64_t(UUID())));
    std::filesystem::copy(descriptor.parent_path(), copy, std::filesystem::copy_options::recursive);
    const auto project = Project::LoadCandidate(copy / descriptor.filename());
    Check(bool(project), "Cannot open private analytic fixture");
    const auto live = project->LoadScene(project->GetConfig().StartScene);
    const auto reference = project->LoadScene(project->GetConfig().StartScene);
    auto rig = live->GetEntityByUUID(105);
    auto& binding = rig.GetComponent<MeshRendererComponent>();
    const auto mesh = live->GetAssets()->Mesh(binding.Mesh).Accepted;
    SkeletalGraph graph;
    graph.ID = "analytic-fixed";
    graph.States.resize(1);
    graph.States.front().ID = "strip";
    graph.States.front().Clip = mesh->Geometry.Clips.front().ID;
    binding.SkeletalGraph = "AnalyticFixed.hskgraph";
    std::ofstream(project->GetAssetRoot() / binding.SkeletalGraph) << WriteSkeletalGraph(graph);
    live->DestroyEntity(live->GetPrimaryCameraEntity());
    live->OnRuntimeStart();
    live->Presentation().Shadows.Enabled = reference->Presentation().Shadows.Enabled = true;
    constexpr float dt = float(PhysicsClock3D::Interval);

    SceneCameraView camera;
    camera.Position = {-1,1,5};
    camera.ToCamera = {0,0,1};
    camera.Orthographic = true;
    camera.View = glm::lookAt(camera.Position, camera.Position-camera.ToCamera, {0,1,0});
    camera.Projection = glm::ortho(-3.f,3.f,-3.f,3.f,.1f,20.f);
    camera.ViewProjection = camera.Projection * camera.View;
    double worst = 0;
    int ticks = 0;
    for (double time : {0., .5, 1.25, 1.5 + 1./120})
    {
        if (time > 0)
        {
            live->Presentation().SceneReferred = false; // Advance offscreen without a presentation target.
            const auto completed = int(std::floor(time * 60)) + 1;
            for (; ticks < completed; ++ticks) live->OnUpdateRuntime(dt);
            const double fraction = time * 60 - std::floor(time * 60);
            if (fraction > 0) live->OnUpdateRuntime(float(fraction * dt));
            live->Presentation().SceneReferred = true;
        }
        reference->AnimationTransport(reference->GetEntityByUUID(105)).Time = time;
        const auto frame = SceneRenderer::Collect(*live,camera,{256,256});
        const auto control = SceneRenderer::Collect(*reference,camera,{256,256});
        const auto strip = [](const auto& submission) -> const SubmittedMesh& {
            const auto found = std::find_if(submission.Meshes.begin(), submission.Meshes.end(),
                [](const auto& draw){ return draw.Identity == 105; });
            Check(found != submission.Meshes.end() && found->Posed, "Missing posed strip");
            return *found;
        };
        const auto& a = strip(frame);
        const auto& b = strip(control);
        Check(a.World == b.World && a.GeometryForDraw().Vertices.size() == b.GeometryForDraw().Vertices.size(), "Fixed pose lost mesh topology");
        for (size_t i = 0; i < a.GeometryForDraw().Vertices.size(); ++i)
            worst = std::max(worst, double(glm::distance(a.GeometryForDraw().Vertices[i].Position,b.GeometryForDraw().Vertices[i].Position)));
        Check(worst < .0001, "Completed fixed pose differs from independently sampled presentation time");
        Check(std::any_of(frame.ShadowCasters.begin(),frame.ShadowCasters.end(),[&](const auto& caster){
            return caster.Identity == a.Identity && caster.Posed == a.Posed;
        }), "Shadow caster did not receive the displayed deformation");
    }
    live->OnRuntimeStop();
    std::cout << "PASS fixed presentation and shared shadow geometry; worst vertex delta " << worst << " m\n";
    return 0;
}
