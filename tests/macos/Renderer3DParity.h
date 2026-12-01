#pragma once
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "Hazel/Renderer/Drawing/Renderer3D.h"
#include "Hazel/Renderer/Resources/EnvironmentResources.h"
#include "Hazel/Scene/RuntimeSession.h"
#include "Hazel/Project/Project.h"
#include "Hazel/Scene/Entity.h"
#include "../migration/MultiscatteringReference.h"
#include "SphereHaloQualification.h"
#include "AnisotropicMaterialQualification.h"
#include "DiffuseTransmissionQualification.h"
#include "SheenQualification.h"
#include "IridescenceQualification.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <limits>
#include <stdexcept>
#include <utility>

namespace Renderer3DParityReference
{
struct SpecularCase
{
    float Weight, IOR;
    glm::vec3 Color;
};
inline const std::array<SpecularCase, 4> SpecularCases{{
    {0, 1.5f, {1, 1, 1}},
    {.38f, 1.76f, {.15f, 2.f, 25.f}},
    {1, 1.5f, {.25f, 1.f, 2.f}},
    {.7f, 0, {1, 1, 1}},
}};
inline std::pair<glm::dvec3, double> SetSpecularCase(Hazel::MaterialDefinition& material,
                                                   const SpecularCase& parameters)
{
    material.SpecularFactor = parameters.Weight;
    material.SpecularColorFactor = parameters.Color;
    material.IndexOfRefraction = parameters.IOR;
    const double ior = parameters.IOR;
    const double weight = parameters.Weight, metal = material.Metallic;
    const double reflectance = ior == 0 ? 1 : std::pow((ior - 1) / (ior + 1), 2);
    glm::dvec3 f0;
    for (int c = 0; c < 3; ++c)
        f0[c] = (1 - metal) * weight * std::min(1., reflectance * parameters.Color[c]) +
                metal * material.BaseColor[c];
    return {f0, metal + weight * (1 - metal)};
}
inline void ResetSpecular(Hazel::MaterialDefinition& material)
{
    material.SpecularFactor = 1;
    material.SpecularColorFactor = glm::vec3(1);
    material.IndexOfRefraction = Hazel::MaterialDefinition::DefaultIOR;
}
} // namespace Renderer3DParityReference

// This isolated HDR gate compares the five cooked Khronos reference cubes to
// independent scene-linear values before any exposure or display transform.
inline void ImportedEmissiveParity(const std::filesystem::path& descriptor,
    const std::function<Hazel::Ref<const Hazel::FramebufferReadback>(const Hazel::Ref<Hazel::Framebuffer>&)>& capture)
{
    using namespace Hazel;
    const auto project = Project::LoadCandidate(descriptor);
    const auto root = project->GetAssetRoot();
    const auto manifest = ReadImport(root / "Imported/EmissiveStrengthTest/Import.himport");
    SceneSubmission frame;
    frame.Assets = CreateRef<ProjectAssets>(root);
    frame.Presentation.SceneReferred = true;
    frame.CaptureRadiance = true;
    frame.Camera.Orthographic = true;
    frame.Camera.Position = {0, 0, 3};
    frame.Camera.ViewProjection = glm::ortho(-1.f, 1.f, -1.f, 1.f, .1f, 10.f) *
        glm::lookAt(glm::vec3(0, 0, 3), glm::vec3(0), glm::vec3(0, 1, 0));

    FramebufferSpecification spec;
    spec.Width = spec.Height = 64;
    const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    auto target = Framebuffer::Create(spec);
    SceneRenderView view;
    unsigned checked = 0;
    double maxError = 0;
    for (const auto& entry : manifest.Meshes)
    {
        const auto mesh = frame.Assets->Mesh(entry.Output);
        if (!mesh.Accepted || mesh.Accepted->Definition.Slots.size() != 1)
            throw std::runtime_error("Khronos emissive fixture lost a cooked mesh slot");
        const auto material = frame.Assets->Material(mesh.Accepted->Definition.Slots.front().Material);
        if (!material.Accepted)
            throw std::runtime_error(material.Error);
        if (material.Accepted->Name == "FlatBackdrop")
            continue;
        const auto& gain = material.Accepted->Name;
        constexpr std::array<std::string_view, 5> gains{"Emit1", "Emit2", "Emit4", "Emit8", "Emit16"};
        const auto match = std::find(gains.begin(), gains.end(), gain);
        if (match == gains.end())
            throw std::runtime_error("Unexpected Khronos emissive fixture material " + gain);
        const auto strength = 1u << (match - gains.begin());
        if (checked & strength)
            throw std::runtime_error("Duplicate Khronos emissive material " + gain);
        SubmittedMesh draw;
        draw.Geometry = mesh.Accepted;
        draw.Materials = {material.Accepted};
        draw.Picking = 401;
        frame.Meshes = {draw};
        target->Bind();
        if (metal) target->Clear({0, 0, 0, 1});
        else { RenderCommand::SetClearColor({0, 0, 0, 1}); RenderCommand::Clear(); }
        target->ClearAttachment(1, -1);
        SceneRenderer::Render(frame, view, target, [] {}, [] {});
        const auto result = capture(target);
        const auto pixel = size_t(spec.Height / 2) * spec.Width + spec.Width / 2;
        if (!result || !result->Completed || !result->Error.empty() || result->Entity[pixel] != draw.Picking)
            throw std::runtime_error("Khronos emissive fixture did not render a complete cube");
        const auto expected = glm::dvec3(.1, .5, .9) * double(strength);
        for (int c = 0; c < 3; ++c)
        {
            const double error = std::abs(double(result->Color[pixel][c]) - expected[c]);
            if (!std::isfinite(error) || error > 2e-6)
                throw std::runtime_error("Khronos emissive HDR mismatch for " + gain);
            maxError = std::max(maxError, error);
        }
        checked |= strength;
    }
    if (checked != 31)
        throw std::runtime_error("Khronos emissive gain coverage is incomplete");
    std::cout << "PASS: five Khronos emissive cubes, native HDR max RGB error=" << maxError << '\n';
}

inline void MaterialCoordinateParity(const std::filesystem::path& output,
    const std::function<Hazel::Ref<const Hazel::FramebufferReadback>(const Hazel::Ref<Hazel::Framebuffer>&)>& capture)
{
    using namespace Hazel;
    const auto root = output / "coordinate-input";
    std::filesystem::create_directories(root);
    auto writeTexture = [&](const char* name, unsigned side, const auto& pixels) {
        std::array<uint8_t, 18> header{};
        header[2] = 2;
        header[12] = header[14] = uint8_t(side);
        header[16] = 32;
        header[17] = 0x28;
        std::ofstream file(root / name, std::ios::binary);
        file.write(reinterpret_cast<const char*>(header.data()), header.size());
        file.write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
        if (!file) throw std::runtime_error("Could not write the native coordinate test texture");
    };
    writeTexture("coverage.tga", 2, std::array<uint8_t, 16>{
        0,0,255,255, 0,255,0,255, 255,0,0,64, 0,255,255,64});
    writeTexture("normal.tga", 1, std::array<uint8_t, 4>{255,128,255,255});

    auto mesh = CreateRef<MeshAsset>();
    mesh->Definition.ID = mesh->Geometry.Mesh = 631;
    mesh->Generation = 632;
    for (glm::vec2 position : {glm::vec2(-1,-1), glm::vec2(1,-1), glm::vec2(1,1), glm::vec2(-1,1)}) {
        MeshVertex vertex;
        vertex.Position = {position, 0};
        vertex.UV = (position + 1.f) * .5f;
        vertex.UV1 = {1 - vertex.UV.x, vertex.UV.y};
        mesh->Geometry.Vertices.push_back(vertex);
    }
    mesh->Geometry.Indices = {0,1,2,0,2,3};
    mesh->Geometry.Primitives = {{633, 0, 6, MeshUV0 | MeshUV1, {}}};
    mesh->Geometry.UpdateBounds();
    auto material = CreateRef<MaterialDefinition>();
    material->Model = MaterialModel::Unlit;
    material->Alpha = MaterialAlpha::Mask;
    auto& base = material->Textures[unsigned(MaterialTexture::BaseColor)];
    base.Image = "coverage.tga";
    base.Min = base.Mag = TextureFilter::Nearest;
    base.S = base.T = TextureWrap::ClampToEdge;
    base.Coordinates.Set = 1;
    base.Coordinates.Offset = {0, 1};
    base.Coordinates.Rotation = glm::half_pi<float>();

    SceneSubmission frame;
    frame.Assets = CreateRef<ProjectAssets>(root);
    frame.Camera.Position = {0,0,3};
    frame.Camera.Orthographic = true;
    frame.Camera.Projection = glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f);
    frame.Camera.View = glm::lookAt(glm::vec3(0,0,3),glm::vec3(0),glm::vec3(0,1,0));
    frame.Camera.ViewProjection = frame.Camera.Projection * frame.Camera.View;
    frame.PreviousViewProjection = frame.Camera.ViewProjection;
    SubmittedMesh draw;
    draw.Geometry = mesh;
    draw.Materials = {material};
    draw.Picking = 634;
    draw.PreviousValid = true;
    frame.Meshes = {draw};

    const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    FramebufferSpecification spec;
    spec.Width = spec.Height = 64;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    auto target = Framebuffer::Create(spec);
    const auto render = [&](bool depth, bool motion) {
        target->Bind();
        if (metal) target->Clear({0,0,0,1});
        else { RenderCommand::SetClearColor({0,0,0,1}); RenderCommand::Clear(); }
        target->ClearAttachment(1, -1);
        Renderer3D::Render(frame, false, depth, motion);
        auto result = capture(target);
        if (!result || !result->Completed || !result->Error.empty())
            throw std::runtime_error("Texture coordinate capture failed");
        return result;
    };
    const auto color = render(false, false), motion = render(false, true);
    // OpenGL can directly read depth. Metal's preparation target has no color
    // attachment and is consumed by the real AO pass instead of being submitted alone.
    Ref<const FramebufferReadback> depth;
    if (metal) {
        frame.Presentation.AmbientOcclusion.Enabled = true;
        SceneRenderView view;
        target->Bind();
        target->Clear({0,0,0,1});
        SceneRenderer::Render(frame, view, target, [] {}, [] {});
        depth = capture(target);
        frame.Presentation.AmbientOcclusion.Enabled = false;
        if (!view.AmbientDepth || !depth || !depth->Completed || !depth->Error.empty())
            throw std::runtime_error("Metal's transformed-mask depth producer failed");
    } else {
        depth = render(true, false);
    }
    for (unsigned y : {16u, 48u}) for (unsigned x : {16u, 48u}) {
        const auto pixel = size_t(y) * spec.Width + x;
        const bool visible = x < 32;
        if ((color->Entity[pixel] == draw.Picking) != visible ||
            (motion->Entity[pixel] == draw.Picking) != visible ||
            (depth->Depth[pixel] < 1) != visible)
            throw std::runtime_error("Forward, depth and motion disagree on transformed alpha coverage");
        if (visible) {
            const glm::vec3 expected = y > 32 ? glm::vec3(0,1,0) : glm::vec3(1,0,0);
            if (glm::length(glm::vec3(color->Color[pixel]) - expected) > 1e-6f)
                throw std::runtime_error("UV1 selection plus rotation/offset moved the wrong source texel");
        }
    }
    base.S = TextureWrap::MirroredRepeat;
    base.Coordinates.Offset.x += 1;
    const auto mirrored = render(false, false);
    for (unsigned y : {16u, 48u}) {
        const auto pixel = size_t(y) * spec.Width + 16;
        const glm::vec3 expected = y > 32 ? glm::vec3(1,0,0) : glm::vec3(0,1,0);
        if (mirrored->Entity[pixel] != draw.Picking ||
            glm::length(glm::vec3(mirrored->Color[pixel]) - expected) > 1e-6f)
            throw std::runtime_error("Mirrored-repeat sampler did not wrap transformed UV1");
    }
    material->Alpha = MaterialAlpha::Opaque;
    base.Coordinates = {};
    base.Coordinates.Scale = {128, 128};
    base.S = base.T = TextureWrap::Repeat;
    base.Min = TextureFilter::LinearMipmapLinear;
    base.Mag = TextureFilter::Linear;
    const auto minified = render(false, false);
    const auto center = size_t(32) * spec.Width + 32;
    if (glm::length(glm::vec3(minified->Color[center]) - glm::vec3(.5f,.5f,.25f)) > .008f)
        throw std::runtime_error("Transformed minification did not sample the linear-light color mip");
    material->Model = MaterialModel::MetallicRoughness;
    base.Image.clear();
    auto& normal = material->Textures[unsigned(MaterialTexture::Normal)];
    normal.Image = "normal.tga";
    normal.Coordinates.Rotation = glm::half_pi<float>();
    frame.Debug = SurfaceView::Normal;
    frame.Light = SubmittedDirectional{{0,0,1}, glm::vec3(1)};
    const auto normals = render(false, false);
    const auto pixel = size_t(32) * spec.Width + 32;
    const auto expected = glm::normalize(glm::vec3(-1.f/255, 1, 1)) * .5f + .5f;
    if (glm::length(glm::vec3(normals->Color[pixel]) - expected) > .0001f)
        throw std::runtime_error("Rotated normal texture did not follow its effective tangent frame");
    normal.Coordinates.Rotation = 0;
    normal.Coordinates.Scale.x = -1;
    const auto reflected = render(false, false);
    const auto expectedReflection = glm::normalize(glm::vec3(-1, 1.f/255, 1)) * .5f + .5f;
    if (glm::length(glm::vec3(reflected->Color[pixel]) - expectedReflection) > .0001f)
        throw std::runtime_error("Mirrored normal texture lost its tangent handedness");
    std::cout << "PASS: UV1 affine texels, mirror sampling, linear mips, alpha coverage and tangent frames\n";

    const std::array<uint8_t, 4> alpha{64,192,128,224};
    const std::array<std::array<uint8_t, 3>, 4> colors{{
        {32,128,200}, {180,64,48}, {64,160,96}, {96,40,152}}};
    std::array<uint8_t, 16> strengths{}, encodedColors{};
    for (unsigned i = 0; i < 4; ++i)
    {
        strengths[4*i] = 255; // Only alpha contributes to specular weight.
        strengths[4*i+3] = alpha[i];
        encodedColors[4*i] = colors[i][2];
        encodedColors[4*i+1] = colors[i][1];
        encodedColors[4*i+2] = colors[i][0];
        encodedColors[4*i+3] = 17; // Color sampling ignores this alpha.
    }
    writeTexture("weight.tga",2,strengths);
    writeTexture("specular.tga",2,encodedColors);
    normal = {};
    auto& weight = material->Textures[unsigned(MaterialTexture::SpecularWeight)];
    auto& tint = material->Textures[unsigned(MaterialTexture::SpecularColor)];
    for (auto* input : {&weight, &tint})
    {
        input->Min = input->Mag = TextureFilter::Nearest;
        input->S = input->T = TextureWrap::ClampToEdge;
    }
    weight.Image = "weight.tga";
    tint.Image = "specular.tga";
    tint.Coordinates = {1, {0,1}, {1,1}, glm::half_pi<float>()};
    material->BaseColor = {.18f,.29f,.45f,1};
    material->Roughness = .65f;
    material->SpecularFactor = .55f;
    material->SpecularColorFactor = {1,.8f,2};
    frame.Debug = SurfaceView::Direct;
    frame.LinearLightingInspection = true;
    const auto textured = render(false, false);
    double maxSpecularTextureError = 0;
    for (unsigned y : {16u,48u}) for (unsigned x : {16u,48u})
    {
        const size_t pixel = size_t(y)*spec.Width + x;
        const unsigned original = (y>32 ? 2u : 0u) + (x>32 ? 1u : 0u);
        const unsigned transformed = (x>32 ? 2u : 0u) + (y>32 ? 1u : 0u);
        const double strength = double(material->SpecularFactor) * alpha[original] / 255;
        glm::dvec3 f0;
        for (unsigned channel = 0; channel < 3; ++channel)
        {
            const double code = colors[transformed][channel] / 255.;
            const double linear = code <= .04045 ? code / 12.92 : std::pow((code + .055) / 1.055, 2.4);
            f0[channel] = .04 * linear * double(material->SpecularColorFactor[channel]) * strength;
        }
        const auto expected = OracleSpecularMultiscatteringBRDF(glm::dvec3(material->BaseColor),
            0, material->Roughness, {0,0,1}, {0,0,1}, {0,0,1}, f0, strength);
        const auto error = glm::abs(glm::dvec3(textured->Color[pixel]) - expected);
        const double worst = std::max({error.x,error.y,error.z});
        if (!std::isfinite(worst) || worst > .0001 || textured->Entity[pixel] != draw.Picking)
            throw std::runtime_error("Native specular alpha, sRGB or independent transformed coordinates differ");
        maxSpecularTextureError = std::max(maxSpecularTextureError,worst);
    }
    std::cout << "PASS: native specular alpha and sRGB textures with independent UVs, max RGB error="
              << maxSpecularTextureError << '\n';

    const std::array<uint8_t, 4> red{64,128,0,240}, green{58,147,200,255};
    std::array<uint8_t, 16> coatScalars{};
    for (unsigned i = 0; i < 4; ++i)
    {
        coatScalars[4*i] = 23;
        coatScalars[4*i+1] = green[i];
        coatScalars[4*i+2] = red[i];
        coatScalars[4*i+3] = 19;
    }
    writeTexture("coat.tga",2,coatScalars);
    auto &coatWeightMap = material->Textures[unsigned(MaterialTexture::ClearcoatWeight)];
    auto &coatRoughnessMap = material->Textures[unsigned(MaterialTexture::ClearcoatRoughness)];
    auto &coatNormalMap = material->Textures[unsigned(MaterialTexture::ClearcoatNormal)];
    coatWeightMap = weight;
    coatWeightMap.Image = "coat.tga";
    coatRoughnessMap = coatWeightMap;
    coatRoughnessMap.Coordinates = tint.Coordinates;
    coatNormalMap = coatRoughnessMap;
    coatNormalMap.Image = "normal.tga";
    material->ClearcoatFactor = .75f;
    material->ClearcoatRoughness = .8f;
    material->ClearcoatNormalScale = -.5f;
    const auto mapped = render(false, false);
    const glm::dvec3 surfaceN(0,0,1);
    const auto coatN = glm::normalize(glm::dvec3(.5/255, .5, 1));
    double mappedError = 0;
    for (unsigned y : {16u,48u}) for (unsigned x : {16u,48u})
    {
        const size_t pixel = size_t(y)*spec.Width + x;
        const unsigned original = (y>32 ? 2u : 0u) + (x>32 ? 1u : 0u);
        const unsigned transformed = (x>32 ? 2u : 0u) + (y>32 ? 1u : 0u);
        const double strength = double(material->ClearcoatFactor) * red[original] / 255;
        const double roughness = double(material->ClearcoatRoughness) * green[transformed] / 255;
        const double cosine = glm::dot(surfaceN,coatN);
        const auto ab = MultiscatteringAlbedo(cosine,roughness);
        const auto avg = MultiscatteringAverage(roughness);
        const double pass = 1 - strength*ReferenceMultiscatteringEnergy(glm::dvec3(.04),ab,avg).Reflected.x;
        const auto coat = OracleMultiscatteringBRDF(glm::dvec3(.04),1,roughness,coatN,surfaceN,surfaceN);
        const auto expected = glm::dvec3(textured->Color[pixel])*(pass*pass)+coat*strength;
        const double error = glm::length(glm::dvec3(mapped->Color[pixel])-expected);
        if (!std::isfinite(error) || error > .0001 || mapped->Entity[pixel] != draw.Picking)
            throw std::runtime_error("Mapped clearcoat channels, normal scale or transformed UV1 frame differ");
        mappedError = std::max(mappedError,error);
    }
    coatWeightMap = coatRoughnessMap = coatNormalMap = {};
    material->ClearcoatNormalScale = 1;
    std::cout << "PASS: mapped clearcoat R/G, independent mirrored UV1 normal and simultaneous specular maps, max RGB error="
              << mappedError << '\n';

    weight.Image.clear();
    tint.Image.clear();
    material->SpecularFactor = 1;
    material->SpecularColorFactor = glm::vec3(1);
    material->Metallic = .4f;
    const glm::dvec3 N(0,0,1);
    double coatError = 0, reciprocalError = 0;
    for (double coatRoughness : {.18,.45,.85})
    {
        material->ClearcoatRoughness = float(coatRoughness);
        for (double coatWeight : {.4,1.})
        {
            material->ClearcoatFactor = float(coatWeight);
            const auto mean = MultiscatteringAverage(coatRoughness);
            for (double cosine : {.19,.73,1.})
            {
                const glm::dvec3 directions[] = {
                    {std::sqrt(1-cosine*cosine),0,cosine}, glm::normalize(glm::dvec3(-.2,.35,1))};
                glm::dvec3 measured[2];
                for (unsigned swapped=0; swapped<2; ++swapped)
                {
                    const auto V = directions[swapped], L = directions[1-swapped];
                    frame.Camera.ToCamera = glm::vec3(V);
                    frame.Light = SubmittedDirectional{glm::vec3(L), glm::vec3(1)};
                    const auto image = render(false,false);
                    const auto base = OracleMultiscatteringBRDF(glm::dvec3(material->BaseColor),
                        material->Metallic,material->Roughness,N,V,L);
                    const auto coat = OracleMultiscatteringBRDF(glm::dvec3(.04),1,coatRoughness,N,V,L);
                    const auto pass = [&](double cosineToCoat) {
                        const auto ab = MultiscatteringAlbedo(cosineToCoat,coatRoughness);
                        return 1-coatWeight*ReferenceMultiscatteringEnergy(glm::dvec3(.04),ab,mean).Reflected.x;
                    };
                    const auto expected = base*(pass(V.z)*pass(L.z))+coat*coatWeight;
                    measured[swapped] = glm::dvec3(image->Color[center])/L.z;
                    const double error = glm::length(glm::dvec3(image->Color[center])-expected);
                    if (!std::isfinite(error) || error > .00025)
                        throw std::runtime_error("Layered direct clearcoat differs from the FP64 oracle");
                    coatError = std::max(coatError,error);
                }
                const double reciprocal = glm::length(measured[0]-measured[1]);
                if (reciprocal > .00025)
                    throw std::runtime_error("Layered clearcoat direct reciprocity failed");
                reciprocalError = std::max(reciprocalError,reciprocal);
            }
        }
    }
    std::cout << "PASS: clearcoat direct FP64 oracle, max RGB error=" << coatError
              << ", reciprocity error=" << reciprocalError << '\n';
}

inline void OpticalTransmissionParity(const std::filesystem::path& output,
    const std::function<Hazel::Ref<const Hazel::FramebufferReadback>(const Hazel::Ref<Hazel::Framebuffer>&)>& capture)
{
    using namespace Hazel;
    const auto assetRoot=output/"TransmissionAssets";
    const std::filesystem::path native="Native/Direct_v1";
    std::filesystem::create_directories(assetRoot/native.parent_path());
    std::filesystem::copy(std::filesystem::absolute("examples/RenderingReference/Assets")/native,
        assetRoot/native,std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
    // One RGBA texel, authored red .25, with deliberately different G, B and A.
    const unsigned char tga[]{0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,40, 253,192,64,224};
    std::ofstream texture(assetRoot/"Transmission.tga",std::ios::binary);
    texture.write(reinterpret_cast<const char*>(tga),sizeof(tga));
    texture.close();
    if (!texture) throw std::runtime_error("Cannot write optical reference map");
    SceneSubmission frame;
    frame.Assets=CreateRef<ProjectAssets>(assetRoot);
    frame.CaptureRadiance=true;
    frame.Presentation.SceneReferred=true;
    frame.Camera.Orthographic=true;
    frame.Camera.Position={0,0,3};
    frame.Camera.View=glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
    frame.Camera.Projection=glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f);
    frame.Camera.ViewProjection=frame.Camera.Projection*frame.Camera.View;
    auto mesh=frame.Assets->Mesh(native/"UnitCube.hmesh");
    if (!mesh.Accepted) throw std::runtime_error(mesh.Error);
    auto field=CreateRef<MaterialDefinition>();
    field->Model=MaterialModel::Unlit;
    field->BaseColor={.25f,.5f,.75f,1};
    auto glass=CreateRef<MaterialDefinition>();
    glass->BaseColor={.8f,.6f,.4f,.01f};
    glass->Roughness=0;
    glass->SpecularFactor=0;
    auto draw=[&](const Ref<MaterialDefinition>& material, int identity, float z, float extent) {
        SubmittedMesh item;
        item.Geometry=mesh.Accepted;
        item.Materials={material};
        item.Picking=identity;
        item.SetWorld(glm::translate(glm::mat4(1),glm::vec3(0,0,z))*
            glm::scale(glm::mat4(1),glm::vec3(extent,extent,.1f)));
        return item;
    };
    frame.Meshes={draw(field,100,-.5f,1.8f),draw(glass,-123456789,.2f,1)};
    const bool metal=RendererAPI::GetAPI()==RendererAPI::API::Metal;
    FramebufferSpecification size;
    size.Width=65;
    size.Height=63;
    size.Attachments={FramebufferTextureFormat::RGBA32F,FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    auto target=Framebuffer::Create(size);
    SceneRenderView view;
    double maximumError=0;
    auto check=[&](const char* label, glm::dvec3 expected, int id, double depth) {
        target->Bind();
        if (metal) target->Clear(glm::vec4(0));
        else {
            RenderCommand::SetClearColor(glm::vec4(0));
            RenderCommand::Clear();
            target->ClearAttachment(1,-1);
        }
        SceneRenderer::Render(frame,view,target,[] {},[] {});
        const auto result=capture(target);
        const auto pixel=size_t(result->Height/2)*result->Width+result->Width/2;
        const double error=glm::length(glm::dvec3(result->Color[pixel])-expected);
        maximumError=std::max(maximumError,error);
        if (!result->Completed || !std::isfinite(error) || error>2e-4 ||
            result->Entity[pixel]!=id || std::abs(result->Depth[pixel]-depth)>1e-6)
            throw std::runtime_error(std::string("Optical transmission color/depth/ID differed in ")+label+
                " (RGB error "+std::to_string(error)+", ID "+std::to_string(result->Entity[pixel])+
                ", depth "+std::to_string(result->Depth[pixel])+")");
    };
    const auto lit=glm::dvec3(field->BaseColor);
    const auto transmitted=lit*glm::dvec3(glass->BaseColor);
    const double glassDepth=(3-.25-.1)/9.9, fieldDepth=(3+.45-.1)/9.9;
    glass->TransmissionFactor=1;
    check("sharp thin interface",transmitted,-123456789,glassDepth);
    glass->TransmissionFactor=.6f;
    glass->Textures[unsigned(MaterialTexture::Transmission)].Image="Transmission.tga";
    check("red map times factor",transmitted*(.6*64/255),-123456789,glassDepth);
    glass->Metallic=1;
    check("conductor",glm::dvec3(0),-123456789,glassDepth);
    glass->Metallic=0;
    glass->Alpha=MaterialAlpha::Mask;
    check("alpha mask hole",lit,100,fieldDepth);
    glass->Alpha=MaterialAlpha::Opaque;
    glass->TransmissionFactor=1;
    glass->Textures[unsigned(MaterialTexture::Transmission)]={};
    auto farther=CreateRef<MaterialDefinition>(*glass);
    farther->BaseColor={0,0,0,1};
    frame.Meshes.insert(frame.Meshes.begin(),draw(farther,90,-.15f,1.5f));
    target->Resize(77,71);
    check("one nearest interface after resize",transmitted,-123456789,glassDepth);
    frame.Meshes.push_back(draw(field,200,.5f,.4f));
    check("opaque foreground",lit,200,(3-.55-.1)/9.9);
    frame.Meshes={draw(field,100,-.5f,1.8f),draw(glass,-123456789,.2f,1)};
    glass->DoubleSided=true;
    glass->ThicknessFactor=2;
    glass->AttenuationDistance=.2f;
    glass->AttenuationColor={.25f,.64f,0};
    const auto attenuation=glm::dvec3(glass->AttenuationColor);
    check("volume world scale and colored Beer-Lambert",transmitted*attenuation,-123456789,glassDepth);
    glass->Textures[unsigned(MaterialTexture::Thickness)].Image="Transmission.tga";
    check("volume green thickness map",
          transmitted*glm::pow(attenuation,glm::dvec3(192./255)),-123456789,glassDepth);
    glass->Textures[unsigned(MaterialTexture::Thickness)]={};
    glass->AttenuationDistance=std::numeric_limits<float>::infinity();
    const double tilt=glm::pi<double>()/6;
    const double inwardX=-std::sin(tilt)*(std::sqrt(1-std::pow(std::sin(tilt)/1.5,2))-std::cos(tilt)/1.5);
    const double sampleX=inwardX*.2/std::sqrt(1-std::pow(std::sin(tilt)/1.5,2));
    if (sampleX>-.026 || sampleX<-.11)
        throw std::runtime_error("Snell slab control misses the independent backdrop stripe");
    frame.Meshes[0].SetWorld(glm::translate(glm::mat4(1),glm::vec3(-.11f,0,-.5f))*
        glm::scale(glm::mat4(1),glm::vec3(.19f,1.8f,.1f)));
    frame.Meshes[1].SetWorld(glm::translate(glm::mat4(1),glm::vec3(0,0,.2f))*
        glm::rotate(glm::mat4(1),float(tilt),glm::vec3(0,1,0))*glm::scale(glm::mat4(1),glm::vec3(1,1,.1f)));
    const double tiltedDepth=(3-.2-.05/std::cos(tilt)-.1)/9.9;
    check("Snell slab shifts the center ray onto the stripe",transmitted,-123456789,tiltedDepth);
    // With 20/V=40 and central IOR 1.5, the red ray reaches 1.0.
    // The green and blue rays still hit the stripe. The control above
    // and the matched-IOR case below lock both unsplit endpoints.
    glass->Dispersion=40;
    check("Abbe spread separates the red ray from green and blue",
          {0,transmitted.g,transmitted.b},-123456789,tiltedDepth);
    glass->Dispersion=0;
    glass->IndexOfRefraction=1;
    check("matched IOR leaves the center ray on the clear color",glm::dvec3(0),-123456789,tiltedDepth);
    glass->ThicknessFactor=200;
    frame.Presentation.Background={.1f,.2f,.3f,1};
    check("off-screen volume falls back to scene background",
          glm::dvec3(frame.Presentation.Background)*glm::dvec3(glass->BaseColor),-123456789,tiltedDepth);
    auto red=CreateRef<MaterialDefinition>(*field);
    red->BaseColor={.9f,.1f,.2f,.25f};
    red->Alpha=MaterialAlpha::Blend;
    auto green=CreateRef<MaterialDefinition>(*field);
    green->BaseColor={.2f,.7f,.4f,.5f};
    green->Alpha=MaterialAlpha::Blend;
    frame.Meshes={draw(green,400,.2f,1),draw(red,300,-.15f,1),draw(field,100,-.5f,1.8f)};
    const auto redOver=glm::mix(lit,glm::dvec3(red->BaseColor),.25);
    const auto both=glm::mix(redOver,glm::dvec3(green->BaseColor),.5);
    check("sorted source-over coverage in linear HDR",both,400,fieldDepth);
    std::reverse(frame.Meshes.begin(),frame.Meshes.end());
    check("blend order independent of submission order",both,400,fieldDepth);
    green->BaseColor.a=0;
    check("zero coverage leaves previous color and selection",redOver,300,fieldDepth);
    frame.Meshes.push_back(draw(field,200,.5f,.4f));
    check("opaque foreground occludes coverage blend",lit,200,(3-.55-.1)/9.9);
    green->BaseColor.a=.5f;
    glass->ThicknessFactor=0;
    frame.Meshes={draw(green,400,.35f,1),draw(glass,-123456789,.2f,1),draw(field,100,-.5f,1.8f)};
    check("coverage composited over optical transmission",
          glm::mix(transmitted,glm::dvec3(green->BaseColor),.5),400,glassDepth);
    std::cout<<"PASS FP64 transmission, volume, dispersion and sorted alpha controls; max RGB error="
             <<maximumError<<'\n';
}

// Both native backends render the same saved production scenes, accepted asset
// generations and authored camera. The caller owns only completion/readback.
inline void Renderer3DParity(const std::filesystem::path& output,
    const std::function<Hazel::Ref<const Hazel::FramebufferReadback>(const Hazel::Ref<Hazel::Framebuffer>&)>& capture)
{
    using namespace Hazel;
    using namespace Renderer3DParityReference;
    std::filesystem::create_directories(output);
    if (!FileSystem::GetEnvironmentPath("HAZEL_IRIDESCENCE_TEST").empty())
    {
        IridescenceQualification::Run(output,capture);
        return;
    }
    if (!FileSystem::GetEnvironmentPath("HAZEL_SHEEN_TEST").empty())
    {
        SheenQualification::Run(output,capture);
        return;
    }
    if (!FileSystem::GetEnvironmentPath("HAZEL_DIFFUSE_TRANSMISSION_TEST").empty())
    {
        DiffuseTransmissionQualification::Run(output,capture);
        return;
    }
    if (!FileSystem::GetEnvironmentPath("HAZEL_ANISOTROPY_TEST").empty())
    {
        AnisotropicMaterialQualification::Run(output,capture);
        return;
    }
    if (!FileSystem::GetEnvironmentPath("HAZEL_OPTICAL_TRANSMISSION_TEST").empty())
    {
        OpticalTransmissionParity(output,capture);
        return;
    }
    if (const auto project = FileSystem::GetEnvironmentPath("HAZEL_SPHERE_HALO_PROJECT"); !project.empty())
    {
        SphereHaloQualification::Run(output, Project::LoadCandidate(project)->GetAssetRoot(), capture);
        return;
    }
    if (const auto emissive = FileSystem::GetEnvironmentPath("HAZEL_IMPORT_EMISSIVE_PROJECT"); !emissive.empty())
    {
        ImportedEmissiveParity(emissive, capture);
        return;
    }
    MaterialCoordinateParity(output, capture);
    const auto selected=FileSystem::GetEnvironmentPath("HAZEL_RENDERING_REFERENCE_PROJECT");
    const auto projectRoot=selected.empty()?std::filesystem::absolute("examples/RenderingReference"):selected.parent_path();
    const auto runtimeBRDF=ReadRuntimeBRDF();
    const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    FramebufferSpecification spec;
    spec.Width = 320; spec.Height = 180;
    spec.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    Ref<Framebuffer> display;
    const auto save = [&](const std::string& name, const Ref<const FramebufferReadback>& result) {
        if (!result || !result->Completed || !result->Error.empty()) throw std::runtime_error("Incomplete 3D capture");
        std::ofstream file(output / (name + ".bin"), std::ios::binary);
        for (size_t i = 0; i < result->Color.size(); ++i) {
            file.write(reinterpret_cast<const char*>(&result->Color[i]), 16);
            file.write(reinterpret_cast<const char*>(&result->Entity[i]), 4);
            file.write(reinterpret_cast<const char*>(&result->Depth[i]), 4);
        }
        if (!file) throw std::runtime_error("Cannot save 3D parity capture");
    };
    // Independent fixed-camera cube tests use the same production factories,
    // SceneRenderer and direct FP64 reference as the accepted OpenGL suite.
    {
        auto project = Project::LoadCandidate((projectRoot/"RenderingReference-Direct-PerspectivePBR.hproj"));
        auto assets = CreateRef<ProjectAssets>(project->GetAssetRoot());
        auto mesh = assets->Mesh("Native/Direct_v1/UnitCube.hmesh");
        if (!mesh.Accepted) throw std::runtime_error(mesh.Error);
        display = Framebuffer::Create(spec);
        SceneSubmission frame;
        frame.Assets = assets; frame.Presentation.SceneReferred = true;
        frame.Debug = SurfaceView::Direct; frame.LinearLightingInspection = true;
        frame.Camera.Orthographic = true; frame.Camera.Position = {0,0,3}; frame.Camera.ToCamera = {0,0,1};
        frame.Camera.ViewProjection = glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f)*
            glm::lookAt(glm::vec3(0,0,3),glm::vec3(0),glm::vec3(0,1,0));
        const auto light = glm::normalize(glm::vec3(.3f,.4f,1));
        frame.Light = SubmittedDirectional{light,glm::vec3(2)};
        auto material = CreateRef<MaterialDefinition>(); material->BaseColor = {.18f,.4f,.7f,1};
        SubmittedMesh draw; draw.Geometry = mesh.Accepted; draw.Materials = {material}; draw.Picking = -2000000003;
        frame.Meshes = {draw};
        SceneRenderView view;
        const auto render = [&] {
            display->Bind();
            if (metal) display->Clear({0,0,0,1});
            else { RenderCommand::SetClearColor({0,0,0,1}); RenderCommand::Clear(); }
            display->ClearAttachment(1,-1);
            SceneRenderer::Render(frame,view,display,[]{},[]{});
            return capture(display);
        };
        for (float metallic : {0.f,.5f,1.f}) for (float roughness : {0.f,.1f,.25f,.5f,.75f,1.f}) {
            material->Metallic=metallic;material->Roughness=roughness;
            auto result=render(); const size_t pixel=size_t(spec.Height/2)*spec.Width+spec.Width/2;
            const auto expected=OracleMultiscatteringBRDF(glm::dvec3(material->BaseColor),metallic,roughness,{0,0,1},{0,0,1},glm::dvec3(light))*2.;
            for (int c=0;c<3;++c) if (!std::isfinite(result->Color[pixel][c]) || std::abs(result->Color[pixel][c]-expected[c])>.002)
                throw std::runtime_error("Native direct FP64 oracle failed");
            if (result->Entity[pixel]!=draw.Picking || std::abs(result->Depth[pixel]-(2.5-.1)/9.9)>1e-6)
                throw std::runtime_error("Native cube signed ID/analytic depth failed");
        }
        double maxDirectIORError = 0, maxIORReciprocityError = 0;
        for (float ior : {0.f, 1.f, 1.33f, 1.76f, 2.42f}) {
            material->IndexOfRefraction = ior;
            const double f0 = ior == 0 ? 1 : std::pow((double(ior) - 1) / (double(ior) + 1), 2);
            for (float metallic : {0.f, .45f, 1.f}) for (float roughness : {.17f, .55f, 1.f}) {
                material->Metallic = metallic;
                material->Roughness = roughness;
                const auto grazing = glm::normalize(glm::vec3(.65f, .73f, .18f));
                glm::dvec3 forward(0);
                for (bool swap : {false, true}) {
                    const auto illumination = swap ? grazing : light;
                    const auto viewDirection = swap ? light : grazing;
                    frame.Camera.ToCamera = viewDirection;
                    frame.Light = SubmittedDirectional{illumination, glm::vec3(2)};
                    const auto result = render();
                    const size_t pixel = size_t(spec.Height / 2) * spec.Width + spec.Width / 2;
                    const auto expected = OracleMultiscatteringBRDF(glm::dvec3(material->BaseColor),
                        metallic, roughness, {0, 0, 1}, glm::dvec3(viewDirection),
                        glm::dvec3(illumination), f0) * 2.;
                    if (result->Entity[pixel] != draw.Picking)
                        throw std::runtime_error("Dielectric IOR changed picking coverage");
                    const auto brdf = glm::dvec3(result->Color[pixel]) / double(illumination.z);
                    if (!swap) forward = brdf;
                    for (int c = 0; c < 3; ++c) {
                        const double error = std::abs(result->Color[pixel][c] - expected[c]);
                        if (!std::isfinite(error) || error > .002)
                            throw std::runtime_error("Native direct dielectric IOR FP64 oracle failed");
                        maxDirectIORError = std::max(maxDirectIORError, error);
                        const double reciprocalError = std::abs(brdf[c] - forward[c]);
                        if (reciprocalError > .00002 * std::max(1., std::abs(forward[c])))
                            throw std::runtime_error("Native dielectric IOR reciprocity failed");
                        maxIORReciprocityError = std::max(maxIORReciprocityError, reciprocalError);
                    }
                }
            }
        }
        std::cout << "PASS: native direct dielectric IOR FP64 oracle, 90 cases, max RGB error="
                  << maxDirectIORError << ", reciprocity error=" << maxIORReciprocityError << '\n';
        double maxSpecularDirectError = 0, maxSpecularReciprocityError = 0;
        const auto grazing = glm::normalize(glm::vec3(.65f, .73f, .18f));
        for (const auto& parameters : SpecularCases) for (float metal : {0.f, .45f, 1.f})
            for (float roughness : {.17f, .55f, 1.f})
            {
                material->Metallic = metal;
                material->Roughness = roughness;
                const auto [f0, f90] = SetSpecularCase(*material, parameters);
                glm::dvec3 referenceDirection(0);
                for (bool swap : {false, true})
                {
                    const auto illumination = swap ? grazing : light;
                    const auto viewing = swap ? light : grazing;
                    frame.Camera.ToCamera = viewing;
                    frame.Light = SubmittedDirectional{illumination, glm::vec3(2)};
                    const auto image = render();
                    const size_t pixel = size_t(spec.Height/2)*spec.Width + spec.Width/2;
                    const auto expected = OracleSpecularMultiscatteringBRDF(
                        glm::dvec3(material->BaseColor), metal, roughness, {0,0,1},
                        glm::dvec3(viewing), glm::dvec3(illumination), f0, f90) * 2.;
                    const glm::dvec3 actual = glm::dvec3(image->Color[pixel]);
                    const auto brdf = actual / double(illumination.z);
                    if (!swap) referenceDirection = brdf;
                    for (int c = 0; c < 3; ++c)
                    {
                        const double error = std::abs(actual[c] - expected[c]);
                        const double reciprocal = std::abs(brdf[c] - referenceDirection[c]);
                        if (!std::isfinite(error) || error > .002 || reciprocal > .00002 ||
                            image->Entity[pixel] != draw.Picking)
                            throw std::runtime_error("Native weighted dielectric BRDF or reciprocity failed");
                        maxSpecularDirectError = std::max(maxSpecularDirectError, error);
                        maxSpecularReciprocityError = std::max(maxSpecularReciprocityError, reciprocal);
                    }
                }
            }
        std::cout << "PASS: weighted dielectric direct FP64 oracle, 72 cases, max RGB error="
                  << maxSpecularDirectError << ", reciprocity error=" << maxSpecularReciprocityError << '\n';
        ResetSpecular(*material);
        frame.Camera.ToCamera = {0,0,1};
        material->Model=MaterialModel::Unlit; frame.Debug=SurfaceView::BaseColor; frame.LinearLightingInspection=false;
        for (const auto scale : {glm::vec3(1),glm::vec3(-1,1,1),glm::vec3(1,.5f,2)}) {
            frame.Meshes[0].SetWorld(glm::scale(glm::mat4(1),scale));
            auto result=render();const size_t pixel=size_t(spec.Height/2)*spec.Width+spec.Width/2;
            if(result->Entity[pixel]!=draw.Picking)throw std::runtime_error("Mirrored/nonuniform cube missing");
            for(int c=0;c<3;++c)if(std::abs(result->Color[pixel][c]-material->BaseColor[c])>1e-6)
                throw std::runtime_error("Immutable unlit material/winding failed");
        }
        for (float z : {4.f,-11.f}) {
            frame.Meshes[0].SetWorld(glm::translate(glm::mat4(1),{0,0,z}));auto result=render();
            for(auto id:result->Entity)if(id!=-1)throw std::runtime_error("Near/far clipping failed");
        }
        frame.Meshes[0].SetWorld(glm::mat4(1)); material->Alpha=MaterialAlpha::Mask;material->BaseColor.a=.1f;
        auto masked=render();for(auto id:masked->Entity)if(id!=-1)throw std::runtime_error("Masked geometry wrote IDs");
        material->BaseColor.a=1;material->Alpha=MaterialAlpha::Opaque;material->Model=MaterialModel::MetallicRoughness;
        frame.Debug=SurfaceView::Direct;frame.LinearLightingInspection=true;
        material->Metallic=1;material->Roughness=0;frame.Light=SubmittedDirectional{{0,0,1},glm::vec3(1000)};
        auto hdr=render();const size_t pixel=size_t(spec.Height/2)*spec.Width+spec.Width/2;
        if(!std::isfinite(hdr->Color[pixel].b)||hdr->Color[pixel].b<=65504)throw std::runtime_error("Native FP32 HDR highlight lost");
        save("independent-hdr",hdr);
        auto environment = CreateRef<PreparedEnvironment>(ReadPreparedEnvironment(project->GetAssetRoot(),
            "Reference/IBL_v1/Constant.henv"));
        for(auto& mip:environment->Background.Mips) {
            const size_t facePixels=mip.size()/18;
            for(size_t face=0;face<6;++face)for(size_t p=0;p<facePixels;++p)for(size_t c=0;c<3;++c)
                mip[(face*facePixels+p)*3+c]=.125f+.03125f*face+.00390625f*c;
        }
        auto& levels=environment->Specular;
        levels.Side=32;levels.EncodingVersion=2;levels.Mips.clear();
        for(unsigned side=32,level=0;side>=4;side/=2,++level) {
            auto& pixels=levels.Mips.emplace_back(size_t(side)*side*18);
            for(unsigned face=0;face<6;++face)for(size_t pixel=0;pixel<size_t(side)*side;++pixel)
                for(unsigned c=0;c<3;++c)pixels[(size_t(face)*side*side+pixel)*3+c]=.25f*(level+1)+.03125f*face+.00390625f*c;
        }
        for(auto& mip:environment->Irradiance.Mips)for(auto& value:mip)value=float(glm::pi<double>()*.25);
        frame.Environment=environment;frame.Presentation.Environment.Lighting=true;
        frame.Debug=SurfaceView::PrefilteredIBL;frame.Light.reset();
        for(unsigned face=0;face<6;++face) {
            const glm::vec3 directions[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
            const auto d=directions[face];const auto up=std::abs(d.y)>.9f?glm::vec3(0,0,1):glm::vec3(0,1,0);
            frame.Camera.Position=d*3.f;frame.Camera.ToCamera=d;
            frame.Camera.ViewProjection=glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f)*glm::lookAt(d*3.f,glm::vec3(0),up);
            for(float lod:{.135f,.25f,1.f,1.5f,2.f}) {
                material->Roughness=lod/3;
                auto result=render();
                for(unsigned c=0;c<3;++c) {
                    const float expected=.25f*(std::max(.045f,lod/3)*3+1)+.03125f*face+.00390625f*c;
                    if(std::abs(result->Color[pixel][c]-expected)>.0001f)throw std::runtime_error("Prepared face/fractional LOD oracle failed");
                }
            }
            material->Roughness=1;auto tail=render();
            for(unsigned c=0;c<3;++c)if(std::abs(tail->Color[pixel][c]-.25f)>.00001f)
                throw std::runtime_error("Roughness-1 irradiance reconstruction failed");
        }

        frame.Camera.Position={0,0,3};frame.Camera.ToCamera={0,0,1};
        frame.Camera.ViewProjection=glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f)*glm::lookAt(glm::vec3(0,0,3),glm::vec3(0),glm::vec3(0,1,0));
        frame.Debug=SurfaceView::PrefilteredIBL;material->Roughness=.5f;
        const glm::vec3 seams[]={{1,0,1},{-1,0,1},{0,1,1},{0,-1,1}};
        const float faceMean[]={2,2.5f,3,3.5f};
        for(size_t i=0;i<4;++i) {
            const auto r=glm::normalize(seams[i]);frame.Camera.ToCamera={-r.x,-r.y,r.z};
            auto seam=render();
            for(unsigned c=0;c<3;++c)if(std::abs(seam->Color[pixel][c]-(.625f+.03125f*faceMean[i]+.00390625f*c))>.0001f)
                throw std::runtime_error("Independent cube edge filtering oracle failed");
        }
        // GL 4.1 section 3.8.10 permits implementation-dependent fourth texels
        // at corners; only equal-value preservation is mandatory. A distinct
        // synthetic generation tests that contract without fitting driver weights.
        auto corner=CreateRef<PreparedEnvironment>(*environment);
        corner->Generation=environment->Generation==std::numeric_limits<uint64_t>::max()?1:environment->Generation+1;
        for(size_t level=0;level<corner->Specular.Mips.size();++level) {
            auto& pixels=corner->Specular.Mips[level];
            for(size_t p=0;p<pixels.size()/3;++p)for(size_t c=0;c<3;++c)
                pixels[p*3+c]=.25f*float(level+1)+.00390625f*float(c);
        }
        frame.Environment=corner;
        for(const auto direction : {glm::vec3(1,1,1),glm::vec3(1,-1,1),glm::vec3(-1,1,1),glm::vec3(-1,-1,1)}) {
            const auto r=glm::normalize(direction);frame.Camera.ToCamera={-r.x,-r.y,r.z};
            auto result=render();
            for(unsigned c=0;c<3;++c)if(std::abs(result->Color[pixel][c]-(.625f+.00390625f*c))>.0001f)
                throw std::runtime_error("Independent cube corner constant-preservation oracle failed");
        }
        frame.Environment=environment;
        frame.Camera.ToCamera={0,0,1};
        frame.Debug=SurfaceView::DiffuseIBL;material->Metallic=0;
        auto diffuse=render();
        const auto diffuseEnergy=ReferenceRuntimeTableEnergy(runtimeBRDF,glm::dvec3(.04),1,material->Roughness);
        for(unsigned c=0;c<3;++c)if(std::abs(diffuse->Color[pixel][c]-.25*diffuseEnergy.Residual*material->BaseColor[c])>.00001f)
            throw std::runtime_error("Complementary diffuse LUT oracle failed");
        double maxIBLIORError = 0;
        for (float ior : {0.f, 1.f, 1.33f, 1.76f, 2.42f}) {
            material->IndexOfRefraction = ior;
            const double f0 = ior == 0 ? 1 : std::pow((double(ior) - 1) / (double(ior) + 1), 2);
            const auto ab = ReferenceSampleRuntimeBRDF(runtimeBRDF, 1, material->Roughness);
            const auto energy = ReferenceRuntimeTableEnergy(runtimeBRDF, glm::dvec3(f0), 1,
                                                             material->Roughness);
            for (auto term : {SurfaceView::SpecularIBL, SurfaceView::DiffuseIBL}) {
                frame.Debug = term;
                const auto result = render();
                for (int c = 0; c < 3; ++c) {
                    const double radiance = .625 + .03125 * 4 + .00390625 * c;
                    const double wanted = term == SurfaceView::SpecularIBL
                        ? radiance * (f0 * ab.x + ab.y) + .25 * energy.C[c] * (1 - ab.x - ab.y)
                        : .25 * energy.Residual * material->BaseColor[c];
                    const double error = std::abs(result->Color[pixel][c] - wanted);
                    if (!std::isfinite(error) || error > .0001)
                        throw std::runtime_error("Native dielectric IOR colored IBL oracle failed");
                    maxIBLIORError = std::max(maxIBLIORError, error);
                }
            }
        }
        std::cout << "PASS: native dielectric IOR colored IBL FP64 oracle, max RGB error="
                  << maxIBLIORError << '\n';
        double maxSpecularIBL = 0;
        for (const auto& parameters : SpecularCases) for (float metal : {0.f,.45f,1.f})
        {
            material->Metallic = metal;
            const auto [f0, f90] = SetSpecularCase(*material, parameters);
            const auto ab = ReferenceSampleRuntimeBRDF(runtimeBRDF, 1, material->Roughness);
            const auto av = ReferenceAverageRuntimeBRDF(runtimeBRDF, material->Roughness);
            const auto energy = ReferenceMultiscatteringEnergy(f0, ab, av, f90);
            for (const auto term : {SurfaceView::SpecularIBL, SurfaceView::DiffuseIBL})
            {
                frame.Debug = term;
                const auto image = render();
                for (int c = 0; c < 3; ++c)
                {
                    const double radiance = .625 + .03125 * 4 + .00390625 * c;
                    const double expected = term == SurfaceView::SpecularIBL
                        ? radiance * (f0[c] * ab.x + f90 * ab.y) + .25 * energy.C[c] * (1 - ab.x - ab.y)
                        : .25 * energy.Residual * (1 - metal) * material->BaseColor[c];
                    const double error = std::abs(image->Color[pixel][c] - expected);
                    if (!std::isfinite(error) || error > .0001)
                        throw std::runtime_error("Native weighted dielectric colored IBL oracle failed");
                    maxSpecularIBL = std::max(maxSpecularIBL, error);
                }
            }
        }
        std::cout << "PASS: weighted dielectric colored global IBL, max RGB error=" << maxSpecularIBL << '\n';
        material->Metallic = 0;
        ResetSpecular(*material);
        frame.Presentation.Environment.Lighting = false;
        frame.ReflectionProbes = {{401, glm::vec3(0), glm::vec3(2), glm::vec3(0), glm::vec3(2),
                                   1, environment}};
        frame.Debug = SurfaceView::SpecularIBL;
        double maxProbeIORError = 0;
        for (float ior : {0.f, 1.f, 1.33f, 1.76f, 2.42f}) {
            material->IndexOfRefraction = ior;
            const double f0 = ior == 0 ? 1 : std::pow((double(ior) - 1) / (double(ior) + 1), 2);
            const auto ab = ReferenceSampleRuntimeBRDF(runtimeBRDF, 1, material->Roughness);
            const auto result = render();
            for (int c = 0; c < 3; ++c) {
                const double wanted = (.625 + .03125 * 4 + .00390625 * c) * (f0 * ab.x + ab.y);
                const double error = std::abs(result->Color[pixel][c] - wanted);
                if (!std::isfinite(error) || error > .0001)
                    throw std::runtime_error("Native dielectric IOR local reflection oracle failed");
                maxProbeIORError = std::max(maxProbeIORError, error);
            }
        }
        std::cout << "PASS: native dielectric IOR local IBL FP64 oracle, max RGB error="
                  << maxProbeIORError << '\n';
        double maxSpecularLocal = 0;
        for (const auto& parameters : SpecularCases)
        {
            const auto [f0, f90] = SetSpecularCase(*material, parameters);
            const auto ab = ReferenceSampleRuntimeBRDF(runtimeBRDF, 1, material->Roughness);
            const auto image = render();
            for (int c = 0; c < 3; ++c)
            {
                const double expected = (.625 + .03125 * 4 + .00390625 * c) * (f0[c] * ab.x + f90 * ab.y);
                const double error = std::abs(image->Color[pixel][c] - expected);
                if (!std::isfinite(error) || error > .0001)
                    throw std::runtime_error("Native weighted dielectric local probe oracle failed");
                maxSpecularLocal = std::max(maxSpecularLocal, error);
            }
        }
        std::cout << "PASS: weighted dielectric local IBL, max RGB error=" << maxSpecularLocal << '\n';
        ResetSpecular(*material);
        auto secondProbe = CreateRef<PreparedEnvironment>(*environment);
        secondProbe->Identity += "-independent-cosine";
        auto& secondCosine = secondProbe->Irradiance;
        secondCosine.Side = environment->Irradiance.Side == 4 ? 16 : 4;
        secondCosine.Mips.front().resize(size_t(secondCosine.Side) * secondCosine.Side * 18);
        const glm::vec3 secondRadiance(.6f, .3f, .9f);
        for (size_t i = 0; i < secondCosine.Mips.front().size(); ++i)
            secondCosine.Mips.front()[i] = secondRadiance[i % 3] * glm::pi<float>();
        auto secondVolume = frame.ReflectionProbes.front();
        secondVolume.Identity += 1;
        secondVolume.Environment = secondProbe;
        secondVolume.InfluenceHalfSize.z = 1;
        frame.ReflectionProbes.push_back(secondVolume);
        frame.Debug = SurfaceView::PrefilteredIBL;
        const float priorRoughness = material->Roughness;
        material->Roughness = 1;
        const glm::vec3 initialRadiance(.25f);
        for (bool swap : {false, true, false})
        {
            frame.ReflectionProbes[0].Environment = swap ? secondProbe : environment;
            frame.ReflectionProbes[1].Environment = swap ? environment : secondProbe;
            const auto capture = render();
            // The front cube face is at z=.5. The second probe's one-unit
            // blend interval yields weight .5 there, while the first is fully weighted.
            const glm::vec3 expectedCosine = swap
                ? (secondRadiance + .5f * initialRadiance) / 1.5f
                : (initialRadiance + .5f * secondRadiance) / 1.5f;
            if (glm::length(glm::vec3(capture->Color[pixel]) - expectedCosine) > 1e-5f)
                throw std::runtime_error("Independent local probe cosine resolutions or layer selection failed");
        }
        material->Roughness = priorRoughness;
        std::cout << "PASS: local probe cosine kernels at different resolutions and swapped slots\n";
        frame.ReflectionProbes.clear();
        frame.Presentation.Environment.Lighting = true;
        auto furnace = CreateRef<PreparedEnvironment>(*environment);
        furnace->Generation = corner->Generation == std::numeric_limits<uint64_t>::max() ? 1 : corner->Generation + 1;
        for (auto& mip : furnace->Specular.Mips) std::fill(mip.begin(), mip.end(), 1.f);
        for (auto& mip : furnace->Irradiance.Mips) std::fill(mip.begin(), mip.end(), glm::pi<float>());
        frame.Environment = furnace;
        const auto priorBase = material->BaseColor;
        material->BaseColor = glm::vec4(1);
        double maxFurnaceIORError = 0;
        for (float ior : {0.f, 1.f, 1.33f, 1.76f, 2.42f}) {
            material->IndexOfRefraction = ior;
            frame.Debug = SurfaceView::SpecularIBL;
            const auto specular = render();
            frame.Debug = SurfaceView::DiffuseIBL;
            const auto diffuse = render();
            for (int c = 0; c < 3; ++c) {
                const double error = std::abs(double(specular->Color[pixel][c]) + diffuse->Color[pixel][c] - 1);
                if (!std::isfinite(error) || error > .0001)
                    throw std::runtime_error("Native dielectric IOR white furnace failed");
                maxFurnaceIORError = std::max(maxFurnaceIORError, error);
            }
        }
        std::cout << "PASS: native dielectric IOR white furnace, max RGB error=" << maxFurnaceIORError << '\n';
        double maxSpecularFurnace = 0;
        for (const auto& parameters : SpecularCases)
        {
            const auto [f0, f90] = SetSpecularCase(*material, parameters);
            const auto ab = ReferenceSampleRuntimeBRDF(runtimeBRDF, 1, material->Roughness);
            const auto av = ReferenceAverageRuntimeBRDF(runtimeBRDF, material->Roughness);
            const auto energy = ReferenceMultiscatteringEnergy(f0, ab, av, f90);
            frame.Debug = SurfaceView::SpecularIBL;
            const auto specular = render();
            frame.Debug = SurfaceView::DiffuseIBL;
            const auto diffuse = render();
            for (int c = 0; c < 3; ++c)
            {
                const double actual = double(specular->Color[pixel][c]) + diffuse->Color[pixel][c];
                const double error = std::abs(actual - (energy.Reflected[c] + energy.Residual));
                if (!std::isfinite(error) || error > .0001 || actual > 1.0001 ||
                    (parameters.Weight == 0 && (std::abs(actual-1) > .0001 || specular->Color[pixel][c] != 0)))
                    throw std::runtime_error("Native weighted dielectric white furnace failed");
                maxSpecularFurnace = std::max(maxSpecularFurnace, error);
            }
        }
        std::cout << "PASS: weighted dielectric white furnace, max RGB error=" << maxSpecularFurnace << '\n';
        // A unit Lambertian substrate has a closed-form environment integral
        // after reciprocal coat attenuation. Its reflectance is independent
        // of the base roughness and DFG fit.
        ResetSpecular(*material);
        material->SpecularFactor = 0;
        material->ClearcoatFactor = .8f;
        double coatFurnaceError = 0, coatRadianceError = 0;
        for (float coatRoughness : {.19f,.46f,.69f})
        {
            material->ClearcoatRoughness = coatRoughness;
            const double weight = material->ClearcoatFactor;
            const auto avg = MultiscatteringAverage(coatRoughness);
            const double avgReflectance = ReferenceMultiscatteringEnergy(glm::dvec3(.04),avg,avg).Reflected.x;
            for (double mu : {.2,.6,1.})
            {
                frame.Camera.ToCamera = {float(std::sqrt(1-mu*mu)),0,float(mu)};
                const auto ab = MultiscatteringAlbedo(mu,coatRoughness);
                const double reflectance = ReferenceMultiscatteringEnergy(glm::dvec3(.04),ab,avg).Reflected.x;
                frame.Debug = SurfaceView::SpecularIBL;
                const auto coat = render();
                frame.Debug = SurfaceView::DiffuseIBL;
                const auto substrate = render();
                for (unsigned c=0; c<3; ++c)
                {
                    const double total = coat->Color[pixel][c]+substrate->Color[pixel][c];
                    const double error = std::abs(coat->Color[pixel][c]-weight*reflectance)+
                        std::abs(substrate->Color[pixel][c]-(1-weight*reflectance)*(1-weight*avgReflectance));
                    if (!std::isfinite(error) || error>.00025 || total>1.00001)
                        throw std::runtime_error("Clearcoat furnace energy or substrate attenuation differs");
                    coatFurnaceError = std::max(coatFurnaceError,error);
                }
            }
            frame.Camera.ToCamera = {0,0,1};
            frame.Debug = SurfaceView::SpecularIBL;
            for (bool local : {false,true})
            {
                frame.Environment = environment;
                frame.Presentation.Environment.Lighting = !local;
                if (local)
                    frame.ReflectionProbes = {{401,glm::vec3(0),glm::vec3(2),glm::vec3(0),glm::vec3(2),1,environment}};
                const auto image = render();
                const auto ab = MultiscatteringAlbedo(1,coatRoughness);
                const double multiple = (1-ab.x-ab.y) *
                    ReferenceMultiscatteringEnergy(glm::dvec3(.04),ab,avg).C.x;
                for (unsigned c=0; c<3; ++c)
                {
                    const double lod = 3*coatRoughness, level = std::floor(lod);
                    const double lower = .25*(1+level)+.03125*4+.00390625*c;
                    const double upper = level+1 == 3 ? .25 : lower+.25;
                    const double radiance = glm::mix(lower,upper,lod-level);
                    const double expected = weight*(radiance*(.04*ab.x+ab.y)+(local ? 0 : .25*multiple));
                    const double error = std::abs(image->Color[pixel][c]-expected);
                    if (!std::isfinite(error) || error > .00025)
                        throw std::runtime_error("Clearcoat lost its independent roughness or probe contribution");
                    coatRadianceError = std::max(coatRadianceError,error);
                }
                frame.ReflectionProbes.clear();
            }
            frame.Environment = furnace;
            frame.Presentation.Environment.Lighting = true;
        }
        material->ClearcoatFactor = material->ClearcoatRoughness = 0;
        std::cout << "PASS: clearcoat white furnace and colored global/local IBL, errors="
                  << coatFurnaceError << ',' << coatRadianceError << '\n';
        frame.Environment = environment;
        material->BaseColor = priorBase;
        ResetSpecular(*material);
        frame.Debug = SurfaceView::DiffuseIBL;
        material->Metallic=1;auto conductor=render();
        for(unsigned c=0;c<3;++c)if(std::abs(conductor->Color[pixel][c])>.000001f)
            throw std::runtime_error("Conductor diffuse must be zero");
        frame.Debug=SurfaceView::PrefilteredIBL;material->Roughness=.5f;
        frame.Presentation.Environment.Yaw=glm::half_pi<float>();
        auto yaw=render();
        for(unsigned c=0;c<3;++c)if(std::abs(yaw->Color[pixel][c]-(.25f*2.5f+.03125f+.00390625f*c))>.0001f)
            throw std::runtime_error("Inverse environment yaw orientation failed");

        frame.Debug=SurfaceView::DiffuseIBL;material->Metallic=0;frame.Presentation.Environment.Gain=2;
        auto gain=render();
        for(unsigned c=0;c<3;++c)if(std::abs(gain->Color[pixel][c]-.5*ReferenceRuntimeTableEnergy(runtimeBRDF,glm::dvec3(.04),1,material->Roughness).Residual*material->BaseColor[c])>.00001f)
            throw std::runtime_error("Environment linear gain failed");
        frame.Environment.reset();frame.Debug=SurfaceView::Shaded;frame.LinearLightingInspection=false;
        material->Model=MaterialModel::Unlit;
        spec.Attachments.Attachments[0].TextureFormat=metal?FramebufferTextureFormat::RGBA32F:FramebufferTextureFormat::RGBA16F;
        display=Framebuffer::Create(spec);
        for(float ev:{-2.f,0.f,2.f}) {
            frame.Presentation.Exposure.CompensationStops=ev;auto result=render();
            const auto expected=OracleNeutral(glm::dvec3(material->BaseColor)*double(std::exp2(ev)));
            for(unsigned c=0;c<3;++c)if(std::abs(result->Color[pixel][c]-expected[c])>.001)
                throw std::runtime_error("Mesh exposure/Neutral independent oracle failed");
            if(result->Entity[pixel]!=draw.Picking)throw std::runtime_error("Mesh presentation changed signed IDs");
        }
        frame.Meshes.clear();frame.Environment=environment;frame.Presentation.Exposure.CompensationStops=0;frame.Presentation.Environment.Gain=1;
        for(const auto yawFace : {glm::vec2(0,5),glm::vec2(glm::half_pi<float>(),0)}) {
            frame.Presentation.Environment.Yaw=yawFace.x;auto sky=render();
            glm::dvec3 radiance;
            for(unsigned c=0;c<3;++c)radiance[c]=.125+.03125*yawFace.y+.00390625*c;
            const auto expected=OracleNeutral(radiance);
            for(unsigned c=0;c<3;++c)if(std::abs(sky->Color[pixel][c]-expected[c])>.001)
                throw std::runtime_error("Independent sky orientation/yaw oracle failed");
            if(sky->Entity[pixel]!=-1 || sky->Depth[pixel]!=1)throw std::runtime_error("Sky wrote depth or IDs");
        }
        spec.Attachments.Attachments[0].TextureFormat=FramebufferTextureFormat::RGBA32F;

    }
    for (const std::string name : {"Direct-PerspectiveUnlit", "Direct-PerspectivePBR", "Direct-OrthographicPBR",
        "Direct-SurfaceConventions", "IBL-DirectOnly", "IBL-IBLOnly", "IBL-Combined", "IBL-Photo", "IBL-AxesYaw90", "IBLQuality-Constant", "IBLQuality-TinyEmitter", "IBLQuality-Photo"})
    {
        const auto path = projectRoot/("RenderingReference-" + name + ".hproj");
        if (!std::filesystem::exists(path)) throw std::runtime_error("Missing production 3D fixture: " + path.string());
        auto project = Project::LoadCandidate(path);
        auto requests = project->GetConfig().Rendering.value_or(RuntimeRendererRequests{});
        requests.TextureSlots = RenderCommand::GetSettings().TextureSlots; // Private candidate, identical four-slot policy.
        project->GetConfig().Rendering = requests;
        RuntimeSession session;
        session.Start(project, project->LoadScene(project->GetConfig().StartScene));
        session.Resize(spec.Width, spec.Height); session.ResizeFramebuffer(spec.Width, spec.Height);
        spec.Attachments.Attachments[0].TextureFormat = !metal && session.GetScene()->Presentation().SceneReferred ?
            FramebufferTextureFormat::RGBA16F : FramebufferTextureFormat::RGBA32F;
        display = Framebuffer::Create(spec);
        session.SetRenderTarget(display); session.SetInput({-1,-1}, false);
        SceneRenderView view;
        display->Bind();
        if (metal) display->Clear(session.GetScene()->Presentation().Background);
        else { RenderCommand::SetClearColor(session.GetScene()->Presentation().Background); RenderCommand::Clear(); }
        display->ClearAttachment(1, -1);
        session.GetScene()->OnUpdateRuntime(Timestep(0), &view, display);
        if (!session.GetScene()->RenderError().empty()) throw std::runtime_error(session.GetScene()->RenderError());
        save(name, capture(display));
        session.SetRenderTarget({});
        const auto scene = session.GetScene();
        auto cameraEntity = scene->GetPrimaryCameraEntity();
        if (!cameraEntity) throw std::runtime_error("3D fixture has no primary camera");
        const auto& camera = cameraEntity.GetComponent<CameraComponent>().Camera;
        const auto world = scene->GetWorldTransform(cameraEntity);
        const SceneCameraView cameraView{camera.GetProjection()*glm::inverse(world), glm::vec3(world[3]),
            glm::normalize(glm::vec3(world*glm::vec4(0,0,1,0))),
            camera.GetProjectionType()==SceneCamera::ProjectionType::Orthographic};
        auto frame = SceneRenderer::Collect(*scene, cameraView);
        frame.LinearLightingInspection = true;
        spec.Attachments.Attachments[0].TextureFormat = FramebufferTextureFormat::RGBA32F;
        display = Framebuffer::Create(spec);
        for (unsigned mode = unsigned(SurfaceView::Direct); mode <= unsigned(SurfaceView::NormalHorizon); ++mode) {
            frame.Debug = SurfaceView(mode);
            display->Bind();
            if (metal) display->Clear({0,0,0,1});
            else { RenderCommand::SetClearColor({0,0,0,1}); RenderCommand::Clear(); }
            display->ClearAttachment(1,-1);
            SceneRenderer::Render(frame, view, display, [] {}, [] {});
            save(name+"-linear-"+std::to_string(mode), capture(display));
        }
        if (name == "IBLQuality-Photo") for (const auto extent : {glm::uvec2(1280,720),glm::uvec2(1920,1080)}) {
            spec.Width=extent.x;spec.Height=extent.y;
            spec.Attachments.Attachments[0].TextureFormat=metal?FramebufferTextureFormat::RGBA32F:FramebufferTextureFormat::RGBA16F;
            display=Framebuffer::Create(spec);
            session.Resize(extent.x,extent.y);session.ResizeFramebuffer(extent.x,extent.y);session.SetRenderTarget(display);
            display->Bind();
            if(metal)display->Clear(scene->Presentation().Background);
            else {RenderCommand::SetClearColor(scene->Presentation().Background);RenderCommand::Clear();}
            display->ClearAttachment(1,-1);scene->OnUpdateRuntime(Timestep(0),&view,display);
            if(!scene->RenderError().empty())throw std::runtime_error(scene->RenderError());
            save(name+"-"+std::to_string(extent.x)+"x"+std::to_string(extent.y),capture(display));
            session.SetRenderTarget({});
        }
        session.Stop();
    }
    Renderer3D::Shutdown();
}
