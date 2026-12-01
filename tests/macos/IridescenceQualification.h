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

namespace IridescenceQualification
{
using namespace Hazel;

inline void Run(const std::filesystem::path& output,
                const std::function<Ref<const FramebufferReadback>(const Ref<Framebuffer>&)>& capture)
{
    const auto reference = std::filesystem::absolute("examples/RenderingReference/Assets");
    const auto root = output / "IridescenceAssets";
    std::filesystem::create_directories(root);
    for (const auto& [name, rg] : {std::pair{"Weight.tga", 147u}, std::pair{"Thickness.tga", 38u}})
    {
        const unsigned char tga[]{0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,40,71,173,
            static_cast<unsigned char>(rg),190};
        std::ofstream file(root / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(tga), sizeof(tga));
        file.close();
        if (!file) throw std::runtime_error("Cannot write thin-film test map");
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
    material->Roughness = .045f;
    material->IndexOfRefraction = 1.52f;
    material->Metallic = 0;
    material->BaseColor = {0,0,0,1};
    material->IridescenceFactor = .86f;
    material->IridescenceIOR = 1.32f;
    material->IridescenceThicknessMinimum = 381.f;
    material->IridescenceThicknessMaximum = 93.f;
    auto& weight = material->Textures[unsigned(MaterialTexture::IridescenceWeight)];
    weight.Image = "Weight.tga";
    auto& thickness = material->Textures[unsigned(MaterialTexture::IridescenceThickness)];
    thickness.Image = "Thickness.tga";
    thickness.Coordinates = {0, {.27f,.11f}, {-1.2f, 2.f}, .19f};
    thickness.S = TextureWrap::MirroredRepeat;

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
            throw std::runtime_error("Thin-film readback did not complete");
        const size_t center = size_t(image->Height / 2) * image->Width + image->Width / 2;
        if (image->Entity[center] != draw.Picking || std::abs(image->Depth[center] - (3 - .1)/9.9) > 1e-6)
            throw std::runtime_error("Thin film changed surface identity or depth");
        return glm::dvec3(image->Color[center]);
    };
    const auto check = [&](glm::dvec3 expected, const char* label, double tolerance) {
        const auto deviation = glm::abs(sample() - expected);
        const auto error = std::max({deviation.r, deviation.g, deviation.b});
        if (!std::isfinite(error) || error > tolerance)
            throw std::runtime_error(std::string(label) + " FP64 error " + std::to_string(error));
        maxError = std::max(error, maxError);
    };
    const double factor = material->IridescenceFactor * (147./255);
    const double path = 381. + (93. - 381.) * (173./255);
    const double filmIOR = material->IridescenceIOR;
    const double substrateIOR = material->IndexOfRefraction;
    const double substrateF0 = std::pow((substrateIOR-1)/(substrateIOR+1),2);
    const double pi = glm::pi<double>();
    const auto schlick = [](double r, double thetaCosine) {
        return r + (1-r)*std::pow(1-thetaCosine,5);
    };
    const auto oracle = [&](double cosine, double thicknessNm, double substrate) {
        const double cosFilm = std::sqrt(1-(1-cosine*cosine)/(filmIOR*filmIOR));
        const double r0 = schlick(std::pow((filmIOR-1)/(filmIOR+1),2),cosine);
        const double r1 = schlick(std::pow((filmIOR-substrate)/(filmIOR+substrate),2),cosFilm);
        const double propagation = 4*pi*filmIOR*thicknessNm*1e-9*cosFilm;
        const double sign = substrate < filmIOR ? 1 : -1;
        const auto gaussian = [](double frequency, double center, double variance, double amplitude) {
            return amplitude*std::exp(-std::pow(frequency-center,2)/(4*variance))/std::sqrt(2.);
        };
        // Independently integrate the closed-form Airy intensity over inverse
        // wavelength, including every order. No Fourier coefficients are used.
        constexpr double step = 500;
        const double neutral = 1-(1-r0)*(1-r1)/(1-r0*r1);
        glm::dvec3 xyz(0);
        for (double frequency=9e5+.5*step; frequency<3e6; frequency+=step)
        {
            const double wave = 2*sign*std::sqrt(r0*r1)*std::cos(frequency*propagation);
            const double intensity = (r0+r1-wave)/(1+r0*r1-wave);
            const glm::dvec3 sensitivity{
                gaussian(frequency,1.6810e6,4.3278e9,5.4856e-13) +
                    gaussian(frequency,2.2399e6,4.5282e9,9.7470e-14),
                gaussian(frequency,1.7953e6,9.3046e9,4.4201e-13),
                gaussian(frequency,2.2084e6,6.6121e9,5.2481e-13)};
            xyz += (intensity-neutral)*sensitivity*step / 1.0685e-7;
        }
        const glm::dmat3 rgb{3.2404542,-.9692660,.0556434,-1.5371385,1.8760108,-.2040259,
                            -.4985314,.0415560,1.0572252};
        return glm::clamp(glm::dvec3(neutral)+rgb*xyz,0.,1.);
    };

    const auto direct = [&](double nv, double nl, double substrate, double intensity) {
        camera(nv);
        const auto V = direction(nv), L = direction(nl,pi);
        const auto H = glm::normalize(V+L);
        const double a2 = std::pow(material->Roughness,4);
        const double q = 1-H.z*H.z+a2*H.z*H.z;
        const double masking = .5/(nl*std::sqrt(nv*nv*(1-a2)+a2)+nv*std::sqrt(nl*nl*(1-a2)+a2));
        const double lobe = a2/(pi*q*q)*masking*nl;
        const double incident = intensity/lobe;
        frame.Light = SubmittedDirectional{glm::vec3(L),glm::vec3(incident)};
        const double cosine = glm::dot(H,V);
        const double f0 = std::pow((substrate-1)/(substrate+1),2);
        return (1-factor)*glm::dvec3(schlick(f0,cosine))*intensity +
            factor*oracle(cosine,path,substrate)*intensity;
    };
    for (double cosine : {.38,.58,.77,1.})
        check(direct(cosine,cosine,substrateIOR,1), "Textured dielectric thin film under direct lighting", .0015);

    // Use close reciprocal directions for the narrow default GGX lobe.
    check(direct(.580,.581,substrateIOR,1), "Thin-film reciprocal incident direction", .0015);
    check(direct(.581,.580,substrateIOR,1), "Thin-film reciprocal view direction", .0015);

    material->Metallic = 1;
    material->BaseColor = {.46f,.46f,.46f,1};
    const double rootF0 = std::sqrt(double(material->BaseColor.r));
    check(direct(.76,.76,(1+rootF0)/(1-rootF0),1), "Iridescent metallic substrate", .004);
    material->Metallic = 0;
    material->BaseColor = {0,0,0,1};
    frame.Light.reset();
    frame.Environment = furnace;
    frame.Presentation.Environment.Lighting = true;
    frame.Presentation.Environment.Gain = 1;
    const auto furnaceExpected = [&](double cosine) {
        camera(cosine);
        return .25*((1-factor)*glm::dvec3(schlick(substrateF0,cosine)) +
            factor*oracle(cosine,path,substrateIOR));
    };
    for (double cosine : {.45,.67,1.})
        check(furnaceExpected(cosine), "Thin-film global constant illumination", .0025);

    frame.Environment.reset();
    frame.CaptureRadiance = false;
    frame.LinearLightingInspection = true;
    frame.Debug = SurfaceView::SpecularIBL;
    frame.ReflectionProbes = {{1,{0,0,0},{2,2,2},{0,0,0},{3,3,3},.5f,furnace}};
    check(furnaceExpected(.68), "Thin-film local constant illumination", .0025);
    frame.ReflectionProbes.clear();
    frame.Environment = furnace;
    material->IridescenceThicknessMinimum = material->IridescenceThicknessMaximum = 0;
    camera(1);
    check(glm::dvec3(substrateF0*.25), "Zero optical thickness collapses to the substrate", .002);

    // The full material encoding has 17 map roles. Its specular response
    // must agree with a factor-equivalent encoding on Metal. On a narrower GL
    // the diagnostic must lead to exactly the applied untextured layer values.
    auto solid = [&](const char* name, unsigned char blue, unsigned char green, unsigned char red) {
        const unsigned char tga[]{0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,40,blue,green,red,255};
        std::ofstream file(root / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(tga), sizeof(tga));
        file.close();
        if (!file) throw std::runtime_error("Cannot write mixed material control texture");
    };
    solid("White.tga",255,255,255);
    solid("Normal.tga",255,128,128);
    solid("Axis.tga",255,128,255);
    const auto fill = [&](MaterialTexture role, const char* image) {
        material->Textures[unsigned(role)].Image = image;
    };
    for (unsigned role=0; role<ForwardMaterialTextureCount; ++role)
        fill(MaterialTexture(role),"White.tga");
    fill(MaterialTexture::Normal,"Normal.tga");
    fill(MaterialTexture::ClearcoatNormal,"Normal.tga");
    fill(MaterialTexture::Anisotropy,"Axis.tga");
    fill(MaterialTexture::DiffuseTransmissionWeight,"Weight.tga");
    fill(MaterialTexture::DiffuseTransmissionColor,"Thickness.tga");
    fill(MaterialTexture::SheenRoughness,"Thickness.tga");
    fill(MaterialTexture::IridescenceWeight,"Weight.tga");
    fill(MaterialTexture::IridescenceThickness,"Thickness.tga");
    material->BaseColor={.43f,.41f,.28f,1};
    material->Roughness=.36f;
    material->Metallic=.28f;
    material->ClearcoatFactor=.24f;
    material->ClearcoatRoughness=.43f;
    material->AnisotropyStrength=.62f;
    material->DiffuseTransmissionFactor=.53f;
    material->SheenColor={.64f,.22f,.07f};
    material->SheenRoughness=.74f;
    material->IridescenceThicknessMinimum=381;
    material->IridescenceThicknessMaximum=93;
    frame.CaptureRadiance=true;
    frame.LinearLightingInspection=false;
    frame.Debug=SurfaceView::Shaded;
    camera(.42);
    frame.Light=SubmittedDirectional{glm::vec3(direction(.34)),glm::vec3(.9f)};
    const auto mixed = sample();
    const unsigned budget = RenderCommand::GetCapabilities().MaxTextureSlots;
    if (metal || budget>=22)
    {
        material->IridescenceFactor = float(factor);
        material->IridescenceThicknessMaximum = float(path);
        material->SheenRoughness *= 190.f/255.f;
        material->DiffuseTransmissionFactor *= 190.f/255.f;
        const auto decode=[](double encoded) { return float(std::pow((encoded+.055)/1.055,2.4)); };
        material->DiffuseTransmissionColor={decode(38./255),decode(173./255),decode(71./255)};
        for (unsigned role=PreDiffuseTransmissionTextureCount; role<ForwardMaterialTextureCount; ++role)
            material->Textures[role]={};
    }
    else
    {
        unsigned needed = 22;
        for (unsigned first : {PreDiffuseTransmissionTextureCount, PreSheenTextureCount, PreIridescenceTextureCount})
        {
            material->Textures[first]={};
            material->Textures[first+1]={};
            needed -= 2;
            if (needed<=budget) break;
        }
    }
    check(mixed,"Mixed material maps match the effective factor control",.0002);

    std::cout << "PASS thin-film Airy spectral quadrature, dielectric/metal substrates, linear R/G, reciprocal "
              << "direct light, global/local IBL, zero thickness, 22-resource mixed control, picking and depth; max error=" << maxError << '\n';
}
}
