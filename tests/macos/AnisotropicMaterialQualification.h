#pragma once
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include "../migration/MultiscatteringReference.h"
#include <glm/gtc/matrix_transform.hpp>
#include <fstream>
#include <functional>
#include <iostream>

namespace AnisotropicMaterialQualification
{
using namespace Hazel;

inline glm::dvec3 Stretched(glm::dvec3 v, glm::dvec2 alpha)
{
    return {alpha.x*v.x, alpha.y*v.y, v.z};
}

inline double SmithDenominator(glm::dvec2 alpha, glm::dvec3 view, glm::dvec3 light)
{
    return 2*(light.z*glm::length(Stretched(view,alpha)) + view.z*glm::length(Stretched(light,alpha)));
}

inline glm::dvec2 DirectionalAlbedo(glm::dvec2 alpha, glm::dvec3 view, unsigned order)
{
    // Independently integrate the full NDF. Solve the light horizon in each
    // azimuth first, then integrate a smooth interval with Gaussian nodes.
    // The production table instead samples a visible distribution.
    const auto nodes = IBLReferenceNodes(order);
    glm::dvec2 result(0);
    for (unsigned i=0; i<4*order; ++i)
    {
        const double phi = glm::two_pi<double>()*(i+.5)/(4*order);
        const glm::dvec2 axis = alpha*glm::dvec2(std::cos(phi),std::sin(phi));
        const double k = glm::dot(axis,axis), c = glm::dot(axis,glm::dvec2(view));
        const double discriminant = std::hypot(c,view.z*std::sqrt(k));
        const double edge = c<0 ? view.z/(discriminant-c) : (discriminant+c)/(view.z*k);
        const double cap = edge*edge/(1+edge*edge);
        for (const auto& node : nodes)
        {
            const double u = cap*node.x*(2-node.x);
            const auto half = glm::normalize(glm::dvec3(axis*std::sqrt(u/(1-u)),1));
            const double vh = glm::dot(view,half);
            const auto light = 2*vh*half-view;
            if (light.z <= 0)
                continue;
            const double fresnel = std::pow(1-std::clamp(vh,0.,1.),5);
            const double weight = (node.y*(2*cap)*(1-node.x)/(4*order)) *
                (4*vh*light.z/(half.z*SmithDenominator(alpha,view,light)));
            result += glm::dvec2(1-fresnel,fresnel)*weight;
        }
    }
    return result;
}

inline glm::dvec2 AverageAlbedo(glm::dvec2 alpha)
{
    glm::dvec2 sum(0);
    for (const auto& node : IBLReferenceNodes(20))
    {
        const double tangent = std::sqrt(1-node.x*node.x);
        for (unsigned a=0; a<16; ++a)
        {
            const double angle = (a+.5)*glm::half_pi<double>()/16;
            sum += DirectionalAlbedo(alpha,{tangent*std::cos(angle),tangent*std::sin(angle),node.x},48)
                * (2*node.x*node.y/16);
        }
    }
    return sum;
}

inline glm::dvec3 Direct(glm::dvec2 alpha, glm::dvec3 v, glm::dvec3 l, glm::dvec3 base, double metallic,
                         glm::dvec2 average, glm::dvec2 abv, glm::dvec2 abl)
{
    const auto half = glm::normalize(v+l);
    const glm::dvec3 scaled(half.x/alpha.x,half.y/alpha.y,half.z);
    const double denominator = glm::dot(scaled,scaled);
    const double pi = glm::pi<double>();
    const auto f0 = glm::mix(glm::dvec3(.04),base,metallic);
    const auto fresnel = glm::mix(f0,glm::dvec3(1),std::pow(1-glm::dot(v,half),5));
    const auto single = fresnel / (pi*alpha.x*alpha.y*denominator*denominator*SmithDenominator(alpha,v,l));
    const auto outgoing = ReferenceMultiscatteringEnergy(f0,abv,average);
    const auto incoming = ReferenceMultiscatteringEnergy(f0,abl,average);
    const double missing = (1-abv.x-abv.y)*(1-abl.x-abl.y);
    const auto multiple = outgoing.C*(missing/(pi*(1-average.x-average.y)));
    const auto diffuse = (1-metallic)*base*(outgoing.Residual*incoming.Residual/(pi*outgoing.AverageResidual));
    return (single+multiple+diffuse)*l.z;
}

inline void Run(const std::filesystem::path& output,
    const std::function<Ref<const FramebufferReadback>(const Ref<Framebuffer>&)>& capture)
{
    const auto root = output/"AnisotropyAssets";
    const auto reference = std::filesystem::absolute("examples/RenderingReference/Assets");
    const std::filesystem::path native = "Native/Direct_v1";
    std::filesystem::create_directories(root/native.parent_path());
    std::filesystem::copy(reference/native,root/native,
        std::filesystem::copy_options::recursive|std::filesystem::copy_options::overwrite_existing);
    auto source = CreateRef<ProjectAssets>(reference);
    const auto global = source->Environment("Reference/IBL_v1/Constant.henv").Accepted;
    if (!global)
        throw std::runtime_error("Missing constant furnace environment");
    // One linear texel. RG points near positive Y. B modulates strength
    // while the deliberately smaller alpha has no effect.
    const unsigned char tga[]{0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,32,40, 204,255,128,29};
    std::ofstream texture(root/"Direction.tga",std::ios::binary);
    texture.write(reinterpret_cast<const char*>(tga),sizeof(tga));
    texture.close();
    if (!texture)
        throw std::runtime_error("Cannot write linear anisotropy map");

    SceneSubmission frame;
    frame.Assets = CreateRef<ProjectAssets>(root);
    frame.CaptureRadiance = true;
    frame.Presentation.SceneReferred = true;
    frame.Camera.Orthographic = true;
    frame.Camera.Position = {0,0,3};
    frame.Camera.View = glm::lookAt(frame.Camera.Position,glm::vec3(0),glm::vec3(0,1,0));
    frame.Camera.Projection = glm::ortho(-1.f,1.f,-1.f,1.f,.1f,10.f);
    frame.Camera.ViewProjection = frame.Camera.Projection*frame.Camera.View;
    const auto mesh = frame.Assets->Mesh(native/"UnitCube.hmesh");
    if (!mesh.Accepted)
        throw std::runtime_error(mesh.Error);
    auto material = CreateRef<MaterialDefinition>();
    material->BaseColor = {.32f,.61f,.78f,1};
    material->Metallic = .42f;
    SubmittedMesh draw;
    draw.Geometry = mesh.Accepted;
    draw.Materials = {material};
    draw.Picking = 37;
    frame.Meshes = {draw};

    const bool metal = RendererAPI::GetAPI()==RendererAPI::API::Metal;
    FramebufferSpecification size;
    size.Width = 63;
    size.Height = 61;
    size.Attachments = {FramebufferTextureFormat::RGBA32F, FramebufferTextureFormat::RED_INTEGER,
        metal ? FramebufferTextureFormat::DEPTH32F : FramebufferTextureFormat::Depth};
    auto target = Framebuffer::Create(size);
    SceneRenderView view;
    auto render = [&] {
        target->Bind();
        if (metal)
            target->Clear(glm::vec4(0));
        else
        {
            RenderCommand::SetClearColor(glm::vec4(0));
            RenderCommand::Clear();
        }
        target->ClearAttachment(1,-1);
        SceneRenderer::Render(frame,view,target,[]{},[]{});
        const auto image = capture(target);
        if (!image || !image->Completed || !image->Error.empty())
            throw std::runtime_error("Anisotropic capture did not complete");
        const size_t center = size_t(image->Height/2)*image->Width+image->Width/2;
        if (image->Entity[center] != draw.Picking ||
            std::abs(image->Depth[center]-(2.5-.1)/9.9)>1e-6)
            throw std::runtime_error("Anisotropy changed picking or depth");
        return glm::dvec3(image->Color[center]);
    };
    auto expect = [](glm::dvec3 actual, glm::dvec3 expected, double bound, const char* label) {
        const auto delta = glm::abs(actual-expected);
        const double error = std::max({delta.x,delta.y,delta.z});
        if (!std::isfinite(error) || error>bound)
            throw std::runtime_error(std::string(label)+" exceeded error bound: "+std::to_string(error));
        return error;
    };

    double directError=0, reciprocalError=0, furnaceError=0, probeError=0;
    for (bool mapped : {false,true})
    {
        material->Roughness = mapped ? .41f : .56f;
        material->AnisotropyStrength = mapped ? .88f : .69f;
        material->AnisotropyRotation = mapped ? .37f : -.64f;
        if (mapped)
        {
            auto& map = material->Textures[unsigned(MaterialTexture::Anisotropy)];
            map.Image = "Direction.tga";
            map.Coordinates.Offset = {.25f,-.5f};
            map.Coordinates.Scale = {-2,3};
            map.Coordinates.Rotation = .25f;
        }
        const double rotation = double(material->AnisotropyRotation)+
            (mapped ? std::atan2(1.,2.*128/255-1.) : 0.);
        const glm::dvec3 tangent(std::cos(rotation),-std::sin(rotation),0), bitangent(-tangent.y,tangent.x,0);
        const auto inBasis = [&](glm::dvec3 d) {
            return glm::dvec3(glm::dot(tangent,d),glm::dot(bitangent,d),d.z);
        };
        const double strength = material->AnisotropyStrength*(mapped ? 204./255 : 1);
        const double ab = double(material->Roughness)*material->Roughness;
        const glm::dvec2 alpha(ab+(1-ab)*strength*strength,ab);
        const auto average = AverageAlbedo(alpha);

        frame.CaptureRadiance = false;
        frame.Environment.reset();
        frame.ReflectionProbes.clear();
        frame.Debug = SurfaceView::Direct;
        frame.LinearLightingInspection = true;
        const auto first = glm::normalize(glm::vec3(.28f,.36f,1.f));
        const auto second = glm::normalize(glm::vec3(-.5f,-.29f,.35f));
        const auto firstAB = DirectionalAlbedo(alpha,inBasis(first),128);
        const auto secondAB = DirectionalAlbedo(alpha,inBasis(second),128);
        glm::dvec3 forward(0);
        for (bool swap : {false,true})
        {
            const auto v = swap ? second : first, l = swap ? first : second;
            frame.Camera.ToCamera = v;
            frame.Light = SubmittedDirectional{l,glm::vec3(1)};
            const auto actual = render();
            const auto referenceColor = Direct(alpha,inBasis(v),inBasis(l),glm::dvec3(material->BaseColor),
                material->Metallic,average,swap ? secondAB : firstAB,swap ? firstAB : secondAB);
            directError = std::max(directError,expect(actual,referenceColor,.009,"Directional GGX"));
            if (swap)
                reciprocalError = std::max(reciprocalError,expect(actual/double(l.z),forward,3e-5,"Reciprocity"));
            else
                forward = actual/double(l.z);
        }

        auto materialBeforeFurnace = *material;
        material->Metallic = 0;
        material->BaseColor = glm::vec4(1);
        frame.Light.reset();
        frame.CaptureRadiance = true;
        frame.Environment = global;
        frame.Presentation.Environment.Lighting = true;
        frame.Presentation.Environment.Gain = 1;
        frame.Debug = SurfaceView::Shaded;
        frame.LinearLightingInspection = false;
        for (const auto& direction : {first,second,glm::normalize(glm::vec3(0,1,.06f))})
        {
            frame.Camera.ToCamera = direction;
            furnaceError = std::max(furnaceError,expect(render(),glm::dvec3(.25),.001,"Global white furnace"));
        }

        // Local-only single-scattering receives the same A/B reflectance.
        // Test the blend of overlapping probes and a different mip origin.
        frame.Environment.reset();
        frame.CaptureRadiance = false;
        auto halfResolutionProbe = CreateRef<PreparedEnvironment>(*global);
        halfResolutionProbe->Identity += "-half";
        halfResolutionProbe->Specular.Side /= 2;
        halfResolutionProbe->Specular.Mips.erase(halfResolutionProbe->Specular.Mips.begin());
        frame.ReflectionProbes = {
            {1,{0,0,0},{2,2,2},{0,0,0},{3,3,3},.5f,global},
            {2,{0,0,0},{2,2,2},{0,0,0},{3,3,3},.5f,halfResolutionProbe}};
        frame.Camera.ToCamera = first;
        frame.Debug = SurfaceView::SpecularIBL;
        frame.LinearLightingInspection = true;
        probeError = std::max(probeError,expect(render(),glm::dvec3(.25*(.04*firstAB.x+firstAB.y)),
                                               .0015,"Overlapping local probes"));
        *material = materialBeforeFurnace;
    }
    std::cout<<"PASS anisotropy FP64 direct and reciprocity, white furnace and overlapping probes; max errors "
             <<directError<<", "<<reciprocalError<<", "<<furnaceError<<", "<<probeError<<'\n';
}
}
