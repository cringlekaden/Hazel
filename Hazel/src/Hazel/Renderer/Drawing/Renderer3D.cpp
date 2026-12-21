#include "hzpch.h"
#include "Renderer3D.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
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
#ifdef HZ_PLATFORM_MACOS
#include "Platform/macOS/Metal/MetalRendererAPI.h"
#endif
namespace Hazel
{
namespace
{
using namespace Renderer3DUniforms;
Ref<Shader> shader, skyShader, skyMotionShader, depthShader, ambientShader, motionShader, transmissionShader;
Ref<UniformBuffer> motionBuffer, shadowBuffer, spotShadowBuffer, pointShadowBuffer, volumeViewBuffer;
Ref<UniformBuffer> environmentBuffer;
Ref<VertexArray> skyTriangle;
Ref<EnvironmentResources> emptyEnvironment;
Ref<UniformBuffer> cameraBuffer, objectBuffer, materialBuffer, localLightBuffer;
Ref<Texture2D> white, anisotropicEnergy, sheenEnergy, combinedEnergy;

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
    constexpr unsigned textureUnits = ForwardMetalBindings::TextureCount;
    constexpr unsigned uniformBindings = 8;
    if (caps.MaxTextureSlots < textureUnits || caps.MaxUniformBindings < uniformBindings ||
        caps.MaxUniformBlockBytes < sizeof(LocalLightData) || caps.MaxVertexAttributes < 6)
        throw std::runtime_error("PBR/IBL/CSM needs " + std::to_string(textureUnits) +
            " texture slots, six vertex attributes, " + std::to_string(uniformBindings) +
            " uniform bindings and a " + std::to_string(sizeof(LocalLightData)) + "-byte uniform block");
    auto candidate = Shader::Create(Resources::Resolve("shaders/ForwardPBR.json").generic_u8string());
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
    skyShader = std::move(sky);
    environmentBuffer = std::move(env);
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
MaterialData Renderer3DUniforms::MaterialFactors(const MaterialDefinition& material, uint32_t attributes, bool alphaBlend)
{
    MaterialData values{material.BaseColor,
                        glm::vec4(material.Emissive * material.EmissiveStrength, material.AlphaCutoff),
                        {material.Metallic, material.Roughness, material.NormalScale,
                         material.OcclusionStrength},
                        {float(material.Model == MaterialModel::Unlit),
                         alphaBlend ? -1.f : float(material.Alpha == MaterialAlpha::Mask), 0,
                         float(material.DoubleSided)},
                        {material.DielectricReflectance(), 0, 0, 0}};
    if (material.HasSpecularFactors())
    {
        values.Dielectric.w = 1;
        values.Specular = {material.SpecularColorFactor, material.SpecularFactor};
    }
    values.Clearcoat = {material.ClearcoatFactor, material.ClearcoatRoughness,
                            material.ClearcoatNormalScale, 0};
    values.DiffuseTransmission = {material.DiffuseTransmissionColor, material.DiffuseTransmissionFactor};
    values.Sheen = {material.SheenColor, material.SheenRoughness};
    values.Iridescence = {material.IridescenceFactor, material.IridescenceIOR,
                          material.IridescenceThicknessMinimum, material.IridescenceThicknessMaximum};
    const bool anisotropic = material.AnisotropyStrength > 0;
    if (anisotropic)
        values.Anisotropy = {material.AnisotropyStrength, std::cos(material.AnisotropyRotation),
                             std::sin(material.AnisotropyRotation), float((attributes & MeshTangentUV1) != 0)};
    int maps = 0;
    const unsigned tangentSet = (attributes & MeshTangentUV1) ? 1 : 0;
    for (unsigned role = 0; role < ForwardMaterialTextureCount; ++role)
    {
        auto &image = material.Textures[role];
        if (!ForwardMapEnabled(material, role)) continue;
        if (!image.Image.empty())
        {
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
    }
    values.Options.z = float(maps);
    return values;
}
SceneMaterial Renderer3DUniforms::PackMaterial(const MaterialData& forward, const RenderMesh& mesh,
                                                   size_t primitive, const RenderRevision* root)
{
    SceneMaterial record{};
    record.Forward = forward;
    const auto& material = mesh.Materials.at(primitive);
    const auto& part = mesh.Geometry->Geometry.Primitives.at(primitive);
    const auto binding = mesh.Bindings.empty() ? AcceptedRecord{} : mesh.Bindings.at(primitive);
    record.Revision = {int(binding.Content),int(binding.Content>>32),int(material->Alpha),int(part.Attributes)};
    record.Transmission = {material->TransmissionFactor,material->IndexOfRefraction,material->ThicknessFactor,material->Dispersion};
    record.Attenuation = {material->AttenuationColor,material->AttenuationDistance};
    record.Emission = {material->Emissive,material->EmissiveStrength};
    for (unsigned i=0; i<MaterialTextureCount; ++i) {
        const auto& image = material->Textures[i];
        const auto& uv = image.Coordinates;
        const auto role = MaterialTexture(i);
        uint32_t slot = 0;
        if (root && !image.Image.empty()) {
            const auto found = root->Images.find(image.Image);
            if (found==root->Images.end())
                throw std::invalid_argument("Missing accepted material image "+image.Image.generic_u8string());
            slot = found->second.Handle.Slot;
        }
        const int sampler = int(image.Min) | int(image.Mag)<<4 | int(image.S)<<8 | int(image.T)<<12 |
                            int(MaterialTextureSpecification(role,image).GenerateMips)<<16;
        record.Roles[i] = {int(slot),sampler,int(MaterialTextureEncoding(role)),int(uv.Set)};
        // Dormant lobe maps are absent from the forward shader mask, but
        // their authored charts remain part of the accepted material.
        if (i < ForwardMaterialTextureCount && !image.Image.empty() &&
            !(int(forward.Options.z) & (1<<i)) && !(uv == MaterialCoordinates{})) {
            const auto linear = uv.LinearTransform();
            record.Forward.Coordinates[2*i] = {linear[0][0],linear[1][0],uv.Offset.x,float(uv.Set)};
            record.Forward.Coordinates[2*i+1] = {linear[0][1],linear[1][1],uv.Offset.y,1};
        }
        if (i >= ForwardMaterialTextureCount) {
            const auto linear = uv.LinearTransform();
            auto j = (i-ForwardMaterialTextureCount)*2;
            record.OpticalUV[j] = {linear[0][0],linear[1][0],uv.Offset.x,float(uv.Set)};
            record.OpticalUV[j+1] = {linear[0][1],linear[1][1],uv.Offset.y,float(!image.Image.empty())};
        }
    }
    return record;
}

void Renderer3D::Shutdown()
{
    emptyEnvironment.reset();
    anisotropicEnergy.reset();
    sheenEnergy.reset();
    combinedEnergy.reset();
    skyTriangle.reset();
    environmentBuffer.reset();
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
    depthShader.reset();
    ambientShader.reset();
    motionShader.reset();
    motionBuffer.reset();
    shadowBuffer.reset();
    transmissionShader.reset();
    volumeViewBuffer.reset();
}
void Renderer3D::Render(const SceneSubmission &frame, bool drawBackground, bool depthOnly, bool motionOnly,
                        const ViewReflectionProbes *probes, bool reflectionSurface, MaterialPass materialPass, glm::vec3 shadowOrigin)
{
    auto raster = RenderCommand::GetRasterState();
    const bool ambient = materialPass == MaterialPass::AmbientDepth;
    depthOnly = depthOnly || ambient;
    const bool resolvingTransmission = materialPass == MaterialPass::TransmissionResolve;
    const bool opticalLighting = materialPass == MaterialPass::Transmission;
    const bool alphaBlend = materialPass == MaterialPass::AlphaBlend;
    const bool fullMaterial = !depthOnly && !motionOnly && !resolvingTransmission;
    if (resolvingTransmission && !transmissionShader) {
        transmissionShader=Shader::Create((Resources::Get().Root / "shaders/TransmissionResolve.json").generic_u8string());
        volumeViewBuffer=UniformBuffer::Create(sizeof(VolumeViewData),6);
    }
    if (ambient && !ambientShader)
        ambientShader=Shader::Create((Resources::Get().Root / "shaders/AmbientPBR.json").generic_u8string());
    if(depthOnly && !ambient && !depthShader)
        depthShader=Shader::Create((Resources::Get().Root / "shaders/DepthPBR.json").generic_u8string());
    if(motionOnly && !motionShader) {
        motionShader=Shader::Create((Resources::Get().Root / "shaders/MotionPBR.json").generic_u8string());
        motionBuffer=UniformBuffer::Create(80,5);
    }
    Ref<EnvironmentResources> lighting;
    if (!frame.Meshes.empty() || frame.Environment) EnsureResources();
    if (motionOnly && frame.ReconstructionMotionJitterUV && frame.Environment &&
        frame.EnvironmentInstance().Background && !frame.Camera.Orthographic) {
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
        const auto &instance = frame.EnvironmentInstance();
#ifdef HZ_PLATFORM_MACOS
        if (RendererAPI::GetAPI()==RendererAPI::API::Metal)
            static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEnvironment(lighting->Generation,
                emptyEnvironment->Generation,probes,frame.RectLights.size(),drawBackground && frame.Environment && instance.Background,false);
#endif
        EnvironmentData env{glm::inverse(frame.Camera.ViewProjection),
            {std::cos(instance.Yaw), std::sin(instance.Yaw), frame.Environment ? instance.Gain : 0,
             frame.Environment ? float(frame.Environment->Specular.Mips.size() - 1) : 0},
            {frame.Environment && instance.Lighting ? 1.f : 0.f,
             !opticalLighting && !alphaBlend && RendererAPI::GetAPI()==RendererAPI::API::Metal && frame.Presentation.AmbientOcclusion.Enabled ? frame.Presentation.AmbientOcclusion.Strength : 0.f,
             !depthOnly && frame.Presentation.AmbientOcclusion.Enabled ? float(frame.AmbientOcclusionView) : 0.f, 0}};
        if (!frame.Meshes.empty())
        {
            static_assert(MaxReflectionProbes == 2, "Lighting bindings have two local cosine layers");
            for (unsigned i = 0; i < MaxReflectionProbes; ++i)
            {
                const auto resource = probes ? (*probes)[i] : nullptr;
                if (resource)
                {
                    Retain(resource);
                    const auto &probe = frame.ReflectionProbes[i];
                    if (!probe.Environment || !resource->Matches(*probe.Environment))
                        throw std::invalid_argument("Stale reflection probe pair");
                    env.Probes[4 * i] = glm::vec4(probe.Position, probe.BlendDistance);
                    env.Probes[4 * i + 1] = glm::vec4(probe.InfluenceHalfSize, float(probe.Environment->Specular.Mips.size() - 1));
                    env.Probes[4 * i + 2] = glm::vec4(probe.ProjectionOffset,
                                                     0.f);
                    env.Probes[4 * i + 3] = glm::vec4(probe.ProjectionHalfSize, 0.f);
                    env.Options.w += 1;
                }
                {
                    (resource ? resource->Specular : emptyEnvironment->Specular)->Bind(13 + i);
                    (resource ? resource->Cosine : emptyEnvironment->Irradiance)->Bind(
                        i == 0 ? ForwardMetalBindings::ProbeCosine0 : 16u);
                }
            }
        }
        // Private linear measurements can project an ordinary revision.
        // Actual probe and mirrored views are always transport-only.
        if (frame.Environment && frame.Environment->GeneratedSky && frame.Revision &&
            !frame.Revision->CaptureOnly && !frame.PlanarClipHeight) {
            frame.Revision->SolarView(env.SolarDisk,env.SolarBeam,env.AirSource);
            if (frame.Camera.Orthographic) env.AirSource.w=0;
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
    }
    if (!frame.Meshes.empty())
    {
        cameraBuffer->Bind();
        objectBuffer->Bind();
        materialBuffer->Bind();
        ViewData camera{frame.Camera.ViewProjection,
                        glm::vec4(frame.Camera.Position, frame.Camera.Orthographic ? 1 : 0),
                        glm::vec4(frame.Camera.ToCamera, int(frame.Debug) + (frame.LinearLightingInspection ? 16 : 0) +
                                  (reflectionSurface ? 32 : 0) + (opticalLighting ? 128 : 0)),
                        glm::vec4(frame.Light ? frame.Light->ToLight : glm::vec3(0, 0, 1), frame.PlanarClipHeight ? 1.f : 0.f),
                        glm::vec4(frame.Light ? frame.Light->Incident : glm::vec3(0), frame.PlanarClipHeight.value_or(0.f))};
        cameraBuffer->SetData(&camera, sizeof(camera));
        if (fullMaterial) {
            if(!shadowBuffer)shadowBuffer=UniformBuffer::Create(sizeof(DirectionalShadowData),5);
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
            if (frame.RectLights.size() > MaxRectLights)
                throw std::runtime_error("Too many submitted rectangle lights. Disable excess panels.");
            locals.RectMeta.x = float(frame.RectLights.size());
            static const bool audit = std::getenv("HAZEL_PAVILION_AUDIT") && std::getenv("HAZEL_METAL_TRACE");
            if (audit) {
                static thread_local int lastCount = -1;
                const int count = int(frame.RectLights.size());
                if (count != lastCount) {
                    std::printf("FORWARD_RECTANGLES active=%d\n", count);
                    lastCount = count;
                }
            }
            for (size_t i = 0; i < frame.RectLights.size(); ++i) {
                const auto& light = frame.RectLights[i];
                // Positive spherical winding as seen from the emitting side, including mirrors.
                const float sign = glm::dot(glm::cross(light.X, light.Y), light.Normal) > 0 ? -.5f : .5f;
                locals.RectLights[i*4] = glm::vec4(light.Position, light.Normal.x);
                locals.RectLights[i*4+1] = glm::vec4(sign * light.X, light.Normal.y);
                locals.RectLights[i*4+2] = glm::vec4(.5f * light.Y, light.Normal.z);
                locals.RectLights[i*4+3] = glm::vec4(light.Radiance, light.CastShadows ? 1.f : 0.f);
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
        auto activeShader=resolvingTransmission?transmissionShader:motionOnly?motionShader:ambient?ambientShader:depthOnly?depthShader:shader;
        if (activeShader)
            activeShader->Bind();
        if (resolvingTransmission) {
            const auto& env=frame.EnvironmentInstance();
            const bool hasEnvironment=frame.Environment && (env.Background || env.Lighting);
            lighting=hasEnvironment ? frame.Assets->RealizeEnvironment(frame.Environment) : emptyEnvironment;
            Retain(lighting);
#ifdef HZ_PLATFORM_MACOS
            if (RendererAPI::GetAPI()==RendererAPI::API::Metal)
                static_cast<MetalRendererAPI&>(RenderCommand::Backend()).CaptureEnvironment(lighting->Generation,
                    emptyEnvironment->Generation,nullptr,0,false,true);
#endif
            lighting->Specular->Bind(11);
            const VolumeViewData volumeView{
                glm::vec4(glm::vec3(frame.Presentation.Background),float(hasEnvironment)),
                {std::cos(env.Yaw),std::sin(env.Yaw),env.Gain,
                    hasEnvironment ? float(frame.Environment->Specular.Mips.size()-1) : 0.f}};
            volumeViewBuffer->Bind();
            volumeViewBuffer->SetData(&volumeView,sizeof(volumeView));
        }
        const Texture2D* boundEnergy = nullptr;
        const auto matches = [materialPass,alphaBlend](const MaterialDefinition& material) {
            if (alphaBlend || material.Alpha == MaterialAlpha::Blend)
                return alphaBlend && material.Alpha == MaterialAlpha::Blend;
            return materialPass == MaterialPass::All ||
                (material.TransmissionFactor > 0) == (materialPass != MaterialPass::Opaque && materialPass != MaterialPass::AmbientDepth);
        };
        int opticalPrimitive=0;
        auto renderMesh = [&](const SubmittedMesh& draw, size_t first, size_t end) {
            if (!alphaBlend && materialPass != MaterialPass::All &&
                std::none_of(draw.Materials.begin(),draw.Materials.end(),[&](const auto& m) { return matches(*m); }))
                return;
#ifndef HZ_PLATFORM_MACOS
            Ref<MeshGeometry> geometry;
            if (!draw.Posed) geometry = frame.Assets->RealizeMesh(draw.Geometry);
            else if (draw.PosedBuffers) geometry = draw.PosedBuffers->Resolve(draw,motionOnly);
            else geometry = CreateRef<MeshGeometry>(draw.GeometryForDraw(),motionOnly ? draw.PriorGeometry() : nullptr,true);
            Retain(geometry);
#endif
            auto submit = [&](size_t primitive) {
#ifdef HZ_PLATFORM_MACOS
                static_cast<MetalRendererAPI&>(RenderCommand::Backend()).DrawScene(draw, primitive, frame, white);
                RenderCommand::RecordDrawSubmission();
#else
                const auto &part = draw.Geometry->Geometry.Primitives.at(primitive);
                RenderCommand::DrawIndexed(geometry->Vertices(), part.IndexCount, part.FirstIndex);
#endif
            };
            if(motionOnly) {
                const auto jitter = frame.ReconstructionMotionJitterUV.value_or(glm::vec2(0));
                MotionData motion{frame.PreviousViewProjection * draw.PreviousWorld,
                    glm::vec4((draw.PreviousValid ? 1.f : 0.f) + (draw.PreviousPose ? 2.f : 0.f), frame.ReconstructionMotionJitterUV ? 1.f : 0.f, jitter)};
                motionBuffer->Bind();motionBuffer->SetData(&motion,sizeof(motion));
            }
            ObjectData object{draw.World, draw.Normal, {draw.Picking, draw.Handedness, 0, 0}};
            if (motionOnly && frame.ReconstructionMotionJitterUV && frame.ReconstructionMotionJitterUV->x==23 &&
                frame.ReconstructionMotionJitterUV->y<=28) {
                const auto& revision=*frame.Revision;
                auto index=revision.Slots.at(draw.Instance.Slot);
                object.Identity.w=1;
                for(size_t k=0;k<index;++k) object.Identity.w+=int(revision.Instances[k]->Draw.Materials.size());
            }
            // Keep the published transform canonical. Only the shadow vertex
            // shader consumes light-relative positions for a local atlas.
            if (depthOnly && !ambient) object.Model[3] -= glm::vec4(shadowOrigin, 0);
            objectBuffer->SetData(&object, sizeof(object));
            for (size_t i = first; i < end; ++i)
            {
                auto &material = *draw.Materials[i];
                if (!matches(material))
                    continue;
                if (opticalLighting || resolvingTransmission) {
                    object.Identity.z=++opticalPrimitive;
                    objectBuffer->SetData(&object,sizeof(object));
                }
                const auto &range = draw.Geometry->Geometry.Primitives[i];
                auto state = RenderCommand::GetRasterState();
                state.DepthTest = true;
                state.DepthWrite = !alphaBlend;
                state.Compare = DepthCompare::Less;
                state.Blend = alphaBlend;
                state.Cull = material.DoubleSided && material.ThicknessFactor == 0 ? CullFace::None : CullFace::Back;
                state.Clockwise = (draw.Handedness < 0) != ((!depthOnly || ambient) && !motionOnly && frame.MirroredWinding);
                const auto values = MaterialFactors(material,range.Attributes,alphaBlend);
                const bool anisotropic = material.AnisotropyStrength > 0;
                if (fullMaterial)
                {
                    const bool sheen = material.HasSheen();
                    auto& energy = anisotropic ? (sheen ? combinedEnergy : anisotropicEnergy) :
                                   (sheen ? sheenEnergy : lighting->BRDF);
                    if (!energy)
                        energy = CreateMaterialEnergyAtlas(anisotropic, sheen);
                    if (boundEnergy != energy.get())
                    {
#ifdef HZ_PLATFORM_MACOS
                        static_cast<MetalRendererAPI&>(RenderCommand::Backend()).BindEnergy(*energy,anisotropic,sheen);
#else
                        energy->Bind(7);
#endif
                        boundEnergy = energy.get();
                    }
                }
                materialBuffer->SetData(&values, sizeof(values));
                RenderCommand::SetRasterState(state);
                submit(i);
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
                    const auto& bounds=draw.Posed ? draw.Posed->Sections.at(i) : draw.Geometry->Geometry.Primitives[i].Bounds;
                    const auto center=glm::vec3(draw.World*glm::vec4(bounds.Min*.5f+bounds.Max*.5f,1));
                    order.push_back({&draw,i,glm::dot(center-frame.Camera.Position,-frame.Camera.ToCamera)});
                }
            std::stable_sort(order.begin(),order.end(),[](const auto& a,const auto& b) { return a.Depth>b.Depth; });
            for (const auto& item : order)
                renderMesh(*item.Draw,item.Index,item.Index+1);
        } else {
            for (const auto& draw : frame.Meshes)
                renderMesh(draw,0,draw.Geometry->Geometry.Primitives.size());
        }
    }
}
} // namespace Hazel
