#pragma once

#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>

namespace DiffuseTransmissionQualification
{
using namespace Hazel;

inline void Run(const std::filesystem::path& output,
    const std::function<Ref<const FramebufferReadback>(const Ref<Framebuffer>&)>& capture)
{
    const auto reference = std::filesystem::absolute("examples/RenderingReference/Assets");
    const auto root = output / "DiffuseTransmissionAssets";
    const std::filesystem::path native = "Native/Direct_v1";
    std::filesystem::create_directories(root / native.parent_path());
    std::filesystem::copy(reference / native, root / native,
        std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
    const auto writeMap = [&](const char* name, unsigned char b, unsigned char g, unsigned char r, unsigned char a) {
        const unsigned char tga[]{0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,40,b,g,r,a};
        std::ofstream image(root / name, std::ios::binary);
        image.write(reinterpret_cast<const char*>(tga), sizeof(tga));
        image.close();
        if (!image)
            throw std::runtime_error("Cannot write diffuse transmission test map");
    };
    writeMap("Factor.tga", 4, 19, 243, 111);
    writeMap("Color.tga", 71, 154, 209, 31);

    SceneSubmission frame;
    frame.Assets = CreateRef<ProjectAssets>(root);
    frame.Presentation.SceneReferred = true;
    frame.Camera.Orthographic = true;
    frame.Camera.Position = {0, 0, 3};
    frame.Camera.View = glm::lookAt(frame.Camera.Position, glm::vec3(0), glm::vec3(0,1,0));
    frame.Camera.Projection = glm::ortho(-1.f, 1.f, -1.f, 1.f, .1f, 10.f);
    frame.Camera.ViewProjection = frame.Camera.Projection * frame.Camera.View;
    const auto mesh = frame.Assets->Mesh(native / "UnitCube.hmesh");
    if (!mesh.Accepted)
        throw std::runtime_error(mesh.Error);

    auto material = CreateRef<MaterialDefinition>();
    material->SpecularFactor = 0;
    material->Metallic = 0;
    material->BaseColor = {.21f, .6f, .85f, 1};
    material->DiffuseTransmissionColor = {.74f, .58f, .43f};
    material->DiffuseTransmissionFactor = .82f;
    auto& weight = material->Textures[unsigned(MaterialTexture::DiffuseTransmissionWeight)];
    weight.Image = "Factor.tga";
    weight.Coordinates.Offset = {.16f, .26f};
    auto& color = material->Textures[unsigned(MaterialTexture::DiffuseTransmissionColor)];
    color.Image = "Color.tga";
    color.Coordinates.Scale = {-1.3f, 2.5f};
    color.S = TextureWrap::MirroredRepeat;

    SubmittedMesh draw;
    draw.Geometry = mesh.Accepted;
    draw.Picking = 51;
    draw.Materials = {material};
    frame.Meshes = {draw};
    const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    FramebufferSpecification extent;
    extent.Width = extent.Height = 33;
    extent.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    auto target = Framebuffer::Create(extent);
    SceneRenderView view;
    double maxError = 0;
    const auto sample = [&] {
        target->Bind();
        if (metal) target->Clear(glm::vec4(0));
        else
        {
            RenderCommand::SetClearColor(glm::vec4(0));
            RenderCommand::Clear();
        }
        target->ClearAttachment(1, -1);
        SceneRenderer::Render(frame, view, target, []{}, []{});
        const auto image = capture(target);
        if (!image || !image->Completed || !image->Error.empty())
            throw std::runtime_error("Diffuse transmission readback did not complete");
        const size_t center = size_t(image->Height / 2) * image->Width + image->Width / 2;
        if (image->Entity[center] != draw.Picking || std::abs(image->Depth[center] - (2.5 - .1) / 9.9) > 1e-6)
            throw std::runtime_error("Diffuse transmission changed surface identity or depth");
        return glm::dvec3(image->Color[center]);
    };
    const auto check = [&](glm::dvec3 expected, const char* label, double tolerance = .001) {
        const auto deviation = glm::abs(sample() - expected);
        const auto error = std::max({deviation.r, deviation.g, deviation.b});
        if (!std::isfinite(error) || error > tolerance)
            throw std::runtime_error(std::string(label) + " exceeded its analytic error bound: " + std::to_string(error));
        maxError = std::max(maxError, error);
    };

    const auto linear = [](double encoded) {
        return encoded <= .04045 ? encoded / 12.92 : std::pow((encoded + .055) / 1.055, 2.4);
    };
    const double fraction = material->DiffuseTransmissionFactor * (111. / 255);
    const glm::dvec3 backColor = glm::dvec3(material->DiffuseTransmissionColor) *
        glm::dvec3(linear(209. / 255), linear(154. / 255), linear(71. / 255));
    const glm::dvec3 frontColor(material->BaseColor);
    const double pi = glm::pi<double>();
    frame.CaptureRadiance = true;
    for (float cosine : {.12f, .6f, 1.f})
    {
        const float tangent = std::sqrt(1 - cosine * cosine);
        frame.Light = SubmittedDirectional{{tangent,0,cosine}, glm::vec3(1)};
        check(frontColor * ((1 - fraction) * cosine / pi), "Textured front Lambert");
        frame.Light->ToLight.z = -cosine;
        check(backColor * (fraction * cosine / pi), "Textured back Lambert");
    }

    const auto global = CreateRef<ProjectAssets>(reference)->Environment("Reference/IBL_v1/Constant.henv").Accepted;
    if (!global)
        throw std::runtime_error("Missing diffuse transmission furnace");
    frame.Light.reset();
    frame.Environment = global;
    frame.Presentation.Environment.Lighting = true;
    frame.Presentation.Environment.Gain = 1;
    check((frontColor * (1 - fraction) + backColor * fraction) * .25, "Textured global furnace");
    frame.Environment.reset();
    frame.ReflectionProbes = {{1,{0,0,0},{2,2,2},{0,0,0},{3,3,3},.5f,global}};
    frame.CaptureRadiance = false;
    frame.LinearLightingInspection = true;
    frame.Debug = SurfaceView::DiffuseIBL;
    check(backColor * (fraction * .25), "Local probe back hemisphere");

    frame.ReflectionProbes.clear();
    frame.Environment = global;
    frame.CaptureRadiance = true;
    frame.LinearLightingInspection = false;
    frame.Debug = SurfaceView::Shaded;
    material->BaseColor = glm::vec4(1);
    material->DiffuseTransmissionColor = glm::vec3(1);
    material->SpecularFactor = 1;
    weight = {};
    color = {};
    for (float amount : {0.f, .25f, .72f, 1.f})
    {
        material->DiffuseTransmissionFactor = amount;
        check(glm::dvec3(.25), "White furnace preserves the full base response", .001);
    }

    // A genuinely over-capacity GL material must still render a valid result.
    // All ordinary and existing advanced maps remain attached to this draw.
    writeMap("White.tga", 255, 255, 255, 255);
    writeMap("Normal.tga", 255, 128, 128, 255);
    for (unsigned slot = 0; slot < PreDiffuseTransmissionTextureCount; ++slot)
        material->Textures[slot].Image =
            slot == unsigned(MaterialTexture::Normal) || slot == unsigned(MaterialTexture::ClearcoatNormal) ?
            "Normal.tga" : "White.tga";
    material->DiffuseTransmissionFactor = 1;
    material->SpecularFactor = 0;
    material->ClearcoatFactor = .3f;
    material->AnisotropyStrength = .65f;
    weight.Image = "Factor.tga";
    color.Image = "Color.tga";
    frame.Environment.reset();
    frame.Light = SubmittedDirectional{{0,0,-1}, glm::vec3(1)};
    frame.CaptureRadiance = false;
    frame.LinearLightingInspection = true;
    frame.Debug = SurfaceView::Direct;
    const auto mixed = sample().r;
    const bool fullBudget = metal || RenderCommand::GetCapabilities().MaxTextureSlots >= 18;
    if (!std::isfinite(mixed) || mixed < (fullBudget ? .04 : .25) || mixed > (fullBudget ? .12 : .32))
        throw std::runtime_error("Full material inventory failed native binding or explicit GL fallback");
    std::cout << "PASS diffuse transmission FP64 front/back, independent linear alpha and sRGB color, "
              << "global/local IBL, white furnace and mixed resource capacity; max error=" << maxError << '\n';
}
}
