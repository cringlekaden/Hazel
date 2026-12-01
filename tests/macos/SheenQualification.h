#pragma once

#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>

namespace SheenQualification
{
using namespace Hazel;

inline void Run(const std::filesystem::path& output,
                const std::function<Ref<const FramebufferReadback>(const Ref<Framebuffer>&)>& capture)
{
    const auto reference = std::filesystem::absolute("examples/RenderingReference/Assets");
    const auto root = output / "SheenAssets";
    std::filesystem::create_directories(root);
    for (const auto& [name, rg] : {std::pair{"Color.tga", 209u}, std::pair{"Roughness.tga", 38u}})
    {
        const unsigned char tga[]{0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,40,71,154,
            static_cast<unsigned char>(rg),190};
        std::ofstream file(root / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(tga), sizeof(tga));
        file.close();
        if (!file) throw std::runtime_error("Cannot write sheen test map");
    }

    SceneSubmission frame;
    frame.Assets = CreateRef<ProjectAssets>(root);
    frame.Presentation.SceneReferred = true;
    frame.Camera.Orthographic = true;
    frame.Camera.Projection = glm::ortho(-.7f, .7f, -.7f, .7f, .1f, 10.f);
    frame.CaptureRadiance = true;
    const auto library = CreateRef<ProjectAssets>(reference);
    const auto mesh = library->Mesh("Native/Direct_v1/UnitCube.hmesh");
    const auto furnace = library->Environment("Reference/IBL_v1/Constant.henv").Accepted;
    if (!mesh.Accepted || !furnace) throw std::runtime_error("Missing sheen qualification geometry or environment");

    auto material = CreateRef<MaterialDefinition>();
    material->SpecularFactor = 0;
    material->Metallic = 0;
    material->BaseColor = {0,0,0,1};
    material->SheenColor = {.74f,.58f,.43f};
    material->SheenRoughness = .87f;
    material->Textures[unsigned(MaterialTexture::SheenColor)].Image = "Color.tga";
    auto& roughnessMap = material->Textures[unsigned(MaterialTexture::SheenRoughness)];
    roughnessMap.Image = "Roughness.tga";
    roughnessMap.Coordinates.Offset = {.25f, .12f};
    roughnessMap.S = TextureWrap::MirroredRepeat;

    SubmittedMesh draw;
    draw.Geometry = mesh.Accepted;
    draw.Picking = 51;
    draw.Materials = {material};
    draw.SetWorld(glm::scale(glm::mat4(1), {.95f,.95f,.05f}));
    frame.Meshes = {draw};
    const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    FramebufferSpecification extent;
    extent.Width = extent.Height = 33;
    extent.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    const auto target = Framebuffer::Create(extent);
    SceneRenderView view;
    double maxError = 0;
    const auto direction = [](double cosine, double phi=0.) {
        const double sine = std::sqrt(1-cosine*cosine);
        return glm::dvec3(sine*std::cos(phi),sine*std::sin(phi),cosine);
    };
    const auto camera = [&](double cosine) {
        const glm::vec3 at{0,0,.025f};
        frame.Camera.ToCamera = glm::vec3(direction(cosine));
        frame.Camera.Position = at + 3.f*frame.Camera.ToCamera;
        frame.Camera.View = glm::lookAt(frame.Camera.Position, at, glm::vec3(0,1,0));
        frame.Camera.ViewProjection = frame.Camera.Projection * frame.Camera.View;
    };
    const auto check = [&](glm::dvec3 expected, const char* label, double tolerance) {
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
            throw std::runtime_error("Sheen readback did not complete");
        const size_t center = size_t(image->Height / 2) * image->Width + image->Width / 2;
        if (image->Entity[center] != draw.Picking || std::abs(image->Depth[center] - (3 - .1)/9.9) > 1e-6)
            throw std::runtime_error("Sheen changed surface identity or depth");
        const auto deviation = glm::abs(glm::dvec3(image->Color[center]) - expected);
        const auto error = std::max({deviation.r, deviation.g, deviation.b});
        if (!std::isfinite(error) || error > tolerance)
            throw std::runtime_error(std::string(label) + " FP64 error " + std::to_string(error));
        maxError = std::max(error, maxError);
    };
    const auto decode = [](double encoded) { return std::pow((encoded+.055)/1.055, 2.4); };
    const auto color = glm::dvec3(material->SheenColor)*glm::dvec3(decode(209./255),decode(154./255),decode(71./255));
    const double alpha = std::pow(material->SheenRoughness*(190./255),2);
    const double pi = glm::pi<double>();
    const auto lambda = [alpha](double cosine) {
        const double t = std::pow(1-alpha,2);
        const auto fit = [t](double x) {
            return (21.5473+3.7772*t)/(1+(3.82987-.50552*t)*std::pow(x,.19823-.03022*t))
                + (-1.97760+.70367*t)*x-4.32054-.53913*t;
        };
        return std::exp(cosine<.5 ? fit(cosine) : 2*fit(.5)-fit(1-cosine));
    };
    // Direct incident-space quadrature is independent of the half-vector
    // sampling and interpolation used by the shipping albedo table.
    const auto response = [&](glm::dvec3 V, glm::dvec3 L) {
        const double nh = glm::normalize(V+L).z;
        const double D = (2+1/alpha)*std::pow(std::max(0.,1-nh*nh),.5/alpha)/(2*pi);
        return D/(4*V.z*(1+lambda(V.z)+lambda(L.z)));
    };
    const auto integral = [&](double nv) {
        constexpr int elevations = 128, azimuths = 256;
        const auto V = direction(nv);
        double result = 0;
        for (int i=0; i<elevations; ++i)
            for (int j=0; j<azimuths; ++j)
                result += response(V,direction((i+.5)/elevations,2*pi*(j+.5)/azimuths));
        return result * (2*pi/(elevations*azimuths));
    };

    for (const auto& [nv, nl] : {std::pair{.18,.32}, std::pair{.32,.18}, std::pair{.63,.72}})
    {
        camera(nv);
        frame.Light = SubmittedDirectional{glm::vec3(direction(nl)),glm::vec3(1)};
        check(color*response(direction(nv),direction(nl)), "Textured Charlie under direct light", .0002);
    }
    frame.Light.reset();
    frame.Environment = furnace;
    frame.Presentation.Environment.Lighting = true;
    frame.Presentation.Environment.Gain = 1;
    for (double nv : {.18,.45,.83})
    {
        camera(nv);
        const double albedo = integral(nv);
        check(.25*albedo*color, "Charlie global furnace", .001);
    }

    const double nv = .32;
    camera(nv);
    frame.Environment.reset();
    frame.CaptureRadiance = false;
    frame.LinearLightingInspection = true;
    frame.Debug = SurfaceView::SpecularIBL;
    frame.ReflectionProbes = {{1,{0,0,0},{2,2,2},{0,0,0},{3,3,3},.5f,furnace}};
    check(.25*integral(nv)*color, "Charlie local furnace", .001);
    frame.ReflectionProbes.clear();
    frame.CaptureRadiance = true;
    frame.LinearLightingInspection = false;
    frame.Debug = SurfaceView::Shaded;
    frame.Environment = furnace;
    material->BaseColor = glm::vec4(1);
    material->SpecularFactor = 1;
    material->SheenColor = glm::vec3(1);
    material->Textures[unsigned(MaterialTexture::SheenColor)] = {};
    for (float roughness : {.045f,.55f,1.f})
    {
        material->SheenRoughness = roughness;
        check(glm::dvec3(.25), "White furnace layered energy", .001);
    }
    std::cout << "PASS textured Charlie direct reciprocity, independent hemispherical quadrature, global/local IBL, "
              << "layered white furnace, picking and depth; max error=" << maxError << '\n';
}
}
