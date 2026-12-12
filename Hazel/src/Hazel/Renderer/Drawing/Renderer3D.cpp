#include "hzpch.h"
#include "Renderer3D.h"
#include "Renderer3DUniforms.h"
#include <algorithm>
#include <bitset>
#include <chrono>
#include <unordered_map>
#include <vector>
#include "Hazel/Assets/ProjectAssets.h"
#include "Hazel/Core/FileSystem.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include "Hazel/Renderer/Resources/EnvironmentResources.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "Hazel/Renderer/Resources/Shader.h"
#include "Hazel/Renderer/Resources/UniformBuffer.h"
#include "Platform/OpenGL/OpenGLShader.h"
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#endif
namespace Hazel
{
namespace
{
using namespace Renderer3DUniforms;
Ref<Shader> shader, skyShader, skyMotionShader, depthShader, motionShader, transmissionShader;
Ref<UniformBuffer> motionBuffer, shadowBuffer, spotShadowBuffer, pointShadowBuffer, opticalMaterialBuffer, volumeViewBuffer;
Ref<UniformBuffer> environmentBuffer, glLightingBuffer;
Ref<VertexArray> skyTriangle;
Ref<EnvironmentResources> emptyEnvironment;
Ref<LightingCubeArray> emptyLightingCosines, emptyLocalSpecular;
Ref<UniformBuffer> cameraBuffer, objectBuffer, materialBuffer, localLightBuffer;
Ref<Texture2D> white, anisotropicEnergy, sheenEnergy, combinedEnergy;

struct ForwardGLVariant
{
    Ref<OpenGLShader> Program;
    std::array<unsigned, ForwardMaterialTextureCount> Units{};
    unsigned Maps = 0;
};

constexpr unsigned ForwardClearcoat = 1u << ForwardMaterialTextureCount;
constexpr unsigned ForwardAnisotropy = ForwardClearcoat << 1;
constexpr unsigned ForwardDiffuseTransmission = ForwardAnisotropy << 1;
constexpr unsigned ForwardSheen = ForwardDiffuseTransmission << 1;
constexpr unsigned ForwardIridescence = ForwardSheen << 1;
constexpr unsigned ForwardMapMask = ForwardClearcoat - 1;
constexpr std::array<unsigned, 5> ForwardGLLightingUnits{6, 7, 8, 10, 13};
constexpr std::array<std::string_view, ForwardMaterialTextureCount> ForwardGLMapDefines{
    "HZ_BASE_BINDING", "HZ_METAL_ROUGH_BINDING", "HZ_NORMAL_BINDING", "HZ_OCCLUSION_BINDING",
    "HZ_EMISSIVE_BINDING", "HZ_SPECULAR_WEIGHT_BINDING", "HZ_SPECULAR_COLOR_BINDING",
    "HZ_CLEARCOAT_WEIGHT_BINDING", "HZ_CLEARCOAT_ROUGHNESS_BINDING", "HZ_CLEARCOAT_NORMAL_BINDING",
    "HZ_ANISOTROPY_BINDING", "HZ_DIFFUSE_TRANSMISSION_WEIGHT_BINDING", "HZ_DIFFUSE_TRANSMISSION_COLOR_BINDING",
    "HZ_SHEEN_COLOR_BINDING", "HZ_SHEEN_ROUGHNESS_BINDING",
    "HZ_IRIDESCENCE_WEIGHT_BINDING", "HZ_IRIDESCENCE_THICKNESS_BINDING"};
std::unordered_map<unsigned, ForwardGLVariant> forwardGLVariants;
std::unordered_map<unsigned, unsigned> forwardGLFallbackLayouts;

bool ForwardMapEnabled(const MaterialDefinition& material, unsigned role)
{
    if (role < PreClearcoatTextureCount)
        return true;
    if (role < PreAnisotropyTextureCount)
        return material.ClearcoatFactor > 0;
    if (role < PreDiffuseTransmissionTextureCount)
        return material.AnisotropyStrength > 0;
    if (role < PreSheenTextureCount)
        return material.DiffuseTransmissionFactor > 0;
    if (role < PreIridescenceTextureCount)
        return material.HasSheen();
    return material.IridescenceFactor > 0;
}

unsigned ForwardGLKey(const MaterialDefinition& material)
{
    unsigned key = (material.ClearcoatFactor > 0 ? ForwardClearcoat : 0) |
                   (material.AnisotropyStrength > 0 ? ForwardAnisotropy : 0) |
                   (material.DiffuseTransmissionFactor > 0 ? ForwardDiffuseTransmission : 0) |
                   (material.HasSheen() ? ForwardSheen : 0) |
                   (material.IridescenceFactor > 0 ? ForwardIridescence : 0);
    for (unsigned role = 0; role < ForwardMaterialTextureCount; ++role)
        if (ForwardMapEnabled(material, role) && !material.Textures[role].Image.empty())
            key |= 1u << role;
    return key;
}

const ForwardGLVariant& GetForwardGLVariant(unsigned key, const MaterialDefinition& material)
{
    const auto previousFallback = forwardGLFallbackLayouts.find(key);
    if (previousFallback != forwardGLFallbackLayouts.end())
        key = previousFallback->second;
    const auto cached = forwardGLVariants.find(key);
    if (cached != forwardGLVariants.end())
        return cached->second;

    const auto& caps = RenderCommand::GetCapabilities();
    const auto start = std::chrono::steady_clock::now();
    ForwardGLVariant variant;
    variant.Maps = key & ForwardMapMask;
    const auto requested = ForwardGLLightingUnits.size() + std::bitset<ForwardMaterialTextureCount>(variant.Maps).count();
    if (requested > caps.MaxTextureSlots)
    {
        constexpr unsigned diffuseMaps = ((1u << PreSheenTextureCount) - 1) ^
                                         ((1u << PreDiffuseTransmissionTextureCount) - 1);
        constexpr unsigned sheenMaps = ((1u << PreIridescenceTextureCount) - 1) ^
                                       ((1u << PreSheenTextureCount) - 1);
        constexpr unsigned filmMaps = ForwardMapMask ^ ((1u << PreIridescenceTextureCount) - 1);
        std::string omitted;
        for (const auto& [group, label] : {std::pair{diffuseMaps, "diffuse transmission"},
                                           std::pair{sheenMaps, "sheen"}, std::pair{filmMaps, "iridescence"}})
        {
            if (variant.Maps & group)
            {
                variant.Maps &= ~group;
                if (!omitted.empty())
                    omitted += ", ";
                omitted += label;
            }
            if (ForwardGLLightingUnits.size() + std::bitset<ForwardMaterialTextureCount>(variant.Maps).count() <=
                caps.MaxTextureSlots)
                break;
        }
        const unsigned requestedKey = key;
        key = (key & ~ForwardMapMask) | variant.Maps;
        if (requestedKey != key)
            forwardGLFallbackLayouts.emplace(requestedKey, key);
        HZ_CORE_WARN("OpenGL forward material '{}' (variant {}) needs {} fragment samplers (limit {}). "
            "Using untextured factors for: {}. Effective layout {}.",
            material.Name, requestedKey, requested, caps.MaxTextureSlots, omitted, key);
        if (const auto effective = forwardGLVariants.find(key); effective != forwardGLVariants.end())
            return effective->second;
    }
    std::string defines;
    const auto define = [&](std::string_view name, unsigned value) {
        defines += "#define ";
        defines += name;
        defines += ' ';
        defines += std::to_string(value);
        defines += '\n';
    };
    define("HZ_FORWARD_MAPS", variant.Maps);
    define("HZ_FORWARD_CLEARCOAT", (key & ForwardClearcoat) != 0);
    define("HZ_FORWARD_ANISOTROPY", (key & ForwardAnisotropy) != 0);
    define("HZ_FORWARD_DIFFUSE_TRANSMISSION", (key & ForwardDiffuseTransmission) != 0);
    define("HZ_FORWARD_SHEEN", (key & ForwardSheen) != 0);
    define("HZ_FORWARD_IRIDESCENCE", (key & ForwardIridescence) != 0);
    unsigned nextUnit = 0;
    unsigned required = unsigned(ForwardGLLightingUnits.size());
    for (unsigned role = 0; role < ForwardMaterialTextureCount; ++role)
    {
        if ((variant.Maps & (1u << role)) == 0)
            continue;
        while (std::find(ForwardGLLightingUnits.begin(), ForwardGLLightingUnits.end(), nextUnit) !=
               ForwardGLLightingUnits.end())
            ++nextUnit;
        variant.Units[role] = nextUnit++;
        define(ForwardGLMapDefines[role], variant.Units[role]);
        ++required;
    }
    if (required > caps.MaxTextureSlots || nextUnit > caps.MaxTextureBindings)
        throw std::runtime_error("OpenGL forward material '" + material.Name + "' (variant " +
            std::to_string(key) + ") requires " + std::to_string(required) +
            " fragment samplers. The device exposes " + std::to_string(caps.MaxTextureSlots) +
            " fragment and " + std::to_string(caps.MaxTextureBindings) + " combined units.");

    variant.Program = CreateRef<OpenGLShader>(
        Resources::Resolve("shaders/ForwardPBR.glsl").generic_u8string(), defines);
    if (variant.Program->GetProgramLoadingPath() == Shader::ProgramLoadingPath::GeneratedGLSL)
    {
        const auto active = variant.Program->GetActiveSamplerCount();
        if (active != required)
            throw std::runtime_error("OpenGL forward variant " + std::to_string(key) + " linked " +
                std::to_string(active) + " samplers for a " + std::to_string(required) + "-sampler layout.");
        if (!FileSystem::GetEnvironmentPath("HAZEL_FORWARD_VARIANT_REPORT").empty())
            HZ_CORE_INFO("OpenGL forward variant {}: {} active fragment samplers, {} ms",
                key, active, std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - start).count());
    }
    return forwardGLVariants.emplace(key, std::move(variant)).first->second;
}

void Retain(const std::shared_ptr<void>& resource)
{
#ifdef HZ_PLATFORM_MACOS
    if (RendererAPI::GetAPI() == RendererAPI::API::Metal)
        static_cast<MetalRendererAPI&>(RenderCommand::Backend()).RetainResource(resource);
#else
    (void)resource;
#endif
}
void EnsureResources()
{
    if (cameraBuffer)
        return;
    const auto &caps = RenderCommand::GetCapabilities();
    const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
    const unsigned textureUnits = metal ? ForwardMetalBindings::TextureCount : unsigned(ForwardGLLightingUnits.size());
    const unsigned uniformBindings = metal ? 8u : 9u;
    if (caps.MaxTextureSlots < textureUnits || (!metal && caps.MaxTextureBindings <= ForwardGLLightingUnits.back()) ||
        caps.MaxUniformBindings < uniformBindings ||
        caps.MaxUniformBlockBytes < sizeof(LocalLightData) || caps.MaxVertexAttributes < 6)
        throw std::runtime_error("PBR/IBL/CSM needs " + std::to_string(textureUnits) +
            " texture slots, six vertex attributes, " + std::to_string(uniformBindings) +
            " uniform bindings and a 15376-byte uniform block");
    auto candidate = metal ? Shader::Create(Resources::Resolve("shaders/ForwardPBR.glsl").generic_u8string()) : nullptr;
    auto c = UniformBuffer::Create(sizeof(ViewData), 2),
         o = UniformBuffer::Create(sizeof(ObjectData), 3),
         m = UniformBuffer::Create(sizeof(MaterialData), 4),
         locals = UniformBuffer::Create(sizeof(LocalLightData), 7);
    auto spec = TextureSpecification::FileDefaults();
    spec.Width = spec.Height = 1;
    spec.Format = ImageFormat::RGBA8;
    spec.Encoding = TextureEncoding::Linear;
    spec.GenerateMips = false;
    spec.MinFilter = TextureFilter::Linear;
    auto w = Texture2D::Create(spec);
    uint32_t pixel = 0xffffffff;
    w->SetData(&pixel, 4);
    auto sky = Shader::Create((Resources::Get().Root / "shaders/EnvironmentSky.glsl").generic_u8string());
    auto env = UniformBuffer::Create(sizeof(EnvironmentData), 6);
    auto glLighting = metal ? nullptr : UniformBuffer::Create(2 * sizeof(glm::vec4), 8);
    auto triangle = VertexArray::Create();
    uint32_t indices[] = {0, 1, 2};
    triangle->SetIndexBuffer(IndexBuffer::Create(indices, 3));
    PreparedEnvironment defaults;
    unsigned kind = 0;
    for (auto image : {&defaults.Background, &defaults.Irradiance, &defaults.Specular, &defaults.BRDF})
    {
        image->Kind = LightingImageKind(++kind);
        image->Side = 1;
        image->Mips = {std::vector<float>(image->Channels() * image->Faces(), 0)};
    }
    // EnvironmentResources supplies RuntimeBRDF_v2 even without an environment.
    auto complete = CreateRef<EnvironmentResources>(defaults);
    if (RendererAPI::GetAPI() == RendererAPI::API::OpenGL)
    {
        const LightingCubeArray::Images images{&defaults.Irradiance, nullptr, nullptr};
        emptyLightingCosines = CreateRef<LightingCubeArray>(images, LightingCubeArray::Describe(images, LightingImageKind::Irradiance));
        const LightingCubeArray::Images noProbes{&defaults.Specular, nullptr, nullptr};
        emptyLocalSpecular = CreateRef<LightingCubeArray>(noProbes, LightingCubeArray::Describe(noProbes, LightingImageKind::Specular));
    }
    skyShader = std::move(sky);
    environmentBuffer = std::move(env);
    glLightingBuffer = std::move(glLighting);
    skyTriangle = std::move(triangle);
    emptyEnvironment = std::move(complete);
    shader = std::move(candidate);
    cameraBuffer = std::move(c);
    objectBuffer = std::move(o);
    materialBuffer = std::move(m);
    white = std::move(w);
    localLightBuffer = std::move(locals);
}
} // namespace
void Renderer3D::Shutdown()
{
    emptyEnvironment.reset();
    emptyLightingCosines.reset();
    emptyLocalSpecular.reset();
    anisotropicEnergy.reset();
    sheenEnergy.reset();
    combinedEnergy.reset();
    skyTriangle.reset();
    environmentBuffer.reset();
    glLightingBuffer.reset();
    skyShader.reset();
    skyMotionShader.reset();
    white.reset();
    materialBuffer.reset();
    localLightBuffer.reset();
    spotShadowBuffer.reset();
    pointShadowBuffer.reset();
    objectBuffer.reset();
    cameraBuffer.reset();
    shader.reset();
    forwardGLFallbackLayouts.clear();
    forwardGLVariants.clear();
    depthShader.reset();
    motionShader.reset();
    motionBuffer.reset();
    shadowBuffer.reset();
    transmissionShader.reset();
    opticalMaterialBuffer.reset();
    volumeViewBuffer.reset();
}
void Renderer3D::Render(const SceneSubmission &frame, bool drawBackground, bool depthOnly, bool motionOnly,
                        const ViewReflectionProbes *probes, bool reflectionSurface, MaterialPass materialPass)
{
    auto raster = RenderCommand::GetRasterState();
    const bool resolvingTransmission = materialPass == MaterialPass::TransmissionResolve;
    const bool opticalLighting = materialPass == MaterialPass::Transmission;
    const bool alphaBlend = materialPass == MaterialPass::AlphaBlend;
    const bool fullMaterial = !depthOnly && !motionOnly && !resolvingTransmission;
    if (resolvingTransmission && !transmissionShader) {
        transmissionShader=Shader::Create((Resources::Get().Root / "shaders/TransmissionResolve.glsl").generic_u8string());
        opticalMaterialBuffer=UniformBuffer::Create(sizeof(OpticalMaterialData),4);
        volumeViewBuffer=UniformBuffer::Create(sizeof(VolumeViewData),6);
    }
    if(depthOnly && !depthShader)
        depthShader=Shader::Create((Resources::Get().Root / "shaders/DepthPBR.glsl").generic_u8string());
    if(motionOnly && !motionShader) {
        motionShader=Shader::Create((Resources::Get().Root / "shaders/MotionPBR.glsl").generic_u8string());
        motionBuffer=UniformBuffer::Create(80,5);
    }
    Ref<EnvironmentResources> lighting;
    unsigned globalCosineMip = 0;
    if (!frame.Meshes.empty() || frame.Environment) EnsureResources();
    if (motionOnly && frame.ReconstructionMotionJitterUV && frame.Environment &&
        frame.Presentation.Environment.Background && !frame.Camera.Orthographic) {
        if (!skyMotionShader) skyMotionShader = Shader::Create(Resources::Resolve("shaders/SkyMotion.glsl").generic_u8string());
        glm::mat4 ray(1);
        ray[3] = glm::vec4(-frame.Camera.Position, 0);
        MotionData skyMotion{frame.PreviousViewProjection * ray * glm::inverse(frame.Camera.ViewProjection),
            glm::vec4(0,0,*frame.ReconstructionMotionJitterUV)};
        motionBuffer->Bind();
        motionBuffer->SetData(&skyMotion,sizeof(skyMotion));
        auto skyState = raster;
        skyState.DepthTest = skyState.DepthWrite = skyState.Blend = false;
        skyState.Cull = CullFace::None;
        RenderCommand::SetRasterState(skyState);
        skyMotionShader->Bind();
        RenderCommand::DrawIndexed(skyTriangle,3);
        RenderCommand::SetRasterState(raster);
    }
    if (fullMaterial && (!frame.Meshes.empty() || frame.Environment))
    {
        lighting = frame.Environment ? frame.Assets->RealizeEnvironment(frame.Environment) : emptyEnvironment;
        Retain(lighting);
        const auto &instance = frame.Presentation.Environment;
        EnvironmentData env{glm::inverse(frame.Camera.ViewProjection),
            {std::cos(instance.Yaw), std::sin(instance.Yaw), frame.Environment ? instance.Gain : 0,
             frame.Environment ? float(frame.Environment->Specular.Mips.size() - 1) : 0},
            {frame.Environment && instance.Lighting ? 1.f : 0.f,
             !opticalLighting && !alphaBlend && RendererAPI::GetAPI()==RendererAPI::API::Metal && frame.Presentation.AmbientOcclusion.Enabled ? frame.Presentation.AmbientOcclusion.Strength : 0.f,
             !depthOnly && frame.Presentation.AmbientOcclusion.Enabled ? float(frame.AmbientOcclusionView) : 0.f, 0}};
        if (!frame.Meshes.empty())
        {
            const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
            static_assert(MaxReflectionProbes == 2, "Lighting bindings have two local cosine layers");
            Ref<LightingCubeArray> cosines, localSpecular;
            if (!metal) {
                const auto global = instance.Lighting ? frame.Environment : nullptr;
                const auto first = probes && (*probes)[0] ? frame.ReflectionProbes[0].Environment : nullptr;
                const auto second = probes && (*probes)[1] ? frame.ReflectionProbes[1].Environment : nullptr;
                cosines = global || first || second ?
                    frame.Assets->RealizeLightingCubes(LightingImageKind::Irradiance, {global, first, second}) : emptyLightingCosines;
                cosines->Texture->Bind(8);
                localSpecular = first || second ? frame.Assets->RealizeLightingCubes(
                    LightingImageKind::Specular, {first, second, nullptr}) : emptyLocalSpecular;
                localSpecular->Texture->Bind(13);
                globalCosineMip = cosines->Texels.Mips[0];
            }
            for (unsigned i = 0; i < MaxReflectionProbes; ++i)
            {
                const auto resource = probes ? (*probes)[i] : nullptr;
                if (resource)
                {
                    Retain(resource);
                    const auto &probe = frame.ReflectionProbes[i];
                    env.Probes[4 * i] = glm::vec4(probe.Position, probe.BlendDistance);
                    env.Probes[4 * i + 1] = glm::vec4(probe.InfluenceHalfSize, float(probe.Environment->Specular.Mips.size() - 1));
                    env.Probes[4 * i + 2] = glm::vec4(probe.ProjectionOffset,
                                                     metal ? 0 : float(cosines->Texels.Mips[i + 1]));
                    env.Probes[4 * i + 3] = glm::vec4(probe.ProjectionHalfSize, metal ? 0.f : float(localSpecular->Texels.Mips[i]));
                    env.Options.w += 1;
                }
                if (metal)
                {
                    (resource ? resource->Specular : emptyEnvironment->Specular)->Bind(13 + i);
                    (resource ? resource->Cosine : emptyEnvironment->Irradiance)->Bind(
                        i == 0 ? ForwardMetalBindings::ProbeCosine0 : 16u);
                }
            }
        }
        environmentBuffer->Bind();
        environmentBuffer->SetData(&env, sizeof(env));
        if (drawBackground && frame.Environment && instance.Background)
        {
            auto skyState = raster;
            skyState.DepthTest = false;
            skyState.DepthWrite = false;
            skyState.Blend = false;
            skyState.Cull = CullFace::None;
            skyState.PickingMask = glm::bvec4(false);
            RenderCommand::SetRasterState(skyState);
            lighting->Background->Bind(5);
            skyShader->Bind();
            skyShader->SetInt("u_Sky", 5);
            RenderCommand::DrawIndexed(skyTriangle, 3);
            RenderCommand::SetRasterState(raster);
        }
        if (lighting->Irradiance) lighting->Irradiance->Bind(5);
        lighting->Specular->Bind(6);
        lighting->BRDF->Bind(7);
    }
    if (!frame.Meshes.empty())
    {
        cameraBuffer->Bind();
        objectBuffer->Bind();
        (resolvingTransmission ? opticalMaterialBuffer : materialBuffer)->Bind();
        ViewData camera{frame.Camera.ViewProjection,
                        glm::vec4(frame.Camera.Position, frame.Camera.Orthographic ? 1 : 0),
                        glm::vec4(frame.Camera.ToCamera, int(frame.Debug) + (frame.LinearLightingInspection ? 16 : 0) +
                                  (reflectionSurface ? 32 : 0) + (opticalLighting ? 128 : 0)),
                        glm::vec4(frame.Light ? frame.Light->ToLight : glm::vec3(0, 0, 1), frame.PlanarClipHeight ? 1.f : 0.f),
                        glm::vec4(frame.Light ? frame.Light->Incident : glm::vec3(0), frame.PlanarClipHeight.value_or(0.f))};
        cameraBuffer->SetData(&camera, sizeof(camera));
        if (fullMaterial) {
            if(!shadowBuffer)shadowBuffer=UniformBuffer::Create(sizeof(DirectionalShadowData),5);
            if (RendererAPI::GetAPI() == RendererAPI::API::OpenGL && frame.Shadows.Range.z < .5f &&
                !frame.SpotShadows.LightIndices.x && !frame.PointShadows.Parameters.x) white->Bind(10);
            shadowBuffer->Bind();shadowBuffer->SetData(&frame.Shadows,sizeof(frame.Shadows));
            if (!spotShadowBuffer) spotShadowBuffer = UniformBuffer::Create(sizeof(SpotShadowData), 1);
            spotShadowBuffer->Bind();
            spotShadowBuffer->SetData(&frame.SpotShadows, sizeof(frame.SpotShadows));
            if (!pointShadowBuffer) pointShadowBuffer = UniformBuffer::Create(sizeof(PointShadowData), 0);
            pointShadowBuffer->Bind();
            pointShadowBuffer->SetData(&frame.PointShadows, sizeof(frame.PointShadows));
            if (frame.LocalLights.size() > MaxLocalLights)
                throw std::runtime_error("Submission exceeds 320 local lights; no lights were truncated");
            const auto uploadStart=std::chrono::steady_clock::now();
            LocalLightData locals;
            locals.Meta.x = float(frame.LocalLights.size());
            locals.Meta.y = float(frame.LocalLightingView);
            if(frame.LocalLightTileSize!=16 && frame.LocalLightTileSize!=32)throw std::runtime_error("Local light tile size requires 16 or 32");
            locals.Meta.z = !frame.LocalLightCulling?1.f:frame.ForceLocalLightCulling?-1.f:0.f;
            locals.Meta.w = float(frame.LocalLightTileSize);
            for (size_t i=0;i<frame.LocalLights.size();++i) {
                const auto &light=frame.LocalLights[i];
                LocalLight validation;validation.Range=light.Range;validation.Validate();
                for (int axis=0;axis<3;++axis)
                    if (!std::isfinite(light.Position[axis]) || !std::isfinite(light.Incident[axis]) ||
                        light.Incident[axis]<0 || light.Incident[axis]>1000)
                        throw std::runtime_error("Invalid submitted local light position/radiance");
                if (!std::isfinite(light.InnerCos) || !std::isfinite(light.OuterCos) ||
                    light.InnerCos>1 || light.OuterCos < -1 ||
                    (light.OuterCos!=-1 && (light.OuterCos<0 || light.InnerCos<=light.OuterCos ||
                    !std::isfinite(glm::length(light.Direction)) || std::abs(glm::length(light.Direction)-1)>1e-4f)))
                    throw std::runtime_error("Invalid submitted spotlight direction/cones");
                locals.Lights[i*3]=glm::vec4(light.Position,light.Range);
                locals.Lights[i*3+1]=glm::vec4(light.Incident,light.InnerCos);
                locals.Lights[i*3+2]=glm::vec4(light.Direction,light.OuterCos);
            }
            localLightBuffer->Bind();localLightBuffer->SetData(&locals,sizeof(locals));
#ifdef HZ_PLATFORM_MACOS
            if(RendererAPI::GetAPI()==RendererAPI::API::Metal)
                static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureLocalLights(opticalLighting || alphaBlend ? nullptr : frame.LocalMetrics);
#endif
            if(frame.LocalMetrics && !opticalLighting && !alphaBlend) {
                frame.LocalMetrics->CollectionMilliseconds=frame.LightCollectionMilliseconds;
                frame.LocalMetrics->UploadMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-uploadStart).count();
                frame.LocalMetrics->Count=unsigned(frame.LocalLights.size());frame.LocalMetrics->LightBytes=sizeof(locals);
            }
        }
        const bool metal = RendererAPI::GetAPI() == RendererAPI::API::Metal;
        const bool specializedGL = fullMaterial && !metal;
        auto activeShader=resolvingTransmission?transmissionShader:motionOnly?motionShader:depthOnly?depthShader:shader;
        if (activeShader)
            activeShader->Bind();
        constexpr auto& units = ForwardMetalBindings::MaterialTextureUnits;
        const unsigned roles = fullMaterial ? ForwardMaterialTextureCount : 1u;
        if (resolvingTransmission) {
            activeShader->SetInt("u_TransmissionMap", 0);
            activeShader->SetInt("u_OpticalBaseMap", 8);
            activeShader->SetInt("u_ThicknessMap", 10);
            activeShader->SetInt("u_VolumeEnvironment", 11);
            const auto& env=frame.Presentation.Environment;
            const bool hasEnvironment=frame.Environment && (env.Background || env.Lighting);
            lighting=hasEnvironment ? frame.Assets->RealizeEnvironment(frame.Environment) : emptyEnvironment;
            Retain(lighting);
            lighting->Specular->Bind(11);
            const VolumeViewData volumeView{
                glm::vec4(glm::vec3(frame.Presentation.Background),float(hasEnvironment)),
                {std::cos(env.Yaw),std::sin(env.Yaw),env.Gain,
                    hasEnvironment ? float(frame.Environment->Specular.Mips.size()-1) : 0.f}};
            volumeViewBuffer->Bind();
            volumeViewBuffer->SetData(&volumeView,sizeof(volumeView));
            if (!metal) {
                activeShader->SetInt("u_OpticalBackground",1);
                activeShader->SetInt("u_OpticalDepth",2);
                activeShader->SetInt("u_OpticalSurface",3);
                activeShader->SetInt("u_OpticalNormalRoughness",4);
                activeShader->SetInt("u_OpticalDiffuseThroughput",6);
                activeShader->SetInt("u_OpticalFrontDepth",7);
                activeShader->SetInt("u_OpticalFrontIdentity",9);
            }
        } else if (!fullMaterial) {
            activeShader->SetInt("u_Base", 0);
        }
        unsigned currentOptionalMaps = 0;
        const Texture2D* boundEnergy = nullptr;
        if(fullMaterial) {
            if (metal)
            {
                shader->SetInt("u_Specular", 6);
                shader->SetInt("u_BRDF", 7);
                shader->SetInt("u_Irradiance", 5);
                Retain(white);
                for (unsigned i = CoreMaterialTextureCount; i < ForwardMaterialTextureCount; ++i)
                    white->Bind(units[i]);
            }
            else
            {
                const auto &origins = frame.ShadowAtlasOrigins;
                const std::array<glm::vec4, 2> lightingData{
                    glm::vec4(glm::vec2(origins[0]), glm::vec2(origins[1])),
                    glm::vec4(glm::vec2(origins[2]), float(globalCosineMip), 0)};
                glLightingBuffer->Bind();
                glLightingBuffer->SetData(lightingData.data(), sizeof(lightingData));
            }
        }
        const auto matches = [materialPass,alphaBlend](const MaterialDefinition& material) {
            if (alphaBlend || material.Alpha == MaterialAlpha::Blend)
                return alphaBlend && material.Alpha == MaterialAlpha::Blend;
            return materialPass == MaterialPass::All ||
                (material.TransmissionFactor > 0) == (materialPass != MaterialPass::Opaque);
        };
        int opticalPrimitive=0;
        const ForwardGLVariant* glVariant = nullptr;
        unsigned lastGLKey = 0;
        auto renderMesh = [&](const SubmittedMesh& draw, size_t first, size_t end) {
            if (!alphaBlend && materialPass != MaterialPass::All &&
                std::none_of(draw.Materials.begin(),draw.Materials.end(),[&](const auto& m) { return matches(*m); }))
                return;
            Ref<MeshGeometry> geometry;
            if (!draw.Posed) geometry = frame.Assets->RealizeMesh(draw.Geometry);
            else if (draw.PosedBuffers) geometry = draw.PosedBuffers->Resolve(draw,motionOnly);
            else geometry = CreateRef<MeshGeometry>(*draw.Posed,motionOnly ? draw.PreviousPose.get() : nullptr,true);
            Retain(geometry);
            if(motionOnly) {
                const auto jitter = frame.ReconstructionMotionJitterUV.value_or(glm::vec2(0));
                MotionData motion{frame.PreviousViewProjection * draw.PreviousWorld,
                    glm::vec4((draw.PreviousValid ? 1.f : 0.f) + (draw.PreviousPose ? 2.f : 0.f), frame.ReconstructionMotionJitterUV ? 1.f : 0.f, jitter)};
                motionBuffer->Bind();motionBuffer->SetData(&motion,sizeof(motion));
            }
            ObjectData object{draw.World, draw.Normal, {draw.Picking, draw.Handedness, 0, 0}};
            objectBuffer->SetData(&object, sizeof(object));
            for (size_t i = first; i < end; ++i)
            {
                auto &material = *draw.Materials[i];
                if (!matches(material))
                    continue;
                unsigned glKey = 0;
                if (specializedGL)
                {
                    glKey = ForwardGLKey(material);
                    if (!glVariant || lastGLKey != glKey)
                    {
                        glVariant = &GetForwardGLVariant(glKey, material);
                        glVariant->Program->Bind();
                        lastGLKey = glKey;
                    }
                }
                if (opticalLighting || resolvingTransmission) {
                    object.Identity.z=++opticalPrimitive;
                    objectBuffer->SetData(&object,sizeof(object));
                }
                const auto &range = draw.GeometryForDraw().Primitives[i];
                auto state = RenderCommand::GetRasterState();
                state.DepthTest = true;
                state.DepthWrite = !alphaBlend;
                state.Compare = DepthCompare::Less;
                state.Blend = alphaBlend;
                state.Cull = material.DoubleSided && material.ThicknessFactor == 0 ? CullFace::None : CullFace::Back;
                state.Clockwise = (draw.Handedness < 0) != (!depthOnly && !motionOnly && frame.MirroredWinding);
                if (resolvingTransmission) {
                    const auto bindMap = [&](MaterialTexture slot, unsigned unit, glm::vec4& x, glm::vec4& y) {
                        const auto& image = material.Textures[unsigned(slot)];
                        auto texture = image.Image.empty() ? white :
                            frame.Assets->Texture(image.Image, MaterialTextureSpecification(slot, image));
                        Retain(texture);
                        texture->Bind(unit);
                        const auto& chart = image.Coordinates;
                        const auto uv = chart.LinearTransform();
                        x = {uv[0][0], uv[1][0], chart.Offset.x, float(chart.Set)};
                        y = {uv[0][1], uv[1][1], chart.Offset.y, 0};
                    };
                    OpticalMaterialData optical;
                    optical.Transmission = {material.TransmissionFactor, material.IndexOfRefraction,
                        material.Alpha == MaterialAlpha::Mask ? material.AlphaCutoff : -1.f, material.ThicknessFactor};
                    optical.Base = material.BaseColor;
                    optical.Attenuation = {material.AttenuationColor,
                        std::isfinite(material.AttenuationDistance) ? material.AttenuationDistance : 0.f};
                    optical.Dispersion = {material.Dispersion, MaterialDefinition::MaxIOR, 0, 0};
                    bindMap(MaterialTexture::Transmission, 0, optical.CoordinatesX, optical.CoordinatesY);
                    bindMap(MaterialTexture::BaseColor, 8, optical.BaseCoordinatesX, optical.BaseCoordinatesY);
                    bindMap(MaterialTexture::Thickness, 10, optical.ThicknessCoordinatesX, optical.ThicknessCoordinatesY);
                    opticalMaterialBuffer->SetData(&optical, sizeof(optical));
                    RenderCommand::SetRasterState(state);
                    RenderCommand::DrawIndexed(geometry->Vertices(), range.IndexCount, range.FirstIndex);
                    continue;
                }
                MaterialData values{material.BaseColor,
                                    glm::vec4(material.Emissive * material.EmissiveStrength, material.AlphaCutoff),
                                    {material.Metallic, material.Roughness, material.NormalScale,
                                     material.OcclusionStrength},
                                    {float(material.Model == MaterialModel::Unlit),
                                     alphaBlend ? -1.f : float(material.Alpha == MaterialAlpha::Mask), 0,
                                     float(material.DoubleSided)},
                                    {material.DielectricReflectance(), 0, 0, 0}};
                if (fullMaterial && material.HasSpecularFactors())
                {
                    values.Dielectric.w = 1;
                    values.Specular = {material.SpecularColorFactor, material.SpecularFactor};
                }
                if (fullMaterial)
                    values.Clearcoat = {material.ClearcoatFactor, material.ClearcoatRoughness,
                                        material.ClearcoatNormalScale, 0};
                if (fullMaterial)
                {
                    values.DiffuseTransmission = {material.DiffuseTransmissionColor, material.DiffuseTransmissionFactor};
                    values.Sheen = {material.SheenColor, material.SheenRoughness};
                    values.Iridescence = {material.IridescenceFactor, material.IridescenceIOR,
                                          material.IridescenceThicknessMinimum, material.IridescenceThicknessMaximum};
                    const bool anisotropic = material.AnisotropyStrength > 0;
                    if (anisotropic)
                        values.Anisotropy = {material.AnisotropyStrength, std::cos(material.AnisotropyRotation),
                                             std::sin(material.AnisotropyRotation), float((range.Attributes & MeshTangentUV1) != 0)};
                    const bool sheen = material.HasSheen();
                    auto& energy = anisotropic ? (sheen ? combinedEnergy : anisotropicEnergy) :
                                   (sheen ? sheenEnergy : lighting->BRDF);
                    if (!energy)
                        energy = CreateMaterialEnergyAtlas(anisotropic, sheen);
                    if (boundEnergy != energy.get())
                    {
                        energy->Bind(7);
                        boundEnergy = energy.get();
                    }
                }
                int maps = 0;
                const unsigned tangentSet = (range.Attributes & MeshTangentUV1) ? 1 : 0;
                for (unsigned role = 0; role < roles; ++role)
                {
                    auto &image = material.Textures[role];
                    if (specializedGL)
                    {
                        if ((glVariant->Maps & (1u << role)) == 0)
                            continue;
                    }
                    else if (role >= CoreMaterialTextureCount)
                    {
                        const unsigned map = 1u << role;
                        const bool enabled = ForwardMapEnabled(material, role);
                        if (image.Image.empty() || !enabled)
                        {
                            if ((currentOptionalMaps & map) != 0)
                                white->Bind(units[role]);
                            currentOptionalMaps &= ~map;
                            continue;
                        }
                        currentOptionalMaps |= map;
                    }
                    auto texture = white;
                    if (!image.Image.empty())
                    {
                        texture = frame.Assets->Texture(
                            image.Image,
                            MaterialTextureSpecification(MaterialTexture(role), image));
                        maps |= 1 << role;
                        const auto &uv = image.Coordinates;
                        if (!(uv == MaterialCoordinates{}))
                        {
                            const auto linear = uv.LinearTransform();
                            values.Coordinates[2 * role] = {linear[0][0], linear[1][0], uv.Offset.x,
                                                           float(uv.Set)};
                            values.Coordinates[2 * role + 1] = {linear[0][1], linear[1][1], uv.Offset.y, 1};
                            values.Dielectric.y = 1;
                        }
                        if (role == unsigned(MaterialTexture::Normal) || role == unsigned(MaterialTexture::ClearcoatNormal))
                        {
                            const float useDerivatives = float(uv.Set != tangentSet || uv.Rotation != 0 ||
                                                               uv.Scale.x <= 0 || uv.Scale.y <= 0);
                            if (role == unsigned(MaterialTexture::Normal))
                                values.Dielectric.z = useDerivatives;
                            else
                                values.Clearcoat.w = useDerivatives;
                        }
                    }
                    Retain(texture);
                    texture->Bind(specializedGL ? glVariant->Units[role] : units[role]);
                }
                values.Options.z = float(maps);
                materialBuffer->SetData(&values, sizeof(values));
                RenderCommand::SetRasterState(state);
                RenderCommand::DrawIndexed(geometry->Vertices(), range.IndexCount,
                                           range.FirstIndex);
            }
        };
        if (alphaBlend) {
            struct TransparentPrimitive {
                const SubmittedMesh* Draw;
                size_t Index;
                float Depth;
            };
            std::vector<TransparentPrimitive> order;
            for (const auto& draw : frame.Meshes)
                for (size_t i=0; i<draw.Materials.size(); ++i) {
                    if (!matches(*draw.Materials[i])) continue;
                    const auto& bounds=draw.GeometryForDraw().Primitives[i].Bounds;
                    const auto center=glm::vec3(draw.World*glm::vec4(bounds.Min*.5f+bounds.Max*.5f,1));
                    order.push_back({&draw,i,glm::dot(center-frame.Camera.Position,-frame.Camera.ToCamera)});
                }
            std::stable_sort(order.begin(),order.end(),[](const auto& a,const auto& b) { return a.Depth>b.Depth; });
            for (const auto& item : order)
                renderMesh(*item.Draw,item.Index,item.Index+1);
        } else {
            for (const auto& draw : frame.Meshes)
                renderMesh(draw,0,draw.GeometryForDraw().Primitives.size());
        }
    }
}
} // namespace Hazel
