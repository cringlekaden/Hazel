#include "MetalRendererAPI.h"
#include "Hazel/Renderer/Scene/RenderRevision.h"
#include "MetalFramebuffer.h"
#include "Hazel/Assets/ProjectAssets.h"
#include "MetalRenderer2DFrame.h"
#include "MetalDevice.h"
#include "MetalShader.h"
#include "MetalBuffer.h"
#include "MetalComputePipeline.h"
#include "Hazel/Core/Log.h"
#include "Hazel/Core/Resources.h"
#include "Hazel/Renderer/Drawing/MeshGeometry.h"
#include "Hazel/Renderer/Drawing/Renderer3DUniforms.h"
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <algorithm>
#include <cmath>
namespace Hazel {
MetalRendererAPI::MetalRendererAPI():m_Device(std::make_shared<MetalDevice>()) {
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    m_Caps.EditorRayQueries=m_Device->NativeDevice()->supportsRaytracing() &&
        m_Device->NativeDevice()->argumentBuffersSupport()==MTL::ArgumentBuffersTier2;
    m_Caps.Metal=true; m_Caps.Compute=true; m_Caps.TemporalAA=true;
    m_Caps.Features += ", full-resolution rigid-mesh HDR TAA, XeGTAO";
    m_Caps.LimitsSource="Metal 4 family guarantees capped by Hazel binding/attachment contracts; sample count queried on active device";
    m_Caps.ShaderLoading="Offline Metal libraries (required); no runtime developer shader compiler";
    m_Caps.TargetFormats="RGBA32F HDR / R32Sint ID / Depth32F; one sample, <=4096 per axis / <=8M pixels";
    for (uint32_t samples : {1u, 2u, 4u, 8u, 16u})
        if (m_Device->NativeDevice()->supportsTextureSampleCount(samples)) m_Caps.MaxSamples=samples;
    m_Caps.MaxColorSamples=m_Caps.MaxIntegerSamples=m_Caps.MaxDepthSamples=1;
    m_Caps.MaxUniformBindings=8; m_Caps.MaxUniformBlockBytes=16384; m_Caps.MaxVertexAttributes=16; m_Caps.MaxTextureBindings=32; m_Caps.MaxCubeSize=16384;
    m_Caps.MaxTextureSlots=32; m_Caps.MaxTextureSize=16384; m_Caps.MaxColorAttachments=2; m_Caps.MaxDrawBuffers=2; m_Caps.Vendor="Apple"; m_Caps.Device=m_Device->NativeDevice()->name()->utf8String(); m_Caps.Driver=std::string("Metal 4 / ")+NS::ProcessInfo::processInfo()->operatingSystemVersionString()->utf8String();
}
MetalRendererAPI::~MetalRendererAPI() { Shutdown(); }
bool MetalRendererAPI::EditorHost() const { return m_Device && m_Device->m_Editor; }
// A device pipeline outlives individual requests. No view, scene or
// drawable crosses onto this worker. Never wait for compilation in Edit.
const char* MetalRendererAPI::PrepareViewportQuery(bool mirror, bool soft) {
    if (!EditorHost() || !m_Caps.EditorRayQueries || m_Stopped || m_Device->Registry().Device()->Failed)
        return "Unsupported Metal device";
    const auto prepare=[&](size_t index, auto& pipeline, const char* path, const char* entry) -> const char* {
        auto& job=m_ViewportQueries[index];
        if (pipeline) return nullptr;
        if (job.Failed) return "Query shader unavailable";
        try {
            if (!job.Pending.valid()) {
                auto file=Resources::Resolve(path);
                job.Pending=std::async(std::launch::async,[device=m_Device,file,entry] {
                    return std::make_shared<MetalComputePipeline>(device,file,entry);
                });
            }
            if (job.Pending.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return "Preparing";
            pipeline=job.Pending.get();
            return nullptr;
        } catch (const std::exception& e) {
            job.Failed=true;
            HZ_CORE_WARN("Viewport ray shader unavailable: {}",e.what());
            return "Query shader unavailable";
        }
    };
    if (!soft)
        return mirror ? prepare(1,m_Mirror,"shaders/metal/Mirror256.metallib","inspectRays") :
                        prepare(0,m_Directional,"shaders/metal/Directional256.metallib","inspectRays");
    // Kick all three independent libraries before polling on the next frame.
    const char* query=mirror ? prepare(3,m_SolarMirror,"shaders/metal/SolarMirror256.metallib","inspectRays") :
                               prepare(2,m_Solar,"shaders/metal/SolarDirectional256.metallib","inspectRays");
    const char* history=prepare(4,m_SunTemporal,"shaders/metal/temporalSun.metallib","temporalSun");
    const char* resolve=mirror ? prepare(6,m_SunJoint,"shaders/metal/resolveMirrorSun.metallib","resolveMirrorSun") :
                                 prepare(5,m_SunResolve,"shaders/metal/resolveSun.metallib","resolveSun");
    return query ? query : history ? history : resolve;
}
void MetalRendererAPI::Init(const RendererSettings& settings) {
    m_Resolution=RendererPolicy::Resolve(settings,m_Caps);
}
// One device-thread request, without scene references or queued GPU work.
// A superseded task must finish before a fresh task can occupy this slot.
// Its result is discarded even if the request returns on the next frame.
bool MetalRendererAPI::MirrorResolveReady(bool requested, const ViewportRayFrame* frame) {
    if (!requested) {
        m_ResolveCancelled=true;
        m_ResolveFailed=false;
    }
    if (m_Stopped || !m_Device || m_Device->m_Stopped ||
        (m_Device->m_Editor && !(frame && frame->Request.Mirrors && m_Caps.EditorRayQueries)) ||
        m_Device->Registry().Device()->Failed) {
        m_ResolveCancelled=true;
        return false;
    }
    // No previously drawable frame to retain on initial load.
    if (!m_Device->m_Serial && !frame) return requested;
    if (!requested && !m_ResolveTask.valid()) return false;
    if (m_ResolveFailed) return false;
    try {
        constexpr auto key="ScreenReflections-32";
        std::unique_lock<std::mutex> lock(m_ShaderMutex,std::try_to_lock);
        if (!lock) return false;
        const bool cached=m_Shaders.find(key)!=m_Shaders.end();
        if (m_ResolveTask.valid()) {
            if (cached || m_ResolveRoot!=Resources::Get().Root) m_ResolveCancelled=true;
            if (m_ResolveTask.wait_for(std::chrono::seconds(0))!=std::future_status::ready)
                return requested && cached;
            if (m_ResolveCancelled) {
                m_ResolveTask={};
                if (!requested || cached) return requested && cached;
            } else {
                auto shader=std::static_pointer_cast<MetalShader>(m_ResolveTask.get());
                if (!shader || shader->Identity()!=MetalShaderArtifact::Digest(
                    ReadMetalShaderFile(m_ResolveRoot/"shaders/metal/ScreenReflections.hzmetal")))
                    throw std::runtime_error("Mirror resolve package changed while preparing");
                m_Shaders.emplace(key,std::move(shader));
                return true;
            }
        }
        if (!requested || cached) return requested && cached;
        m_ResolveCancelled=false;
        m_ResolveRoot=Resources::Get().Root;
        lock.unlock();
        m_ResolveTask=std::async(std::launch::async,
            [device=m_Device,root=m_ResolveRoot]() -> std::shared_ptr<Shader> {
                return std::make_shared<MetalShader>(device,"ScreenReflections",32,false,nullptr,
                    false,false,false,false,false,false,false,false,false,1,false,false,&root);
            });
    } catch (const std::exception& e) {
        m_ResolveFailed=true;
        HZ_CORE_WARN("Private reflection resolve unavailable: {}",e.what());
    }
    return false;
}
void MetalRendererAPI::Shutdown() {
    // The worker owns a read-only resource root and has no renderer locks.
    // Join before device teardown. No publication on this path.
    m_ResolveTask={};
    m_ViewportQueries={};
    std::lock_guard<std::mutex> lock(m_ShaderMutex);
    if(m_Stopped) return;
    m_Renderer2DFrame.reset(); m_Renderer2DScene=false;
    m_Device->Drain();
    m_Query.reset();
    m_Surface32.reset();
    m_Surface256.reset();
    m_Solar.reset(); m_SolarMirror.reset(); m_SunTemporal.reset(); m_SunResolve.reset(); m_SunJoint.reset();
    m_Directional.reset();
    m_Mirror.reset();
    m_DenoiserWorker={};
    m_GuidedPreparation={};
    m_Guided.reset();
    m_PathPreparation={};
    m_SkyWorker={};
    m_Sky.reset();
    m_Path.reset();
    m_LocalLightCull.reset();
    m_Shaders.clear(); m_Textures = {}; m_Uniforms = {}; m_BoundShader.clear();
    m_Stopped=true;
}
std::shared_ptr<Shader> MetalRendererAPI::LoadShader(const std::string& name, uint32_t slots, bool multisampleReflection) {
    MetalShaderArtifact::ValidateName(name, slots);
    std::lock_guard<std::mutex> lock(m_ShaderMutex);
    if(m_Stopped) throw std::logic_error("Cannot load Metal shaders after backend shutdown");
    const auto key=name+"-"+std::to_string(slots)+(multisampleReflection ? "/msaa4" : "");
    auto found=m_Shaders.find(key);
    if(found!=m_Shaders.end()) return found->second;
    auto shader=std::make_shared<MetalShader>(m_Device,name,slots,false,nullptr,false,false,multisampleReflection);
    m_Shaders.emplace(key,shader); // Publish only after library/pipeline/reflection validation.
    return shader;
}
MetalGraphMetrics MetalRendererAPI::GraphStats() const
{
    auto result = m_Device->GraphStats();
    const auto& registry = m_Device->Registry();
    const auto& stats = registry.Stats();
    result.Created = stats.Created;
    result.CreatedImages = stats.Images;
    result.LiveImages = registry.Device()->ImageBytes;
    result.Reused = stats.Reused;
    result.Uploaded = stats.Uploaded;
    result.Live = registry.Device()->LiveBytes;
    result.Peak = stats.PeakBytes;
    return result;
}
void MetalRendererAPI::EnableEditorReadbackForTesting() { m_Device->EnableEditorReadback(); }
std::shared_ptr<MetalEditorCapture> MetalRendererAPI::CaptureEditorFrameForTesting() { return m_Device->CaptureEditorFrame(); }
void MetalRendererAPI::PushState() { m_StateStack.push_back(m_Raster); }
void MetalRendererAPI::PopState() { if(m_StateStack.empty())throw std::logic_error("Metal raster state stack underflow"); m_Raster=m_StateStack.back(); m_StateStack.pop_back(); }
void MetalRendererAPI::SetPickingMask(glm::bvec4 mask) { m_Raster.PickingMask=mask; }
RasterState MetalRendererAPI::GetRasterState() const { return m_Raster; }
void MetalRendererAPI::SetRasterState(const RasterState& state) { m_Raster=state; }
void MetalRendererAPI::SetViewport(uint32_t x,uint32_t y,uint32_t width,uint32_t height) {
    if (auto frame=m_Renderer2DFrame.lock()) {
        if(frame->Attachments->Targets[0] || !width || !height || x>frame->Width || y>frame->Height ||
           width>frame->Width-x || height>frame->Height-y)
            throw std::logic_error("Metal color framebuffer viewport is fixed; depth-only viewports must fit their attachment extent");
    }
    m_Raster.Viewport={x,y,width,height};
}
void MetalRendererAPI::SetClearColor(const glm::vec4& color) {
    if (!m_Renderer2DFrame.expired()) throw std::logic_error("Use Framebuffer::Clear for an explicit Metal offscreen pass");
    m_Device->SetClear(color);
}
void MetalRendererAPI::Clear() {
    if (!m_Renderer2DFrame.expired()) throw std::logic_error("Use Framebuffer::Clear for an explicit Metal offscreen pass");
    // Explicit Metal 4 load-action clear occurs at presentation.
}
void MetalRendererAPI::RetainResource(std::shared_ptr<void> resource)
{
    auto frame = m_Renderer2DFrame.lock();
    if (!frame || !resource) throw std::logic_error("Resource retention requires a bound Metal frame");
    if (std::find(frame->ResourceOwners.begin(), frame->ResourceOwners.end(), resource) == frame->ResourceOwners.end())
        frame->ResourceOwners.push_back(std::move(resource));
}
void MetalRendererAPI::BindUniform(uint32_t binding, const std::shared_ptr<const std::vector<uint8_t>>& bytes)
{
    if (binding >= m_Uniforms.size() || m_Stopped) throw std::logic_error("Invalid Metal uniform binding");
    m_Uniforms[binding] = bytes;
}
void MetalRendererAPI::CaptureEnvironment(uint64_t generation, uint64_t neutral, const ViewReflectionProbes* probes,
                                           size_t rectangles, bool sky, bool transmission)
{
    auto frame=m_Renderer2DFrame.lock();
    if (!frame || !generation || !neutral || rectangles>MaxRectLights)
        throw std::invalid_argument("Missing lighting publication");
    auto& input=frame->Lighting;
    if (transmission) {
        if (input.Transmission && input.Transmission!=generation)
            throw std::invalid_argument("Mixed transmission environment");
        input.Transmission=generation;
        return;
    }
    std::array<uint64_t,MaxReflectionProbes> expected{};
    for (size_t i=0;probes && i<expected.size();++i)
        if (const auto& probe=(*probes)[i]) expected[i]=probe->Generation;
    if (input.Environment && (input.Environment!=generation || input.Probes!=expected ||
        input.Neutral!=neutral || input.Rectangles!=rectangles || sky))
        throw std::invalid_argument("Mixed forward lighting");
    input.Environment=generation;
    input.Probes=expected;
    input.Neutral=neutral;
    input.Rectangles=unsigned(rectangles);
    if (sky) input.Sky=frame->Draws.size();
}
void MetalRendererAPI::BindEnergy(const Texture2D& texture, bool anisotropy, bool sheen)
{
    auto frame=m_Renderer2DFrame.lock();
    if (!frame || !frame->Lighting.Environment) throw std::logic_error("No forward lighting");
    texture.Bind(7);
    auto& selected=frame->Lighting.Energy[unsigned(anisotropy)+2*unsigned(sheen)];
    if (selected && selected!=m_Textures[7]) throw std::invalid_argument("Replaced material energy atlas");
    selected=m_Textures[7];
}
void MetalRendererAPI::CaptureLocalLights(const std::shared_ptr<LocalLightingMetrics>& metrics)
{
    auto bytes=m_Uniforms[7].lock();
    if(!bytes || bytes->size()!=sizeof(Renderer3DUniforms::LocalLightData))
        throw std::logic_error("Missing local light uniform block");
    // UniformBuffer::SetData mutates its CPU allocation. Freeze it once per
    // submission, before another view or queued frame can overwrite that data.
    auto frame=m_Renderer2DFrame.lock();
    if (!frame || !frame->Lighting.Environment) throw std::logic_error("No forward lighting");
    frame->Lighting.Local=std::make_shared<const std::vector<uint8_t>>(*bytes);
    frame->Lighting.Metrics=metrics;
}
void MetalRendererAPI::BindTexture(uint32_t slot, std::shared_ptr<const MetalTextureVersion> texture)
{
    if (slot >= m_Textures.size() || !texture || m_Stopped) throw std::logic_error("Invalid Metal material texture binding");
    m_Textures[slot] = std::move(texture);
}
void MetalRendererAPI::BindShader(const std::string& name)
{
    if (m_Stopped) throw std::logic_error("Cannot bind Metal shader after backend shutdown");
    if (name != "ForwardPBR" && name != "DepthPBR" && name != "AmbientPBR" && name != "MotionPBR" && name != "SkyMotion" && name != "EnvironmentSky" &&
        name != "TransmissionResolve") throw std::logic_error("Metal indexed drawing does not support this shader");
    m_BoundShader = name;
}
void MetalRendererAPI::DrawIndexed(const Ref<VertexArray>& array, uint32_t count, uint32_t first)
{
    CaptureIndexed(array, count, first, nullptr, 0, nullptr, {});
}
void MetalRendererAPI::DrawScene(const SubmittedMesh& mesh, size_t primitive, const SceneSubmission& submission, const Ref<Texture2D>& white)
{
    const auto& range = mesh.Geometry->Geometry.Primitives.at(primitive);
    CaptureIndexed({}, range.IndexCount, range.FirstIndex, &mesh, primitive, &submission, white);
}
void MetalRendererAPI::CaptureIndexed(const Ref<VertexArray>& array, uint32_t count, uint32_t first,
                                      const SubmittedMesh* mesh, size_t primitive, const SceneSubmission* submission, const Ref<Texture2D>& white)
{
    auto frame = m_Renderer2DFrame.lock();
    if (m_Stopped || !frame || m_Renderer2DScene || m_BoundShader.empty() || (!array && !mesh))
        throw std::logic_error("Metal indexed draw requires a bound framebuffer and production shader");
    MetalRenderer2DDraw draw;
    if (!mesh) {
        if (m_BoundShader != "EnvironmentSky" && m_BoundShader != "SkyMotion")
            throw std::invalid_argument("Mesh pipeline requires a scene record");
        auto indices = std::dynamic_pointer_cast<MetalIndexBuffer>(array->GetIndexBuffer());
        if (!indices || first > indices->GetCount()) throw std::invalid_argument("Invalid native index range");
        if (!count) count = indices->GetCount() - first;
        if (!count || count > indices->GetCount() - first) throw std::invalid_argument("Native index range exceeds geometry");
        draw.MeshIndices = indices->Snapshot();
    }
    draw.IndexedMesh = true; draw.Count = count; draw.FirstIndex = first;
    draw.Raster = m_Raster;
    for (size_t i = 0; i < m_Uniforms.size(); ++i)
        if (i!=7) if (auto bytes = m_Uniforms[i].lock()) draw.Uniforms[i] = *bytes;
    if (m_BoundShader=="EnvironmentSky") {
        for (size_t i=0;i<draw.Uniforms.size();++i) if (i!=6) draw.Uniforms[i].clear();
        draw.Textures[5]=m_Textures[5];
    }
    // Mesh packets reserve slots 0..18 for logical roles. Environment inputs
    // follow them, independent of the native texture and sampler namespaces.
    if (m_BoundShader == "ForwardPBR") {
        size_t slot = MaterialTextureCount;
        for (auto unit : Renderer3DUniforms::ForwardMetalBindings::EnvironmentUnits)
            draw.Textures[slot++] = m_Textures[unit];
        auto bytes=frame->Lighting.Local;
        if (!bytes || bytes->size()!=sizeof(Renderer3DUniforms::LocalLightData))
            throw std::logic_error("Missing local light uniform block");
        for (auto &pass:frame->LocalLights) if(pass->Lights==bytes && pass->Viewport==draw.Raster.Viewport) draw.LocalLights=pass;
        if (!draw.LocalLights) {
            auto pass=std::make_shared<MetalLocalLightPass>();pass->Lights=bytes;pass->Camera=draw.Uniforms[2];pass->Viewport=draw.Raster.Viewport;pass->Timing=frame->Lighting.Metrics;
            float count;std::memcpy(&count,bytes->data(),sizeof(count));pass->Count=unsigned(count);
            float fullLoop;std::memcpy(&fullLoop,bytes->data()+8,sizeof(fullLoop));
            pass->Tiled=(pass->Count>8 || fullLoop<0) && fullLoop<.5f;
            float tileSize;std::memcpy(&tileSize,bytes->data()+12,sizeof(tileSize));pass->TileSize=unsigned(tileSize);
            if (pass->Tiled) {
                if (!m_LocalLightCull) m_LocalLightCull=std::make_shared<MetalComputePipeline>(m_Device,
                    Resources::Resolve("shaders/metal/LocalLightCull.metallib"),"cullLocalLights");
                pass->Pipeline=m_LocalLightCull;
            }
            if(bytes->size()>256ULL*1024*1024-frame->PacketBytes)
                throw std::runtime_error("Metal local light packet exceeds 256 MiB");
            draw.LocalLights=pass;frame->LocalLights.push_back(std::move(pass));
            frame->PacketBytes+=bytes->size();
        }
    }
    if(m_BoundShader=="DepthPBR" || m_BoundShader=="AmbientPBR") {
        for(size_t i=0;i<draw.Uniforms.size();++i)if(i<2 || i>4)draw.Uniforms[i].clear();
        for(size_t i=1;i<draw.Textures.size();++i)draw.Textures[i].reset();
    }
    if(m_BoundShader=="MotionPBR") {
        using namespace Renderer3DUniforms;
        if (draw.Uniforms[2].size() != sizeof(ViewData) || draw.Uniforms[3].size() != sizeof(ObjectData) ||
            draw.Uniforms[4].size() != sizeof(MaterialData) || draw.Uniforms[5].size() != sizeof(MotionData) ||
            !white)
            throw std::logic_error("MotionPBR requires captured view/object/material/motion and base map");
        for(size_t i=0;i<draw.Uniforms.size();++i)if(i<2 || i>5)draw.Uniforms[i].clear();
        for(size_t i=1;i<draw.Textures.size();++i)draw.Textures[i].reset();
    }
    if (m_BoundShader == "TransmissionResolve") {
        for (size_t i=0; i<draw.Uniforms.size(); ++i)
            if (i!=2 && i!=3 && i!=4 && i!=6) draw.Uniforms[i].clear();
        draw.Textures[MaterialTextureCount] = m_Textures[11];
    }
    if (m_BoundShader == "SkyMotion") {
        for (size_t i=0; i<draw.Uniforms.size(); ++i) if (i!=5) draw.Uniforms[i].clear();
        draw.Textures = {};
    }
    uint32_t state = draw.Raster.Blend ? 1 : 0;
    for (int i = 0; i < 4; ++i) {
        if (draw.Raster.ColorMask[i]) state |= 1u << (i + 1);
        if (draw.Raster.PickingMask[i]) state |= 1u << (i + 5);
    }
    bool clearcoat = false, anisotropy = false, diffuseTransmission = false, sheen = false, iridescence = false;
    if (m_BoundShader == "ForwardPBR") {
        using Renderer3DUniforms::MaterialData;
        auto& material = draw.Uniforms[4];
        if (material.size() != sizeof(MaterialData))
            throw std::logic_error("Missing forward material uniform block");
        float coatWeight = 0;
        std::memcpy(&coatWeight, material.data() + offsetof(MaterialData, Clearcoat), sizeof(coatWeight));
        clearcoat = coatWeight > 0;
        float anisotropyStrength = 0;
        std::memcpy(&anisotropyStrength, material.data() + offsetof(MaterialData, Anisotropy), sizeof(anisotropyStrength));
        anisotropy = anisotropyStrength > 0;
        float diffuseTransmissionFactor = 0;
        std::memcpy(&diffuseTransmissionFactor, material.data() + offsetof(MaterialData, DiffuseTransmission) +
                    3 * sizeof(float), sizeof(diffuseTransmissionFactor));
        diffuseTransmission = diffuseTransmissionFactor > 0;
        glm::vec4 sheenFactors;
        std::memcpy(&sheenFactors, material.data() + offsetof(MaterialData, Sheen), sizeof(sheenFactors));
        sheen = glm::vec3(sheenFactors) != glm::vec3(0);
        float filmWeight = 0;
        std::memcpy(&filmWeight, material.data() + offsetof(MaterialData, Iridescence), sizeof(filmWeight));
        iridescence = filmWeight > 0;
    }
    const bool reflectionSurface=bool(frame->Attachments->Targets[3]);
    bool opaqueCoverage = false;
    if (frame->OpaqueCoverageSpecialization && m_BoundShader == "ForwardPBR") {
        Renderer3DUniforms::ViewData view{};
        Renderer3DUniforms::MaterialData material{};
        if (draw.Uniforms[2].size() != sizeof(view) || draw.Uniforms[4].size() != sizeof(material))
            throw std::logic_error("Opaque visibility requires captured view and material constants");
        std::memcpy(&view, draw.Uniforms[2].data(), sizeof(view));
        std::memcpy(&material, draw.Uniforms[4].data(), sizeof(material));
        opaqueCoverage = view.LightDirection.w == 0.f && material.Options.y == 0.f;
    }
    const bool coverageRaster = !frame->Attachments->Targets[0] && bool(frame->Attachments->Targets[1]);
    const bool centerGuides = frame->RecordingMultisample && m_BoundShader == "ForwardPBR";
    // Specialize against the frozen per-view packet. The zero-light variant
    // excludes the rectangle integration loop and its register footprint.
    float rectCount = 0;
    if (draw.LocalLights)
        std::memcpy(&rectCount, draw.LocalLights->Lights->data() +
            offsetof(Renderer3DUniforms::LocalLightData, RectMeta), sizeof(rectCount));
    const bool rectangles = rectCount > 0;
    // This map belongs to one MetalDevice and driver lifetime. The package includes
    // the stream, formats and sample signature. State below selects the active masks.
    const auto key = m_BoundShader + (centerGuides ? "/center-guides" : "") + "/raster/" + std::to_string(state) + (reflectionSurface ? "/ssr" : "") + (clearcoat ? "/clearcoat" : "") +
        (anisotropy ? "/anisotropy" : "") + (diffuseTransmission ? "/diffuse-transmission" : "") + (sheen ? "/sheen" : "") + (iridescence ? "/iridescence" : "") +
        (opaqueCoverage ? "/opaque-coverage" : "") + (coverageRaster ? "/coverage-raster" : "") + (rectangles ? "/rectangles" : "");
    {
        std::lock_guard<std::mutex> lock(m_ShaderMutex);
        auto found = m_Shaders.find(key);
        if (found == m_Shaders.end())
        {
            static const bool reportVariants = std::getenv("HAZEL_FORWARD_VARIANT_REPORT") != nullptr;
            const bool report = reportVariants && m_BoundShader == "ForwardPBR";
            const auto start = report ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            auto pipeline = std::make_shared<MetalShader>(m_Device, m_BoundShader, 32, false, &draw.Raster,
                reflectionSurface, opaqueCoverage, false, coverageRaster, clearcoat, anisotropy,
                diffuseTransmission, sheen, iridescence, 1, centerGuides, rectangles);
            if (pipeline->Artifact().Direct())
            {
                const auto base = m_Shaders.find(m_BoundShader + "-32");
                if (base == m_Shaders.end() ||
                    std::static_pointer_cast<MetalShader>(base->second)->Identity() != pipeline->Identity())
                    throw std::runtime_error(m_BoundShader + " package changed during device lifetime");
            }
            found = m_Shaders.emplace(key, std::move(pipeline)).first;
            if (report)
                HZ_CORE_INFO("Metal forward variant {}: {} material roles, {} ms pipeline creation", key,
                    ForwardMaterialTextureCount,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        draw.Shader = std::static_pointer_cast<MetalShader>(found->second);
        if (frame->RecordingMultisample) {
            const auto msKey=key+"/opaque-msaa-"+std::to_string(frame->OpaqueSamples);
            auto variant=m_Shaders.find(msKey);
            if (variant==m_Shaders.end())
                variant=m_Shaders.emplace(msKey,std::make_shared<MetalShader>(m_Device,m_BoundShader,32,false,&draw.Raster,
                    false,opaqueCoverage,false,false,clearcoat,anisotropy,diffuseTransmission,sheen,iridescence,frame->OpaqueSamples,false,rectangles)).first;
            draw.MultisampleShader=std::static_pointer_cast<MetalShader>(variant->second);
        }
    }
    if (mesh) {
        if (!m_Device->m_Scene) m_Device->m_Scene = std::make_shared<MetalScene>(*m_Device, m_Device->m_GraphStats);
        const auto* revision = submission->Revision.get();
        m_Device->m_Scene->Capture(draw, *mesh, primitive, revision);
        const auto& material = *mesh->Materials.at(primitive);
        const auto* row = static_cast<const Renderer3DUniforms::SceneMaterial*>(draw.Scene.Material->Data());
        const auto mask = unsigned(row->Forward.Options.z);
        const auto fallback = std::static_pointer_cast<MetalTexture2D>(white)->Snapshot();
        const bool optical = m_BoundShader == "TransmissionResolve";
        draw.Scene.Roles = optical ? (1u | (1u << unsigned(MaterialTexture::Transmission)) |
                                            (1u << unsigned(MaterialTexture::Thickness))) :
                           draw.LocalLights ? (mask | ((1u << CoreMaterialTextureCount) - 1)) : 1u;
        for (unsigned i = 0; i < MaterialTextureCount; ++i) {
            if (!(draw.Scene.Roles & (1u << i))) continue;
            const auto& image = material.Textures[i];
            if (image.Image.empty()) {
                draw.Textures[i] = fallback;
                continue;
            }
            const auto spec = MaterialTextureSpecification(MaterialTexture(i), image);
            if (!revision) {
                // Standalone numerical submissions have no published revision.
                auto texture = submission->Assets->Texture(image.Image, spec);
                draw.Textures[i] = std::static_pointer_cast<MetalTexture2D>(texture)->Snapshot();
                continue;
            }
            const auto& asset = revision->Images.at(image.Image);
            if (submission->Assets != revision->Assets || asset.Handle.Epoch != revision->SceneIdentity ||
                !asset.Handle.Slot || asset.Handle.Slot != unsigned(row->Roles[i].x) ||
                !asset.Handle.Generation || asset.Handle.Generation > asset.Content ||
                asset.Content > revision->Serial || !asset.Value)
                throw std::invalid_argument("Stale material image handle");
            draw.Textures[i] = ResolveImage(asset.Value, spec);
        }
    }
    if (frame->Draws.size() >= 65536) throw std::runtime_error("Metal frame exceeds 65536 draws");
    uint64_t bytes = sizeof(draw);
    for (const auto& uniform : draw.Uniforms) bytes += uniform.size();
    if (bytes > 256ULL * 1024 * 1024 - frame->PacketBytes) throw std::runtime_error("Metal frame packet exceeds 256 MiB");
    frame->Draws.push_back(std::move(draw));
    frame->PacketBytes += bytes;
}
bool MetalRendererAPI::CaptureSlotAvailable() {
    m_Device->Poll();
    return !m_Device->m_Frames[m_Device->m_Next].Pending;
}
std::shared_ptr<MetalProofObserver> MetalRendererAPI::Observe() const { return m_Device->Observer(); }
void MetalRendererAPI::EnableTransferProof() { m_Device->EnableTransferProof(); }
void MetalRendererAPI::SkipNextDrawableForTesting() { m_Device->SkipNextDrawable(); }
void MetalRendererAPI::OverrideNextExtentForTesting(uint32_t w,uint32_t h) { m_Device->OverrideNextExtent(w,h); }
std::function<void()> MetalRendererAPI::GateQueueForTesting() { return m_Device->GateQueue(); }
void MetalRendererAPI::StartCapture(const std::filesystem::path& path) { m_Device->StartCapture(path); }
void MetalRendererAPI::StopCapture() { m_Device->StopCapture(); }
void MetalRendererAPI::FailNextStartupForTesting(MetalStartupFailure point) { MetalDevice::FailNextStartup(point); }
}
