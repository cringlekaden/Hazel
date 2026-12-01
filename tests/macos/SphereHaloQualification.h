#pragma once
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Renderer/RenderCommand.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <utility>

namespace SphereHaloQualification
{
inline void Run(const std::filesystem::path& output, const std::filesystem::path& root,
    const std::function<Hazel::Ref<const Hazel::FramebufferReadback>(
        const Hazel::Ref<Hazel::Framebuffer>&)>& capture)
{
    using namespace Hazel;
    auto assets = CreateRef<ProjectAssets>(root);
    const auto sphere = assets->Mesh("Reference/Direct_v1/Sphere.hmesh");
    if (!sphere.Accepted)
        throw std::runtime_error(sphere.Error);
    const auto constant = assets->Environment("Reference/IBL_v1/Constant.henv");
    const auto photo = assets->Environment("Reference/IBLQuality_v2/Photo.henv");
    if (!constant.Accepted || !photo.Accepted)
        throw std::runtime_error(constant.Error + " " + photo.Error);

    const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    FramebufferSpecification spec;
    spec.Width = 768;
    spec.Height = 432;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    const auto target = Framebuffer::Create(spec);
    SceneSubmission frame;
    frame.Assets = assets;
    frame.Presentation.SceneReferred = true;
    frame.Presentation.Background = {0,0,0,1};
    frame.Presentation.Environment.Lighting = true;
    frame.Presentation.Environment.Background = false;
    frame.Camera.Orthographic = true;
    frame.Camera.Position = {0,0,5};
    frame.Camera.ToCamera = {0,0,1};
    frame.Camera.View = glm::lookAt(frame.Camera.Position, glm::vec3(0), glm::vec3(0,1,0));
    frame.Camera.Projection = glm::ortho(-2.4f, 2.4f, -1.35f, 1.35f, .1f, 20.f);
    frame.Camera.ViewProjection = frame.Camera.Projection * frame.Camera.View;
    frame.PreviousViewProjection = frame.Camera.ViewProjection;
    const float radius = .54f;
    const float scale = radius / sphere.Accepted->Geometry.Bounds.Max.x;
    for (int row = 0; row < 2; ++row)
        for (int col = 0; col < 2; ++col)
        {
            const auto material = CreateRef<MaterialDefinition>();
            material->BaseColor = {.02f, .012f, .005f, 1};
            material->Roughness = row ? .7f : .08f;
            material->Metallic = float(col);
            SubmittedMesh draw;
            draw.Geometry = sphere.Accepted;
            draw.Materials = {material};
            draw.Picking = 700 + row * 2 + col;
            draw.Identity = uint64_t(draw.Picking);
            draw.PreviousValid = true;
            const glm::vec3 center(col ? 1.0f : -1.0f, row ? -.65f : .65f, 0);
            draw.SetWorld(glm::translate(glm::mat4(1), center) * glm::scale(glm::mat4(1), glm::vec3(scale)));
            draw.PreviousWorld = draw.World;
            frame.Meshes.push_back(std::move(draw));
        }

    const auto save = [&](const std::string& name, const SceneSubmission& submission,
                          unsigned frames = 1) {
        SceneRenderView view;
        Ref<const FramebufferReadback> result;
        while (frames--)
        {
            target->Bind();
            if (metal)
                target->Clear(submission.Presentation.Background);
            else
            {
                RenderCommand::SetClearColor(submission.Presentation.Background);
                RenderCommand::Clear();
            }
            target->ClearAttachment(1,-1);
            SceneRenderer::Render(submission, view, target, [] {}, [] {});
            result = capture(target);
            if (!result || !result->Completed || !result->Error.empty())
                throw std::runtime_error("Incomplete halo reference capture " + name);
        }
        std::ofstream stream(output/(name+".bin"), std::ios::binary);
        for (size_t i = 0; i < result->Color.size(); ++i)
        {
            stream.write(reinterpret_cast<const char*>(&result->Color[i]), 16);
            stream.write(reinterpret_cast<const char*>(&result->Entity[i]), 4);
            stream.write(reinterpret_cast<const char*>(&result->Depth[i]), 4);
        }
        if (!stream)
            throw std::runtime_error("Could not write halo reference capture " + name);
    };
    const auto captureEnvironment = [&](const std::string& name, const Ref<const PreparedEnvironment>& environment,
                                        float gain) {
        frame.Environment = environment;
        frame.Presentation.Environment.Gain = gain;
        frame.Presentation.Environment.Background = false;
        frame.Debug = SurfaceView::Shaded;
        frame.CaptureRadiance = true;
        save(name + "-hdr", frame);
        frame.Presentation.Environment.Background = true;
        save(name + "-sky-hdr", frame);
        frame.Presentation.Environment.Background = false;
        frame.CaptureRadiance = false;
        save(name + "-display", frame);
        const std::array<std::pair<const char*, SurfaceView>, 4> diagnostics{{
            {"diffuse", SurfaceView::DiffuseIBL}, {"specular", SurfaceView::SpecularIBL},
            {"prefiltered", SurfaceView::PrefilteredIBL}, {"dfg", SurfaceView::BRDFLUT}}};
        for (const auto& [label, diagnostic] : diagnostics)
        {
            frame.Debug = diagnostic;
            frame.LinearLightingInspection = true;
            save(name + "-" + label, frame);
        }
        frame.Debug = SurfaceView::Shaded;
        frame.LinearLightingInspection = false;
    };
    captureEnvironment("constant-bright", constant.Accepted, 1);
    captureEnvironment("constant-dark", constant.Accepted, .03f);
    captureEnvironment("photo-bright", photo.Accepted, 1);
    captureEnvironment("photo-dark", photo.Accepted, .03f);
    frame.Environment = constant.Accepted;
    frame.Presentation.Environment.Gain = .1f;
    frame.Presentation.Background = {.025f,.027f,.035f,1};
    save("matched-backdrop-display", frame);
    frame.Presentation.Background = {0,0,0,1};

    frame.Environment.reset();
    frame.CaptureRadiance = true;
    save("no-environment-hdr", frame);
    frame.CaptureRadiance = false;
    frame.Light = SubmittedDirectional{glm::normalize(glm::vec3(-.3f,.5f,1)), glm::vec3(3)};
    frame.Debug = SurfaceView::Direct;
    frame.LinearLightingInspection = true;
    save("direct", frame);
    frame.Light.reset();
    const std::array<std::pair<const char*, SurfaceView>, 4> geometryDiagnostics{{
        {"normal", SurfaceView::Normal}, {"geometric", SurfaceView::GeometricNormal},
        {"normal-horizon", SurfaceView::NormalHorizon}, {"materials", SurfaceView::MetalRoughAO}}};
    for (const auto& [label, diagnostic] : geometryDiagnostics)
    {
        frame.Debug = diagnostic;
        frame.LinearLightingInspection = diagnostic >= SurfaceView::Direct;
        save(label, frame);
    }
    frame.Debug = SurfaceView::SpecularIBL;
    frame.LinearLightingInspection = true;
    frame.ReflectionProbes = {{720, glm::vec3(0), glm::vec3(3), glm::vec3(0), glm::vec3(3),
                               1, constant.Accepted}};
    save("local-probe-specular", frame);
    frame.ReflectionProbes.clear();
    frame.Environment = constant.Accepted;
    frame.Presentation.Environment.Gain = 1;
    frame.Debug = SurfaceView::Shaded;
    frame.LinearLightingInspection = false;
    frame.Presentation.ScreenReflections.Enabled = true;
    save("ssr-display", frame);
    frame.Presentation.ScreenReflections.Enabled = false;
    frame.Presentation.Exposure.CompensationStops = -2;
    save("exposure-minus-two", frame);
    frame.Presentation.Exposure.CompensationStops = 0;
    frame.Presentation.Bloom.Enabled = true;
    save("bloom", frame);
    frame.Presentation.Bloom.Enabled = false;
    if (metal)
    {
        frame.Presentation.TemporalAA = true;
        save("taa-stationary", frame, 12);
        frame.Presentation.TemporalAA = false;
        frame.Presentation.AmbientOcclusion.Enabled = true;
        save("screen-ao", frame);
        frame.Presentation.AmbientOcclusion.Enabled = false;
    }

    const auto imageRoot = output / "ao-material";
    std::filesystem::create_directories(imageRoot);
    std::array<uint8_t,22> image{};
    image[2] = 2;
    image[12] = image[14] = 1;
    image[16] = 32;
    image[17] = 0x28;
    image[18] = image[19] = image[20] = 128;
    image[21] = 255;
    std::ofstream texture(imageRoot / "Half.tga", std::ios::binary);
    texture.write(reinterpret_cast<const char*>(image.data()), image.size());
    texture.close();
    if (!texture)
        throw std::runtime_error("Could not write the specular occlusion control");
    frame.Assets = CreateRef<ProjectAssets>(imageRoot);
    for (auto& draw : frame.Meshes)
    {
        auto material = CreateRef<MaterialDefinition>(*draw.Materials.front());
        material->Textures[unsigned(MaterialTexture::Occlusion)].Image = "Half.tga";
        material->OcclusionStrength = 1;
        draw.Materials.front() = material;
    }
    frame.Debug = SurfaceView::SpecularIBL;
    frame.LinearLightingInspection = true;
    save("material-occlusion-specular", frame);
}
} // namespace SphereHaloQualification
