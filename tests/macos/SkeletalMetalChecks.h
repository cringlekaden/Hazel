#pragma once

#include "Hazel/Renderer/Drawing/Renderer3D.h"
#include "Platform/macOS/Metal/MetalFramebuffer.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include <glm/gtc/matrix_transform.hpp>

static int SkeletalMetalChecks(const std::filesystem::path &output, const std::filesystem::path &descriptor)
{
    using namespace Hazel;
    Log::Init();
    auto spec = Specification(output);
    spec.RendererMode = RendererInitialization::Drawing;
    Application app(spec);
    const auto project = Project::LoadCandidate(descriptor);
    Check(bool(project), "Cannot load the analytic project");
    const auto scene = project->LoadScene(project->GetConfig().StartScene);
    const auto entity = scene->GetEntityByUUID(105);
    Check(bool(entity), "Analytic strip missing from scene");
    const glm::ivec2 extent(256);
    FramebufferSpecification fs;
    fs.Width = fs.Height = extent.x;
    fs.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
                      FramebufferTextureFormat::DEPTH32F};
    const auto target = Framebuffer::Create(fs);
    const auto capture = [&] {
        target->Unbind();
        const auto pixels = target->Submit();
        Check(bool(pixels), "Metal did not admit the analytic framebuffer");
        const auto deadline = Clock::now() + std::chrono::seconds(10);
        while (!pixels->Completed && Clock::now() < deadline)
        {
            target->Poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Check(pixels->Completed && pixels->Error.empty(), "Analytic framebuffer readback failed");
        return pixels;
    };
    SceneCameraView camera;
    camera.Position = {-1, 1, 5};
    camera.ToCamera = {0, 0, 1};
    camera.Orthographic = true;
    camera.View = glm::lookAt(camera.Position, camera.Position - camera.ToCamera, {0, 1, 0});
    camera.Projection = glm::ortho(-3.f, 3.f, -3.f, 3.f, .1f, 20.f);
    camera.ViewProjection = camera.Projection * camera.View;
    auto &clock = scene->AnimationTransport(entity);
    scene->Presentation().Shadows.Enabled = true;
    const auto world = scene->GetWorldTransform(entity);
    const auto id = static_cast<int>(static_cast<uint32_t>(entity));
    const auto expected = [](glm::vec3 p, double time) {
        const double u = time / 2;
        const double height = 4 * u * (1 - u) * (1 - u);
        glm::dvec2 point(p);
        glm::dvec2 b = point - glm::dvec2(1, 0);
        if (time >= 1)
            b = {-b.y, b.x};
        b += glm::dvec2(1 + time, height);
        const auto a = point + glm::dvec2(0, height);
        return glm::vec3(p.y > 0 ? b : p.x > 0 ? (a + b) / 2. : a, 0);
    };
    SceneRenderView shadowView;
    const auto receiverGeometry = CreateRef<GeometryData>();
    receiverGeometry->Mesh = 1;
    for (auto p : {glm::vec3(-4,-2,-1), glm::vec3(2,-2,-1), glm::vec3(2,4,-1), glm::vec3(-4,4,-1)})
    {
        MeshVertex vertex;
        vertex.Position = p;
        receiverGeometry->Vertices.push_back(vertex);
    }
    receiverGeometry->Indices = {0,1,2,0,2,3};
    receiverGeometry->Primitives.push_back({1, 0, 6, 0, {}});
    receiverGeometry->UpdateBounds();
    Ref<const SkinPose> previous;
    double previousTime = 0;
    for (double time : {0., std::nextafter(1., 0.), 1., 1.5})
    {
        clock.Time = time;
        auto frame = SceneRenderer::Collect(*scene, camera, extent);
        const auto mesh = std::find_if(frame.Meshes.begin(), frame.Meshes.end(), [&](const auto &draw) {
            return draw.Picking == id;
        });
        Check(mesh != frame.Meshes.end() && mesh->Posed && mesh->World == world,
            "Analytic deformation lost the stationary actor or visibility");
        const auto caster = std::find_if(frame.ShadowCasters.begin(), frame.ShadowCasters.end(), [&](const auto &draw) {
            return draw.Picking == id && draw.Posed == mesh->Posed;
        });
        Check(caster != frame.ShadowCasters.end(), "Analytic shadow submission omitted deformed caster");
        const auto &source = mesh->Geometry->Geometry;
        auto draw = *mesh;
        // The analytic strip folds through a winding reversal at the STEP.
        // Use the two-sided raster contract to measure its moved interior.
        auto material = CreateRef<MaterialDefinition>(*draw.Materials.front());
        material->DoubleSided = true;
        draw.Materials.front() = material;
        draw.PreviousPose = previous;
        draw.PreviousValid = bool(previous);
        draw.PreviousWorld = world;
        // This numerical oracle deliberately substitutes materials and a
        // synthetic receiver. Do not claim either as a published instance.
        frame.Revision.reset();
        draw.Instance = {};
        draw.InstanceContent = 0;
        draw.Topology = {};
        draw.Bindings.clear();
        frame.Meshes = {draw};
        frame.PreviousViewProjection = camera.ViewProjection;
        target->Bind();
        target->Clear({0, 0, 0, 0});
        const auto before = Backend().GraphStats();
        Renderer3D::Render(frame, false, false, true);
        const auto motion = capture();
        const auto after = Backend().GraphStats();
        if (previous) Check(after.PreviousBytes-before.PreviousBytes == source.Vertices.size()*72 &&
            after.GeometryHits >= before.GeometryHits+2, "Motion failed to reuse retained pose and topology");
        std::cout << "Pose uploaded=" << after.GeometryBytes-before.GeometryBytes
                  << " retained=" << after.PreviousBytes-before.PreviousBytes
                  << " record_bytes=" << after.RecordBytes-before.RecordBytes << '\n';
        size_t checked = 0, testedPixel = 0;
        for (const auto &primitive : source.Primitives)
            for (size_t i = primitive.FirstIndex; i < primitive.FirstIndex + primitive.IndexCount && !checked; i += 3)
            {
                glm::vec4 current[3], prior[3];
                for (int k = 0; k < 3; ++k)
                {
                    const auto vertex = source.Vertices[source.Indices[i + k]].Position;
                    current[k] = camera.ViewProjection * world * glm::vec4(expected(vertex, time), 1);
                    prior[k] = camera.ViewProjection * world * glm::vec4(expected(vertex, previousTime), 1);
                }
                const glm::vec2 center = (glm::vec2(current[0]) + glm::vec2(current[1]) + glm::vec2(current[2])) / 3.f;
                const auto pixel = glm::ivec2((center * .5f + .5f) * glm::vec2(extent));
                if (pixel.x < 0 || pixel.y < 0 || pixel.x >= extent.x || pixel.y >= extent.y)
                    continue;
                const glm::vec2 p = (glm::vec2(pixel) + .5f) / glm::vec2(extent) * 2.f - 1.f;
                const glm::mat2 basis(glm::vec2(current[1] - current[0]), glm::vec2(current[2] - current[0]));
                if (std::abs(glm::determinant(basis)) < 1e-5f)
                    continue;
                const auto uv = glm::inverse(basis) * (p - glm::vec2(current[0]));
                const auto offset = size_t(pixel.y * extent.x + pixel.x);
                Check(motion->Entity[offset] == id, "Analytic Metal signed ID disagrees with FP64 pose");
                Check(std::abs(motion->Depth[offset] - (current[0].z * .5f + .5f)) < 1e-4f,
                    "Analytic Metal depth disagrees with stationary actor projection");
                if (previous)
                {
                    const auto correspondence = prior[0] + uv.x * (prior[1] - prior[0]) + uv.y * (prior[2] - prior[0]);
                    Check(motion->Color[offset].a > .9f &&
                        glm::length(glm::vec3(motion->Color[offset]) - (glm::vec3(correspondence) * .5f + .5f)) < .002f,
                        "Analytic Metal previous-pose motion correspondence disagrees with reference");
                }
                testedPixel = offset;
                ++checked;
            }
        Check(checked, "No interior analytic pixels were tested");
        auto metal = std::static_pointer_cast<MetalFramebuffer>(target);
        material->Alpha = MaterialAlpha::Mask;
        auto opaque = [&](float alpha, unsigned samples = 4) {
            material->BaseColor.a = alpha;
            target->Bind();
            target->Clear({0,0,0,0});
            metal->BeginOpaqueMultisampling(samples);
            Renderer3D::Render(frame, false);
            metal->EndOpaqueMultisampling();
            return capture();
        };
        const auto visible = opaque(1);
        Check(visible->Entity == motion->Entity && visible->Depth == motion->Depth,
              "Deformed center guides disagree with motion coverage");
        const auto two = opaque(1,2);
        Check(two->Entity == motion->Entity && two->Depth == motion->Depth,
              "2x center guides disagree with motion coverage");
        const auto hole = opaque(0);
        Check(hole->Entity[testedPixel] == -1 && hole->Depth[testedPixel] == 1 &&
              hole->Color[testedPixel] == glm::vec4(0), "Masked deformed surface survived discard");
        material->Alpha = MaterialAlpha::Opaque;
        material->BaseColor.a = 1;
        SubmittedMesh receiver;
        auto plane = CreateRef<MeshAsset>();
        plane->Geometry = *receiverGeometry;
        receiver.Geometry = plane;
        receiver.Materials = {material};
        receiver.Picking = id + 1000;
        frame.Meshes = {receiver};
        frame.ShadowCasters = {draw};
        frame.Light = SubmittedDirectional{{0,0,1}, glm::vec3(3)};
        frame.Presentation.Shadows.Resolution = 512;
        frame.Presentation.TemporalAA = false;
        frame.Presentation.AmbientOcclusion.Enabled = false;
        frame.Debug = SurfaceView::Direct;
        frame.LinearLightingInspection = true;
        const auto receiverColor = [&](bool shadow) {
            frame.Presentation.Shadows.Enabled = shadow;
            target->Bind();
            target->Clear({0,0,0,0});
            SceneRenderer::Render(frame, shadowView, target, [] {}, [] {});
            const auto result = capture();
            Check(result->Entity[testedPixel] == receiver.Picking,
                "Caster coverage probe did not hit the receiver");
            return result->Color[testedPixel].r;
        };
        const float unoccluded = receiverColor(false), occluded = receiverColor(true);
        Check(unoccluded > .05f && occluded < unoccluded * .7f,
            "Metal shadow atlas omitted the analytic deformed caster");
        previous = draw.Posed;
        previousTime = time;
        std::cout << "PASS Metal skeletal t=" << time << " interior samples=" << checked
                  << " receiver red=" << occluded << "/" << unoccluded << '\n';
    }
    return 0;
}
