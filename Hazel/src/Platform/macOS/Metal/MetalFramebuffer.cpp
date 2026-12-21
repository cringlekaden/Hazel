#include "MetalFramebuffer.h"
#include "Hazel/Renderer/Scene/PathTrace.h"
#include "Hazel/Renderer/Drawing/Renderer3D.h"
#include "MetalSpatialScaler.h"
#include "MetalFXTemporal.h"
#include "Hazel/Renderer/Scene/PresentationResolution.h"
#include "MetalRendererAPI.h"
#include "MetalDevice.h"
#include "MetalRenderer2DFrame.h"
#include "MetalShader.h"
#include "MetalComputePipeline.h"
#include "MetalAmbientOcclusion.h"
#include "Hazel/Renderer/Scene/Bloom.h"
#include "MetalExposureMeter.h"
#include "Hazel/Renderer/RenderCommand.h"
#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace Hazel {
namespace {
void Check(bool value, const char* message) { if (!value) throw std::logic_error(message); }
}
void MetalFramebuffer::Validate(const FramebufferSpecification& specification)
{
    const auto& attachments = specification.Attachments.Attachments;
    const bool defocusLayers = specification.Scratch == FramebufferSpecification::CameraScratch::Defocus &&
        attachments.size() == 2 && attachments[0].TextureFormat == FramebufferTextureFormat::RGBA32F &&
        attachments[1].TextureFormat == FramebufferTextureFormat::RGBA32F;
    const bool depthOnly=attachments.size()==1 && attachments[0].TextureFormat==FramebufferTextureFormat::DEPTH32F;
    const bool ambient = attachments.size() == 3 &&
        attachments[0].TextureFormat == FramebufferTextureFormat::RGB10A2Unorm &&
        attachments[1].TextureFormat == FramebufferTextureFormat::None &&
        attachments[2].TextureFormat == FramebufferTextureFormat::DEPTH32F;
    const bool coverageRaster = attachments.size() == 3 &&
        attachments[0].TextureFormat == FramebufferTextureFormat::None &&
        attachments[1].TextureFormat == FramebufferTextureFormat::RED_INTEGER &&
        attachments[2].TextureFormat == FramebufferTextureFormat::DEPTH32F;
    const bool reflectionSurface=attachments.size()==6 &&
        attachments[3].TextureFormat==FramebufferTextureFormat::RGBA16F &&
        attachments[4].TextureFormat==FramebufferTextureFormat::RGBA16F &&
        attachments[5].TextureFormat==FramebufferTextureFormat::RGBA32F;
    Check(specification.Width && specification.Height && specification.Width <= 4096 && specification.Height <= 4096 && uint64_t(specification.Width) * specification.Height <= (depthOnly?16777216u:8388608u) &&
        specification.Samples == 1 && !specification.SwapChainTarget && (ambient || coverageRaster || defocusLayers || (attachments.size() == 1 && (attachments[0].TextureFormat == FramebufferTextureFormat::RGBA8 || attachments[0].TextureFormat == FramebufferTextureFormat::RGBA32F || attachments[0].TextureFormat == FramebufferTextureFormat::RGBA16F || attachments[0].TextureFormat == FramebufferTextureFormat::DEPTH32F)) || ((attachments.size() == 3 || reflectionSurface) &&
        attachments[0].TextureFormat == FramebufferTextureFormat::RGBA32F &&
        attachments[1].TextureFormat == FramebufferTextureFormat::RED_INTEGER &&
        attachments[2].TextureFormat == FramebufferTextureFormat::DEPTH32F)),
        "Metal framebuffer requires 1..4096 extent / at most 8M color or 16M depth-only pixels, one sample, ordered RGBA32F/R32Sint/Depth32F, optional reflection surface data, depth-only or RGB10A2/Depth32F preparation, two RGBA32F defocus layers, RGBA16F bloom or RGBA8 output and no swapchain target");
}
MetalFramebuffer::MetalFramebuffer(std::shared_ptr<MetalDevice> device, const FramebufferSpecification& specification)
    : m_Device(std::move(device)), m_Specification(specification)
{
    Validate(specification);
    Check(bool(m_Device), "Metal framebuffer requires its renderer device");
    m_Attachments = Allocate(specification.Width, specification.Height);
}
std::shared_ptr<const MetalFramebufferAttachments> MetalFramebuffer::Allocate(uint32_t width, uint32_t height,
    bool temporalHistory, bool layeredHistory) const
{
    Check(!m_Device->m_Stopped, "Cannot allocate framebuffer attachments after Metal device shutdown");
    m_Device->CheckMemoryGrowth("framebuffer");
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    auto generation = std::make_shared<MetalFramebufferAttachments>();
    generation->Width = width; generation->Height = height;
    auto descriptor = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    descriptor->setTextureType(MTL::TextureType2D); descriptor->setWidth(width); descriptor->setHeight(height);
    descriptor->setStorageMode(MTL::StorageModePrivate); descriptor->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    const MTL::PixelFormat formats[] = {MTL::PixelFormatRGBA32Float, MTL::PixelFormatR32Sint, MTL::PixelFormatDepth32Float,
        MTL::PixelFormatRGBA16Float, MTL::PixelFormatRGBA16Float, MTL::PixelFormatRGBA32Float};
    const bool depthOnly=m_Specification.Attachments.Attachments.size()==1 && m_Specification.Attachments.Attachments[0].TextureFormat==FramebufferTextureFormat::DEPTH32F;
    const bool ambient = m_Specification.Attachments.Attachments[0].TextureFormat == FramebufferTextureFormat::RGB10A2Unorm;
    const bool singleFloat = m_Specification.Attachments.Attachments.size() == 1 &&
        m_Specification.Attachments.Attachments[0].TextureFormat == FramebufferTextureFormat::RGBA32F;
    const bool defocusLayers = m_Specification.Attachments.Attachments.size() == 2;
    if (m_Specification.Scratch == FramebufferSpecification::CameraScratch::Exposure) generation->Role = "exposure_meter";
    else if (m_Specification.Scratch == FramebufferSpecification::CameraScratch::Defocus)
        generation->Role = defocusLayers ? "defocus_layers" : "defocus_scratch";
    else if (m_Specification.Scratch == FramebufferSpecification::CameraScratch::MotionBlur)
        generation->Role = "shutter_scratch";
    else if (temporalHistory) generation->Role = "taa_history";
    else if (ambient) generation->Role = "ambient_prepass";
    else if (depthOnly) generation->Role = "depth_prepass";
    else if (singleFloat) generation->Role = "float_scratch";
    else if (m_Specification.Attachments.Attachments.size() == 6) generation->Role = "ssr_surface";
    else if (m_Specification.Attachments.Attachments.size() == 1)
        generation->Role = m_Specification.Attachments.Attachments[0].TextureFormat == FramebufferTextureFormat::RGBA16F ? "bloom" : "encoded_output";
    const size_t textureCount = depthOnly ? 3u : layeredHistory ? 5u : temporalHistory ? 2u :
        m_Specification.Attachments.Attachments.size();
    const MTL::PixelFormat layeredFormats[] = {MTL::PixelFormatRGBA32Float, MTL::PixelFormatR32Sint,
        MTL::PixelFormatRGBA32Float, MTL::PixelFormatR32Sint, MTL::PixelFormatRG16Float};
    const bool coverageRaster = m_Specification.Attachments.Attachments[0].TextureFormat == FramebufferTextureFormat::None;
    for (size_t i = depthOnly ? 2u : coverageRaster ? 1u : 0u; i < textureCount; ++i)
    {
        if (ambient && i == 1) continue;
        descriptor->setUsage(MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead |
            ((!ambient && i == 0 && m_Specification.Attachments.Attachments.size() == 3) || temporalHistory ||
             (singleFloat && m_Specification.Scratch != FramebufferSpecification::CameraScratch::Defocus) ? MTL::TextureUsageShaderWrite : 0));
        auto format = layeredHistory ? layeredFormats[i] : formats[i];
        if (ambient && i == 0) format = MTL::PixelFormatRGB10A2Unorm;
        if (defocusLayers) format = MTL::PixelFormatRGBA32Float;
        if (!depthOnly && !singleFloat && m_Specification.Attachments.Attachments.size() == 1)
            format = m_Specification.Attachments.Attachments[0].TextureFormat == FramebufferTextureFormat::RGBA16F
                ? MTL::PixelFormatRGBA16Float : MTL::PixelFormatBGRA8Unorm;
        descriptor->setPixelFormat(format);
        generation->Targets[i] = NS::TransferPtr(m_Device->NativeDevice()->newTexture(descriptor.get()));
        if (!generation->Targets[i])
            throw MetalMemoryAdmissionError("Metal could not allocate framebuffer attachments at " +
                std::to_string(width) + "×" + std::to_string(height));
    }
    auto& live = m_Device->m_AttachmentGenerations;
    live.erase(std::remove_if(live.begin(), live.end(), [](const auto& weak) { return weak.expired(); }), live.end());
    live.push_back(generation);
    m_Device->Account(nullptr, true);
    { std::lock_guard<std::mutex> lock(m_Device->m_Observer->Mutex); ++m_Device->m_Observer->Value.AttachmentAllocations; }
    return generation;
}
MetalRendererAPI& MetalFramebuffer::Backend() const
{
    auto* backend = dynamic_cast<MetalRendererAPI*>(&RenderCommand::Backend());
    Check(backend && backend->Device() == m_Device, "Framebuffer belongs to a different or released Metal backend");
    return *backend;
}
void MetalFramebuffer::PrepareAmbientOcclusion(const Ref<Framebuffer>& depth, const SceneCameraView& camera, const AmbientOcclusionSettings& settings, unsigned debugView, const std::shared_ptr<AmbientOcclusionTiming>& timing, unsigned temporalPhase, bool halfResolution)
{
    auto source=std::dynamic_pointer_cast<MetalFramebuffer>(depth);
    Check(source && source.get()!=this && source->m_Device==m_Device && source->m_Frame && m_Frame &&
        !Backend().IsFramebufferBound(source->m_Frame) && Backend().IsFramebufferBound(m_Frame) &&
        source->m_Frame->Width==m_Frame->Width && source->m_Frame->Height==m_Frame->Height &&
        source->m_Attachments->Targets[0] && source->m_Attachments->Targets[0]->pixelFormat()==MTL::PixelFormatRGB10A2Unorm &&
        source->m_Attachments->Targets[2] && m_Attachments->Targets[1],
        "XeGTAO requires an unbound normal/depth producer and bound equal-size lighting target");
    Check(!halfResolution || (debugView <= 1 && m_Frame->Width % 2 == 0 && m_Frame->Height % 2 == 0),
        "Half-resolution XeGTAO requires even extent and shaded or final visibility output");
    const unsigned divisor = halfResolution ? 2 : 1;
    const unsigned width = m_Frame->Width / divisor;
    const unsigned height = m_Frame->Height / divisor;
    auto constants=AmbientOcclusionConstants(camera,settings,width,height,temporalPhase);
    constants.Quality.w=temporalPhase?288u*((temporalPhase-1)%64):0u;
    if (!source->m_AOPipelines || (halfResolution && !source->m_AOPipelines->States.back()))
        source->m_AOPipelines = std::make_shared<MetalAOPipelines>(*m_Device, halfResolution);
    auto& scratch = source->m_AOResources;
    if (!scratch || scratch->Width != width || scratch->Height != height ||
        bool(scratch->Upsampled) != halfResolution) {
        m_Device->CheckMemoryGrowth("ambient occlusion scratch");
        auto resources=std::make_shared<MetalAOResources>(*m_Device,source->m_AOPipelines,width,height,halfResolution);
        m_Device->m_AOGenerations.push_back(resources);
        m_Device->Account(nullptr, true);
        scratch = std::move(resources);
    }
    auto pass=std::make_shared<MetalAOPass>();pass->DebugView=debugView;pass->Timing=timing;pass->Resources=scratch;pass->Constants=constants;
    for (const auto& candidate : source->m_AOCounters)
        if (candidate.use_count() == 1) { pass->CounterOwner = candidate; break; }
    if (!pass->CounterOwner) {
        Check(source->m_AOCounters.size() < 4, "XeGTAO counter heaps exceed three slots and a CPU packet");
        pass->CounterOwner = std::make_shared<MetalAOCounters>(*m_Device);
        source->m_AOCounters.push_back(pass->CounterOwner);
    }
    pass->View=m_Frame;
    pass->Source=source->m_Frame;
    pass->Planes=pass->Source->Attachments;
    pass->SourceDraws=pass->Source->Draws.size();
    pass->Output=pass->Selected();
    m_Frame->AO=std::move(pass);m_Frame->AOSource=std::move(source->m_Frame);
    // The private depth and compute producers order writes after earlier readers.
    source->m_DepthProducer = true;
    m_Frame->AOSource->QueueOrderedProducer = true;
    m_Frame->AOSource->Readback=false;source->m_SubmittedGeneration=true;
}
void MetalFramebuffer::BeginOpaqueMultisampling(unsigned samples)
{
    Check(m_Frame && m_Frame->Draws.empty(),"Opaque MSAA requires a fresh world pass");
    auto* device=m_Device->NativeDevice();
    if (device->supportsTextureSampleCount(samples) && device->supports32BitMSAA()) {
        m_Frame->OpaqueSamples=samples;
        m_Frame->RecordingMultisample=true;
    } else {
        static bool warned=false;
        if (!warned) { HZ_CORE_WARN("Opaque FP32 MSAA unavailable on this device; using one sample"); warned=true; }
    }
}
void MetalFramebuffer::EndOpaqueMultisampling()
{
    if (m_Frame->RecordingMultisample) m_Frame->OpaqueDrawCount=m_Frame->Draws.size();
    m_Frame->RecordingMultisample=false;
}
void MetalFramebuffer::UseOpaqueCoverageSpecialization()
{
    Check(m_Frame && Backend().IsFramebufferBound(m_Frame) && m_Frame->Draws.empty(),
        "Opaque coverage specialization requires an empty bound producer");
    m_Frame->OpaqueCoverageSpecialization = true;
}
std::shared_ptr<MetalRenderer2DFrame> MetalRendererAPI::CaptureDirectionalReceiver(
    const SceneSubmission& receiver, uint32_t width, uint32_t height)
{
    // Capture the reviewed raster commands only. Backing is assigned once a
    // command slot is available, so a skipped drawable needs no extra textures.
    auto packet = std::make_shared<MetalRenderer2DFrame>();
    packet->Width = width;
    packet->Height = height;
    packet->Readback = false;
    packet->QueueOrderedProducer = true;
    packet->RecordedRayRoot=receiver.Revision;
    auto layout = std::make_shared<MetalFramebufferAttachments>();
    layout->Width = width;
    layout->Height = height;
    packet->Attachments = layout;
    BindFramebuffer(packet);
    try { Renderer3D::Render(receiver, false, false, true); }
    catch (...) { UnbindFramebuffer(packet); throw; }
    UnbindFramebuffer(packet);
    return packet;
}
MetalDirectionalTrial::MetalDirectionalTrial(const SceneSubmission& s, glm::vec3 error, float limit,
                                             bool shadow, bool mirror, int panel, glm::uvec2 extent, Ref<ViewportRayFrame> editor)
    : Extent(extent), Editor(std::move(editor)), SolarCamera(s.Camera.Identity),
      SolarCut(s.Camera.CutSerial), Direction(s.Light ? glm::normalize(s.Light->ToLight) : glm::vec3(0,1,0)), Error(error), Limit(limit),
      Count((Editor && Editor->Sample) || std::getenv("HAZEL_A2H_COUNT")!=nullptr), Shadow(shadow), Mirror(mirror), Panel(panel),
      Eye(s.Camera.Position), VP(s.Camera.ViewProjection),
      Spread(mirror ? 2.f/(extent.y*std::abs(s.Camera.Projection[1][1])) : 0.f), Revision(s.Revision)
{}

void MetalFramebuffer::AttachTrial(std::shared_ptr<MetalDirectionalTrial> trial, const SceneSubmission& view)
{
    Check(m_Frame && !m_Frame->Trial && trial, "No directional target");
    m_Frame->RecordedRayRoot=view.Revision;
    for (auto* request : {trial.get(),trial->ShadowFallback.get()}) if (request) {
        request->Surface=m_Frame;
        request->Recorded={request->Receivers[0],request->Receivers[1]};
    }
    m_Frame->Trial=std::move(trial);
}

bool MetalDirectionalTrial::Matches(const MetalRenderer2DFrame& frame) const
{
    if (Extent!=glm::uvec2(frame.Width,frame.Height) || Surface.lock().get()!=&frame || !Revision || frame.RecordedRayRoot!=Revision ||
        Receivers[0]==Receivers[1]) return false;
    for (size_t i=0;i<Receivers.size();++i) {
        const auto& r=Receivers[i];
        if (!r || Recorded[i].lock()!=r || r->RecordedRayRoot!=Revision ||
            r->Width!=frame.Width || r->Height!=frame.Height || r->Draws.empty()) return false;
    }
    return true;
}
void MetalFramebuffer::Bind()
{
    Check(!m_Frame, "Submit or cancel the prior framebuffer packet before binding again");
    auto& backend = Backend();
    Check(!backend.m_Stopped, "Cannot bind framebuffer after Metal backend shutdown");
    m_Device->Poll();
    if (m_SubmittedGeneration && (m_TemporalProducer || m_WorldProducer || m_DepthProducer)) {
        m_SubmittedGeneration=false;
        std::lock_guard<std::mutex> lock(m_Device->m_Observer->Mutex);++m_Device->m_Observer->Value.AttachmentReuses;
    }
    if (m_SubmittedGeneration) {
        m_EditorExport.reset();
        m_Available.push_back(std::move(m_Attachments));
        m_SubmittedGeneration = false;
    }
    std::shared_ptr<const MetalFramebufferAttachments> generation = m_Attachments;
    if (!generation) {
        auto free = std::find_if(m_Available.begin(), m_Available.end(), [](const auto& value) { return value.use_count() == 1; });
        if (free != m_Available.end()) {
            generation = std::move(*free); m_Available.erase(free);
            std::lock_guard<std::mutex> lock(m_Device->m_Observer->Mutex); ++m_Device->m_Observer->Value.AttachmentReuses;
        }
        else {
            Check(m_Available.size() < 4, "All bounded Metal framebuffer generations are still in use");
            generation = Allocate(m_Specification.Width, m_Specification.Height);
        }
    }
    if (m_Device->TrimIdleMemory())
        m_Available.erase(std::remove_if(m_Available.begin(), m_Available.end(),
            [](const auto& candidate) { return candidate.use_count() == 1; }), m_Available.end());
    auto frame = std::make_shared<MetalRenderer2DFrame>();
    frame->Width = generation->Width; frame->Height = generation->Height;
    frame->Attachments = generation;
    frame->Readback = bool(generation->Targets[0]);
    frame->QueueOrderedProducer=m_TemporalProducer || m_WorldProducer || m_DepthProducer;
    if (m_TemporalProducer) {
        frame->TemporalRole=m_TemporalRole;
        frame->TemporalOwner=std::move(m_TemporalOwner);
        frame->TemporalPlanes=generation;
    }
    backend.BindFramebuffer(frame);
    m_Frame = std::move(frame); m_Attachments = std::move(generation); m_SubmittedGeneration = false;
    m_Readback.reset(); // this pass must not expose an older generation as current pixels
}
void MetalFramebuffer::Unbind() { Backend().UnbindFramebuffer(m_Frame); }
void MetalFramebuffer::EndLocalShadowRegion(int light, glm::ivec4 viewport)
{
    Check(m_Frame && Backend().IsFramebufferBound(m_Frame) && light, "Missing local shadow region");
    auto& layout = m_Frame->LocalShadow;
    if (!layout) layout = std::make_unique<MetalRenderer2DFrame::LocalAtlas>();
    layout->Regions.at(layout->Count) = {light,viewport,m_Frame->Draws.size()};
    ++layout->Count;
}

void MetalFramebuffer::PrepareShadowDepth(const Ref<Framebuffer>& depth, ShadowMapKind kind)
{
    auto source=std::dynamic_pointer_cast<MetalFramebuffer>(depth);
    Check(bool(m_Frame), "Shadows require a bound lighting view");
    Check(size_t(kind) < m_Frame->ShadowInputs.size(), "Unknown shadow map kind");
    auto& producer = kind == ShadowMapKind::Directional ? m_Frame->ShadowSource :
        kind == ShadowMapKind::Spot ? m_Frame->SpotShadowSource : m_Frame->PointShadowSource;
    Check(source && source.get()!=this && source->m_Device==m_Device && source->m_Frame &&
        !Backend().IsFramebufferBound(source->m_Frame) && Backend().IsFramebufferBound(m_Frame) &&
        source->m_Specification.Attachments.Attachments.size()==1 && source->m_Attachments->Targets[2] &&
        !source->m_Attachments->Targets[0] && !producer,
        "Shadows require an unbound depth-only producer and bound lighting view");
    if (kind == ShadowMapKind::Directional) {
        auto& writer = *source->m_Frame;
        const int side = int(writer.Width / 2);
        if (!side || writer.Width != writer.Height || writer.Width % 2)
            throw std::invalid_argument("Directional atlas extent");
        size_t end = 0;
        for (int tile = 0; tile < 4; ++tile) {
            const glm::ivec4 region((tile % 2) * side, (tile / 2) * side, side, side);
            while (end < writer.Draws.size() && writer.Draws[end].Raster.Viewport == region) ++end;
            writer.CascadeEnds[tile] = end;
        }
        if (end != writer.Draws.size()) throw std::invalid_argument("Directional cascade order");
    } else {
        auto* layout = source->m_Frame->LocalShadow.get();
        if (!layout || !layout->Count || layout->Regions[layout->Count-1].End != source->m_Frame->Draws.size() ||
            (kind == ShadowMapKind::Point ? layout->Count != 6 : layout->Count > 4))
            throw std::invalid_argument("Incomplete local shadow regions");
        layout->Kind = kind;
    }
    source->m_Frame->ShadowView = m_Frame;
    producer = std::move(source->m_Frame);
    producer->ShadowAtlas = true;
    m_Frame->ShadowInputs[size_t(kind)] = {producer,producer->Attachments,producer->Draws.size()};
    producer->Attachments->Role = kind == ShadowMapKind::Directional ? "directional_shadow" :
        kind == ShadowMapKind::Spot ? "spot_shadow" : "point_shadow";
    // A private atlas has no direct readback/editor consumers. Each captured
    // parent encodes its own depth producer immediately before sampling it on
    // the same queue. Reuse storage with the existing all-stage queue barrier;
    // packets, uniforms and resized generations still retain their own lifetime.
    source->m_DepthProducer = true;
    producer->QueueOrderedProducer = true;
    producer->Readback = false;
    source->m_SubmittedGeneration = true;
}
void MetalFramebuffer::BorrowWorldShadows(const Ref<Framebuffer>& unboundWorld)
{
    Check(m_Frame && Backend().IsFramebufferBound(m_Frame), "Borrowed shadows require a bound view");
    auto shadows=m_Frame;
    if (unboundWorld) {
        const auto source=std::dynamic_pointer_cast<MetalFramebuffer>(unboundWorld);
        Check(source && source.get()!=this && source->m_Device==m_Device && source->m_Frame &&
            !Backend().IsFramebufferBound(source->m_Frame), "Borrowed shadows require an unbound same-device world packet");
        shadows=source->m_Frame;
    }
    while (shadows->SpatialSource || shadows->TemporalSource || shadows->OpaqueBeforeTransmission || shadows->Reflections) {
        if (shadows->SpatialSource) shadows=shadows->SpatialSource;
        else if (shadows->TemporalSource) shadows=shadows->TemporalSource;
        else if (shadows->OpaqueBeforeTransmission) shadows=shadows->OpaqueBeforeTransmission;
        else shadows=shadows->World;
    }
    const std::shared_ptr<MetalRenderer2DFrame> sources[]{
        shadows->ShadowSource, shadows->SpotShadowSource, shadows->PointShadowSource};
    for (size_t i=0; i<std::size(sources); ++i)
        if (sources[i] && shadows != m_Frame) {
            m_Frame->ShadowInputs[i] = shadows->ShadowInputs[i];
            m_Frame->ShadowInputs[i].Borrowed = true;
        }
}
void MetalFramebuffer::BeginTransmission(const Ref<Framebuffer>& snapshot, const Ref<Framebuffer>& lighting)
{
    const auto source=std::dynamic_pointer_cast<MetalFramebuffer>(snapshot);
    const auto surface=std::dynamic_pointer_cast<MetalFramebuffer>(lighting);
    const auto matches=[&](const auto& other) {
        return other && other.get()!=this && other->m_Device==m_Device &&
            other->m_Attachments->Width==m_Attachments->Width && other->m_Attachments->Height==m_Attachments->Height;
    };
    Check(m_Frame && !m_Frame->Result && !m_Frame->OpaqueBeforeTransmission &&
        !Backend().IsFramebufferBound(m_Frame) && matches(source) && matches(surface) && source!=surface &&
        !source->m_Frame && source->m_Attachments->Targets[0] && source->m_Attachments->Targets[2] &&
        surface->m_Frame && !Backend().IsFramebufferBound(surface->m_Frame) && surface->m_Attachments->Targets[5] &&
        m_Attachments->Targets[2] && !m_Attachments->Targets[3],
        "Transmission requires an unbound opaque/optical producer and distinct matching scratch storage");
    auto resolve=std::make_shared<MetalRenderer2DFrame>();
    resolve->Width=m_Frame->Width;
    resolve->Height=m_Frame->Height;
    resolve->Attachments=m_Frame->Attachments;
    resolve->Readback=m_Frame->Readback;
    resolve->QueueOrderedProducer=m_Frame->QueueOrderedProducer;
    resolve->TemporalOwner=std::move(m_Frame->TemporalOwner);
    resolve->TemporalRole=m_Frame->TemporalRole;
    resolve->TemporalPlanes=std::move(m_Frame->TemporalPlanes);
    Backend().BindFramebuffer(resolve);
    resolve->OpaqueBeforeTransmission=std::move(m_Frame);
    resolve->OpaqueBeforeTransmission->Readback=false;
    resolve->TransmissionLighting=std::move(surface->m_Frame);
    resolve->TransmissionLighting->Readback=false;
    resolve->TransmissionSnapshot=source->m_Attachments;
    resolve->OpaqueBeforeTransmission->TransmissionProducer = true;
    resolve->TransmissionLighting->TransmissionProducer = true;
    const auto& background = resolve->TransmissionSnapshot->Targets;
    const auto& planes = resolve->TransmissionLighting->Attachments->Targets;
    MetalRenderer2DFrame::SurfaceInputs inputs{{
        {1,background[0].get()}, {2,background[2].get()}, {3,planes[0].get()},
        {4,planes[3].get()}, {6,planes[5].get()}, {7,planes[2].get()}, {9,planes[1].get()}}};
    using Transfer = MetalRenderer2DFrame::Transmission;
    resolve->Optical = std::make_unique<const Transfer>(Transfer{
        resolve->OpaqueBeforeTransmission,resolve->TransmissionLighting,resolve->Attachments,
        resolve->TransmissionLighting->Attachments,resolve->TransmissionSnapshot,inputs,
        resolve->TransmissionLighting->ShadowInputs});
    resolve->TransmissionSnapshot->Role="transmission_snapshot";
    resolve->TransmissionLighting->Attachments->Role="transmission_lighting";
    surface->m_SubmittedGeneration=true;
    m_Frame=std::move(resolve);
}
void MetalFramebuffer::Resume()
{
    Check(m_Frame && !m_Frame->Result && !Backend().IsFramebufferBound(m_Frame),
        "Resume requires an unbound, unsubmitted framebuffer packet");
    Backend().BindFramebuffer(m_Frame);
}
void MetalFramebuffer::Resume(glm::vec4 clearColor)
{
    Check(m_Frame && m_Frame->Draws.empty(), "Inspection clear requires an empty pending framebuffer packet");
    for(int i=0;i<4;++i)Check(std::isfinite(clearColor[i]), "Framebuffer clear color must be finite");
    Resume();
    m_Frame->Clear=clearColor;
}
void MetalFramebuffer::Clear(glm::vec4 color)
{
    Backend().CheckFramebufferClear(m_Frame);
    for (int i = 0; i < 4; ++i) Check(std::isfinite(color[i]), "Framebuffer clear color must be finite");
    m_Frame->Clear = color; m_Frame->ClearEntity = -1; // all attachments clear on pass begin; depth is one
}
void MetalFramebuffer::ClearAttachment(uint32_t attachment, int value)
{
    Check(attachment == 1 && m_Attachments->Targets[1], "Only an existing signed entity attachment one supports integer clear");
    Backend().CheckFramebufferClear(m_Frame);
    m_Frame->ClearEntity = value;
}
Ref<const FramebufferReadback> MetalFramebuffer::Submit()
{
    Check(!m_TemporalProducer && !m_WorldProducer,"Private scratch must be consumed by its resolve or world composite");
    Check(m_Frame && !Backend().IsFramebufferBound(m_Frame), "Unbind framebuffer after EndScene before submitting");
    Check(m_Attachments->Targets[0] && m_Attachments->Targets[0]->pixelFormat()!=MTL::PixelFormatRGB10A2Unorm, "Depth preparation targets must be consumed by a lighting view");
    // Busy leaves this exact CPU packet/generation available for retry or cancellation.
    try
    {
        auto result = m_Device->SubmitRenderer2DFrame(m_Frame);
        if (result) { if (m_Frame->Readback) m_Readback = result; m_Frame.reset(); m_SubmittedGeneration = true; }
        return result;
    }
    catch (...) { m_Frame.reset(); throw; }
}
Ref<const FramebufferReadback> MetalFramebuffer::SubmitDepthForTesting()
{
    Check(m_Frame && !m_Attachments->Targets[0] && !m_Attachments->Targets[1] && m_Attachments->Targets[2] &&
          !Backend().IsFramebufferBound(m_Frame), "Depth control requires an unbound depth-only target");
    m_Frame->Readback = true;
    auto result = m_Device->SubmitRenderer2DFrame(m_Frame);
    if (result) { m_Frame.reset(); m_SubmittedGeneration = true; }
    return result;
}
Ref<const FramebufferReadback> MetalFramebuffer::SubmitForTiming()
{
    Check(m_Frame && !Backend().IsFramebufferBound(m_Frame), "Unbind framebuffer before submitting timed work");
    m_Frame->Readback = false;
    return Submit();
}
void MetalFramebuffer::Poll()
{
    m_Device->Poll();
    for (const auto& pending : m_EditorPendingReadbacks) if (pending->Completed && pending->Error.empty() &&
        (!m_EditorReadback || pending->Serial > m_EditorReadback->Serial)) m_EditorReadback = pending;
    m_EditorPendingReadbacks.erase(std::remove_if(m_EditorPendingReadbacks.begin(), m_EditorPendingReadbacks.end(), [](const auto& pending) { return pending->Completed; }), m_EditorPendingReadbacks.end());
    const auto proof = m_Device->Observer()->Snapshot();
    if (proof.Errors) throw std::runtime_error(proof.Error);
}
void MetalFramebuffer::Cancel()
{
    if (m_Frame && Backend().IsFramebufferBound(m_Frame)) Backend().UnbindFramebuffer(m_Frame);
    m_Frame.reset(); m_Readback.reset(); // never abort or release a submitted generation
}
void MetalFramebuffer::Resize(uint32_t width, uint32_t height)
{
    Check(!m_Frame, "Submit or cancel the framebuffer packet before resize");
    auto specification = m_Specification;
    specification.Width = width; specification.Height = height;
    Validate(specification);
    if (width == m_Specification.Width && height == m_Specification.Height) return;
    // Retired caches are disposable; keep the current target intact if allocation fails.
    m_Available.erase(std::remove_if(m_Available.begin(),m_Available.end(),[](const auto& value){return value.use_count()==1;}),m_Available.end());
    auto generation = Allocate(width, height); // publish only on complete allocation success
    m_TemporalPrevious.reset();m_TemporalColors.clear();
    m_Available.clear();
    m_Attachments = std::move(generation); m_Specification = specification;
    m_EditorExport.reset();
    m_SubmittedGeneration = false; m_Readback.reset(); ResetEditorReadback();
}
size_t MetalFramebuffer::ReadIndex(int x, int y)
{
    Poll();
    Check(m_Readback && m_Readback->Completed && m_Readback->Error.empty(), "Framebuffer readback is unavailable or pending; poll without a GPU wait");
    Check(x >= 0 && y >= 0 && uint32_t(x) < m_Readback->Width && uint32_t(y) < m_Readback->Height, "Framebuffer readback pixel is out of bounds");
    return size_t(y) * m_Readback->Width + uint32_t(x);
}
glm::vec4 MetalFramebuffer::ReadColorPixel(uint32_t attachment, int x, int y)
{
    Check(attachment == 0, "Color readback requires RGBA32F attachment zero");
    const auto index = ReadIndex(x, y); return m_Readback->Color[index];
}
int MetalFramebuffer::ReadPixel(uint32_t attachment, int x, int y)
{
    Check(attachment == 1, "Integer readback requires signed attachment one");
    const auto index = ReadIndex(x, y); return m_Readback->Entity[index];
}
float MetalFramebuffer::ReadDepthPixel(int x, int y) { const auto index = ReadIndex(x, y); return m_Readback->Depth[index]; }
std::shared_ptr<MetalFXTemporal> MetalFramebuffer::SelectTemporal(const ViewResolution& layout, bool eligible, std::shared_ptr<MetalFXTemporal>& history, glm::uvec4& previousExtent)
{
    if (!eligible || m_Reconstruction != ReconstructionMode::MetalFXTemporal) {
        history.reset();
        previousExtent = {};
        m_TemporalActive = false;
        if (m_Reconstruction == ReconstructionMode::MetalFXTemporal) m_FXReason = "scene inspection or capture";
        return {};
    }
    const glm::uvec4 extent(layout.Scene.Extent, layout.Output.Extent);
    if (previousExtent != extent) {
        previousExtent = extent;
        m_FXReason.clear();
        history = MetalFXTemporal::Create(m_Device->NativeDevice(), extent.x, extent.y, extent.z, extent.w, m_FXReason);
        if (history) {
            auto generation = std::make_shared<MetalFramebufferAttachments>();
            generation->Role = "metalfx_temporal";
            generation->Width = extent.z;
            generation->Height = extent.w;
            generation->Targets[0] = NS::RetainPtr(history->Output());
            history->Attachment = generation;
            auto& live = m_Device->m_AttachmentGenerations;
            live.erase(std::remove_if(live.begin(),live.end(),[](const auto& p){return p.expired();}),live.end());
            live.push_back(generation);
        }
    }
    m_TemporalActive = bool(history);
    ReportReconstruction(m_TemporalActive ? "metalfx-temporal" : "basic fallback: " + m_FXReason);
    return history;
}
void MetalFramebuffer::ReconstructTemporal(const Ref<Framebuffer>& color, const Ref<Framebuffer>& motion, const Ref<Framebuffer>& stable,
    const std::shared_ptr<MetalFXTemporal>& scaler, glm::vec2 jitter, bool valid,
    const std::shared_ptr<std::atomic<bool>>& submitted, const std::shared_ptr<std::atomic<bool>>& previous)
{
    auto& source = static_cast<MetalFramebuffer&>(*color);
    auto& vectors = static_cast<MetalFramebuffer&>(*motion);
    Check(m_Frame && source.m_Frame && vectors.m_Frame && scaler && submitted &&
        Backend().IsFramebufferBound(m_Frame) && source.m_Frame->Width == vectors.m_Frame->Width &&
        source.m_Frame->Height == vectors.m_Frame->Height, "Incomplete MetalFX temporal producers");
    const auto center=std::dynamic_pointer_cast<MetalFramebuffer>(stable);
    if (!source.m_Frame->TemporalInput(MetalTemporalRole::Radiance,submitted) ||
        !vectors.m_Frame->TemporalInput(MetalTemporalRole::Jittered,submitted) ||
        !center || !center->m_Frame || !center->m_Frame->TemporalInput(MetalTemporalRole::Center,submitted))
        throw std::invalid_argument("MetalFX temporal producer identity");
    if (!m_Device->m_SpatialShader)
        m_Device->m_SpatialShader = std::make_shared<MetalShader>(m_Device, "SpatialComposition", 32);
    m_Frame->SpatialShader = m_Device->m_SpatialShader;
    auto& input = m_Frame->SpatialSource = std::move(source.m_Frame);
    input->Readback = false;
    input->MotionSource = std::move(vectors.m_Frame);
    input->MotionSource->Readback = false;
    auto& identity = static_cast<MetalFramebuffer&>(*stable);
    m_Frame->MotionSource = std::move(identity.m_Frame);
    m_Frame->MotionSource->Readback = false;
    identity.m_SubmittedGeneration = true;
    input->FXTemporal = scaler;
    // Offscreen Metal rows increase with Hazel projection Y. Both values describe raster translation.
    input->FXSampleOffset = jitter;
    input->FXReset = !valid;
    input->FXSubmitted = submitted;
    input->FXPredecessor = previous;
    m_Frame->Scaling = std::make_unique<const MetalRenderer2DFrame::Scale>(*m_Frame);
    source.m_SubmittedGeneration = vectors.m_SubmittedGeneration = true;
}
void MetalFramebuffer::PrepareReconstruction()
{
    if (NeedsOutputComposition() && m_Reconstruction == ReconstructionMode::MetalFX) {
        const auto layout = PresentationResolution();
        std::string reason;
        if (layout.Scene.Origin != glm::uvec2{} || layout.Scene.Extent != layout.Scene.Allocation)
            reason = "scene subrectangle";
        else if (layout.Output.Extent.x < layout.Scene.Extent.x || layout.Output.Extent.y < layout.Scene.Extent.y)
            reason = "downsampling";
        else
            m_Frame->SpatialScaler = AcquireSpatialScaler(m_SpatialPool, m_Frame->Attachments->Targets[0].get(),
                layout.Output.Extent.x, layout.Output.Extent.y, reason);
        if (auto& scaler = m_Frame->SpatialScaler; scaler && !scaler->Attachment) {
            auto generation = std::make_shared<MetalFramebufferAttachments>();
            generation->Role = "metalfx_spatial";
            generation->Width = layout.Output.Extent.x;
            generation->Height = layout.Output.Extent.y;
            generation->Targets[0] = NS::RetainPtr(scaler->Output());
            scaler->Attachment = generation;
            auto& live = m_Device->m_AttachmentGenerations;
            live.erase(std::remove_if(live.begin(), live.end(), [](const auto& weak) { return weak.expired(); }), live.end());
            live.push_back(generation);
        }
        if (auto& scaler=m_Frame->SpatialScaler) {
            scaler->Producer=m_Frame;
            scaler->Source=m_Frame->Attachments.get();
            scaler->Color=scaler->Source->Targets[0].get();
        } else m_SpatialPool.clear();
        const auto status = reason.empty() ? std::string("metalfx") : "basic fallback: " + reason;
        ReportReconstruction(status);
    } else {
        m_SpatialPool.clear();
        if (m_Reconstruction == ReconstructionMode::MetalFXTemporal)
            ReportReconstruction(m_TemporalActive ? "metalfx-temporal" : "basic fallback: " + m_FXReason);
        else ReportReconstruction(NeedsOutputComposition() ? "basic" : "native");
    }
}
void MetalFramebuffer::ReconstructTo(const Ref<Framebuffer>& destination)
{
    auto target = std::dynamic_pointer_cast<MetalFramebuffer>(destination);
    Check(target && target.get() != this && target->m_Device == m_Device && m_Frame &&
        !Backend().IsFramebufferBound(m_Frame), "Spatial composition requires an unbound scene");
    if (!m_Device->m_SpatialShader)
        m_Device->m_SpatialShader = std::make_shared<MetalShader>(m_Device, "SpatialComposition", 32);
    target->Bind();
    PrepareReconstruction();
    target->m_Frame->SpatialShader = m_Device->m_SpatialShader;
    target->m_Frame->SpatialSource = std::move(m_Frame);
    target->m_Frame->SpatialSource->Readback = false;
    target->m_Frame->Scaling = std::make_unique<const MetalRenderer2DFrame::Scale>(*target->m_Frame);
    m_SubmittedGeneration = true;
}
void MetalFramebuffer::BeginEditorOverlays()
{
    Check(m_Frame && Backend().IsFramebufferBound(m_Frame) && !m_Frame->OverlayFirst,
        "Editor overlay requires the active viewport");
    m_Frame->OverlayFirst=m_Frame->Draws.size();
}
void MetalFramebuffer::EncodeOutput(const Ref<Framebuffer>& destination, bool editorPicking)
{
    Check(!m_TemporalProducer && !m_WorldProducer,"Private scratch cannot be presented directly");
    Check(m_Specification.Attachments.Attachments.size()==3 && m_Attachments->Targets[1],"Display encoding requires a color/depth/ID scene target");
    if (destination) {
        if (!NeedsOutputComposition()) PrepareReconstruction();
        Poll();
        auto target = std::dynamic_pointer_cast<MetalFramebuffer>(destination);
        Check(target && target.get() != this && target->m_Device == m_Device && target->m_Specification.Attachments.Attachments.size() == 1 && target->m_Specification.Attachments.Attachments[0].TextureFormat==FramebufferTextureFormat::RGBA8,
            "Editor output requires a separate encoded color target on the same device");
        Check(m_Frame && !Backend().IsFramebufferBound(m_Frame), "Unbind editor scene before display encoding");

        // Allocate before transferring ownership, so failure leaves no
        // orphaned pending read or half-published destination.
        if (!m_Device->m_OutputShader) m_Device->m_OutputShader = std::make_shared<MetalShader>(m_Device, "DisplayOutput", 32, true);
        auto publication=std::make_shared<MetalEditorExport>();
        auto program=std::make_unique<MetalRenderer2DFrame::EditorProgram>();
        Ref<FramebufferReadback> result;
        decltype(m_Frame->CompletedDepth) depth;
        decltype(m_Frame->CompletedEntity) entities;
        if (editorPicking) {
            result=std::make_shared<FramebufferReadback>();
            result->Width=m_Frame->Width;
            result->Height=m_Frame->Height;
            if (m_FocusDepth) depth.resize(size_t(m_Frame->Width)*m_Frame->Height);
            entities.resize(size_t(m_Frame->Width)*m_Frame->Height);
            m_EditorPendingReadbacks.reserve(m_EditorPendingReadbacks.size()+1);
        }
        auto& batch=m_Device->m_EditorFrames;
        if (batch.size()==batch.capacity()) batch.reserve(2*batch.size()+1);
        target->Bind(); target->Unbind();
        target->m_Frame->Presentation = ViewResolution::Fit({m_Frame->Width, m_Frame->Height},
            {target->m_Frame->Width, target->m_Frame->Height}).Output;
        target->m_Frame->OutputShader = m_Device->m_OutputShader;
        target->m_Frame->DisplaySource = m_Frame;
        target->m_Frame->Readback = false;
        auto& source = target->m_Frame->DisplaySource;
        source->Readback = editorPicking;
        source->Result=std::move(result);
        source->CompletedDepth=std::move(depth);
        source->CompletedEntity=std::move(entities);
        source->EditorPicking=editorPicking;
        if (editorPicking) m_EditorPendingReadbacks.push_back(source->Result);
        const auto& fx = source->SpatialScaler;
        auto& wrapper = *target->m_Frame;
        wrapper.Export = std::move(publication);
        wrapper.Export->Target = wrapper.Attachments;
        using Program = MetalRenderer2DFrame::EditorProgram;
        *program = Program{source.get(), &wrapper,
            {wrapper.Presentation, source->Attachments.get(), fx.get(),
             fx ? fx->Output() : source->Attachments->Targets[0].get()},
            wrapper.Attachments.get(), wrapper.OutputShader.get(), source->Result.get(),
            editorPicking && m_FocusDepth, {}};
        source->Editor = std::move(program);
        m_Device->m_EditorFrames.push_back(target->m_Frame);
        if (!editorPicking) ResetEditorReadback();
        target->m_EditorExport = wrapper.Export;
        m_Frame.reset();
        target->m_Frame.reset(); target->m_SubmittedGeneration = true;
        m_SubmittedGeneration = true;
        return;
    }
    Check(m_Frame && !Backend().IsFramebufferBound(m_Frame), "Unbind the completed scene before encoding output");
    Check(!m_Device->m_PresentFrame, "Only one window output is allowed per frame");
    if (!m_Device->m_OutputShader)
        m_Device->m_OutputShader = std::make_shared<MetalShader>(m_Device, "DisplayOutput", 32, true);
    PrepareReconstruction();
    m_Frame->OutputShader = m_Device->m_OutputShader;
    m_Frame->Readback = false;
    m_Frame->Presentation = PresentationResolution().Output;
    using Inputs=MetalRenderer2DFrame::PlayerInputs;
    const auto& fx=m_Frame->SpatialScaler;
    m_Frame->Player=std::make_unique<const Inputs>(Inputs{m_Frame->Presentation,m_Frame->Attachments.get(),
        fx.get(),fx ? fx->Output() : m_Frame->Attachments->Targets[0].get()});
    m_Device->m_PresentFrame = std::move(m_Frame);
    m_SubmittedGeneration = true;
}
void MetalFramebuffer::DrawEntityOutlineTo(const Ref<Framebuffer>& destination, int entity, int radius, glm::vec4 color) {
    auto target = std::dynamic_pointer_cast<MetalFramebuffer>(destination);
    Check(target && target->m_Device == m_Device && radius >= 1 && radius <= 8 && !m_Device->m_EditorFrames.empty(), "Invalid editor outline destination/radius");
    auto frame = m_Device->m_EditorFrames.back();
    Check(frame->Attachments == target->m_Attachments && frame->DisplaySource && frame->DisplaySource->Attachments == m_Attachments, "Outline requires current display source");
    if (!m_Device->m_OutlineShader) m_Device->m_OutlineShader = std::make_shared<MetalShader>(m_Device, "EntityOutline", 32, true);
    auto& frozen = frame->DisplaySource->Editor;
    Check(frozen && frame->Export == target->m_EditorExport && !frozen->Outline &&
          !frame->DisplaySource->EditorAdmission.Program && entity != -1, "Invalid or duplicate editor outline");
    auto program = std::make_unique<MetalRenderer2DFrame::EditorProgram>(*frozen);
    program->Outline.emplace(MetalRenderer2DFrame::EditorProgram::Selection{
        m_Device->m_OutlineShader, entity, radius, color});
    frozen = std::move(program);
}
bool MetalEditorExport::HasWriter() const
{
    return Target && Submission && Submission->Serial && Submission->Serial==Target->EditorSerial &&
        !Submission->Device->Failed;
}
void MetalFramebuffer::TrackViewportRays(const Ref<ViewportRayFrame>& frame) {
    Check(m_EditorExport && !m_EditorExport->Submission && !m_EditorExport->Rays, "Missing fresh viewport export");
    m_EditorExport->Rays=frame;
}

EditorTexture MetalFramebuffer::GetEditorTexture() const {
    Check(m_Specification.Attachments.Attachments.size() == 1 && m_Specification.Attachments.Attachments[0].TextureFormat==FramebufferTextureFormat::RGBA8, "Only encoded editor output is an ImGui image");
    if (!m_EditorExport || m_EditorExport->Abandoned ||
        (m_EditorExport->Submission && !m_EditorExport->HasWriter())) return {};
    return {reinterpret_cast<uintptr_t>(m_EditorExport->Target->Targets[0].get()), m_EditorExport, false, 0, m_EditorExport->Rays};
}
float MetalFramebuffer::ReadFocusDepth(int x, int y)
{
    if (ReadEditorEntity(x,y) == -1 || m_EditorReadback->Depth.empty()) return 1.f;
    return m_EditorReadback->Depth[size_t(y) * m_EditorReadback->Width + uint32_t(x)];
}
int MetalFramebuffer::ReadEditorEntity(int x, int y) {
    Poll();
    const auto& readback = m_EditorReadback;
    if (!readback || !readback->Completed || !readback->Error.empty() || readback->Width != m_Specification.Width || readback->Height != m_Specification.Height || x < 0 || y < 0 || uint32_t(x) >= readback->Width || uint32_t(y) >= readback->Height) return -1;
    return readback->Entity[size_t(y) * readback->Width + uint32_t(x)];
}
void MetalFramebuffer::DispatchColorTo(const Ref<Framebuffer>& destination, const Ref<ComputePipeline>& pipeline, const std::vector<uint8_t>& parameters) {
    auto target = std::dynamic_pointer_cast<MetalFramebuffer>(destination);
    auto compute = std::dynamic_pointer_cast<MetalComputePipeline>(pipeline);
    Check(target && target.get() != this && target->m_Device == m_Device && compute && compute->Device() == m_Device && parameters.size() == compute->ParameterBytes(),
        "Color compute requires distinct same-device targets/pipeline and 1..256 immutable parameter bytes");
    Check(m_Specification.Attachments.Attachments.size()==3 && m_Frame && !m_Frame->ComputeSource && !m_Frame->DisplaySource && !Backend().IsFramebufferBound(m_Frame) && !target->m_Frame && target->m_Specification.Attachments.Attachments.size() == 3 &&
        m_Frame->Width == target->m_Specification.Width && m_Frame->Height == target->m_Specification.Height,
        "Color compute requires an unbound producer and empty equal-size FP32 destination");
    target->Bind(); target->Unbind();
    target->m_Frame->ComputeSource = std::move(m_Frame);
    target->m_Frame->ComputeSource->Readback = false;
    target->m_Frame->Compute = std::move(compute);
    target->m_Frame->ComputeParameters = parameters;
    m_SubmittedGeneration = true;
}
void MetalFramebuffer::TrackPath(const PathImage& image,const std::shared_ptr<std::atomic<uint32_t>>& progress)
{
    const auto mean=std::dynamic_pointer_cast<MetalTexture2D>(image.Mean);
    Check(mean && image.Samples && m_Frame && m_Frame->World && !m_Frame->World->PathMean,
          "Path presentation requires one selected image");
    auto& world=*m_Frame->World;
    world.PathMean=mean->Snapshot();
    const auto& output=world.PathMean->Image;
    Check(output && (output->Native.DispatchProduced || output->Native.ExternalProduced) &&
          output->LastWriter && output->LastWriter->Feedback,"Missing completed path writer");
    world.PathWriter=output->LastWriter;
    if (!progress) return; // A previous pose may preview but cannot advance display progress.
    m_Frame->Path=std::make_shared<MetalRenderer2DFrame::PathTicket>();
    m_Frame->Path->Progress=progress;
    m_Frame->Path->Samples=image.Samples;
}
void MetalFramebuffer::SetWorldProducer()
{
    Check(!m_Frame && !m_TemporalProducer && m_Attachments->Targets[1],
        "Private world scratch requires an empty HDR framebuffer");
    if(!m_WorldProducer)Check(!m_SubmittedGeneration && m_Available.empty(),"World scratch must be configured before first use");
    m_WorldProducer=true;
    if (m_Specification.Attachments.Attachments.size() == 3)
        m_Attachments->Role = "world_radiance";
}
void MetalFramebuffer::ResolveReflectionsTo(const Ref<Framebuffer>& destination,
                                          const ScreenReflectionResolve& parameters,
                                          const Ref<Framebuffer>& planar)
{
    auto target=std::dynamic_pointer_cast<MetalFramebuffer>(destination);
    Check(parameters.Options.w == 0 || ((parameters.Options.w == 2 || parameters.Options.w == 4) && parameters.Options.x == 0 && !planar),
        "Spatial reflection integration requires a shaded 2x grid");
    const unsigned factor = parameters.Options.w ? 2 : 1;
    Check(target && target.get()!=this && target->m_Device==m_Device && m_WorldProducer &&
        m_Attachments->Targets[3] && target->m_Specification.Attachments.Attachments.size()==3 &&
        m_Frame && !m_Frame->World && !Backend().IsFramebufferBound(m_Frame) && target->m_Frame &&
        Backend().IsFramebufferBound(target->m_Frame) && target->m_Frame->Draws.empty() &&
        !target->m_Frame->World && m_Frame->Width==factor * target->m_Frame->Width &&
        m_Frame->Height==factor * target->m_Frame->Height,
        "SSR requires a private unbound surface producer and a bound empty HDR destination");
    target->m_Frame->PresentationShader=std::static_pointer_cast<MetalShader>(Backend().LoadShader("ScreenReflections", 32, parameters.Options.w == 4));
    if (m_Frame->Trial && m_Frame->Trial->Mirror)
        m_Frame->Trial->Resolve=target->m_Frame;
    if (planar) {
        auto capture=std::dynamic_pointer_cast<MetalFramebuffer>(planar);
        Check(capture && capture.get()!=this && capture!=target && capture->m_Device==m_Device &&
            capture->m_Frame && !Backend().IsFramebufferBound(capture->m_Frame) &&
            capture->m_Frame->Attachments->Targets[0], "Planar reflection requires an unbound HDR producer");
        capture->m_Frame->Readback=false;
        capture->m_Frame->Attachments->Role = "planar_reflection";
        target->m_Frame->PlanarSource=std::move(capture->m_Frame);
        capture->m_SubmittedGeneration=true;
    }
    m_Frame->Readback=false;
    target->m_Frame->World=std::move(m_Frame);
    auto& output=*target->m_Frame;
    output.Reflections=std::make_unique<const MetalRenderer2DFrame::ReflectionProgram>(output,parameters);
    output.World->ReflectionInput=true;
    if (output.PlanarSource) output.PlanarSource->ReflectionInput=true;
    m_SubmittedGeneration=true;
}
void MetalFramebuffer::AttachSpatialReflectionCenter(const Ref<Framebuffer>& center,
    const std::shared_ptr<std::atomic<bool>>& submitted)
{
    auto producer = std::dynamic_pointer_cast<MetalFramebuffer>(center);
    Check(m_Frame && Backend().IsFramebufferBound(m_Frame) && m_Frame->Reflections &&
        m_Frame->Reflections->Parameters.Options.w && !m_Frame->MotionSource && submitted &&
        producer && producer->m_Device == m_Device && producer->m_TemporalProducer && producer->m_Frame &&
        producer->m_Frame->TemporalInput(MetalTemporalRole::Center,submitted) &&
        !Backend().IsFramebufferBound(producer->m_Frame) && producer->m_Frame->Width == m_Frame->Width &&
        producer->m_Frame->Height == m_Frame->Height,
        "Spatial reflection integration needs an unbound center metadata producer");
    m_Frame->MotionSource = std::move(producer->m_Frame);
    m_Frame->MotionSource->Readback = false;
    m_Frame->SpatialReflectionSubmitted = submitted;
    auto selected=std::make_unique<MetalRenderer2DFrame::ReflectionProgram>(*m_Frame->Reflections);
    selected->Center=MetalRenderer2DFrame::Packet(m_Frame->MotionSource.get());
    m_Frame->Reflections=std::move(selected);
    producer->m_SubmittedGeneration = true;
}
void MetalFramebuffer::CompositeWorldTo(const Ref<Framebuffer>& destination, float exposure,
                                        const BloomPyramid* bloom, const ExposureMeterPass* meter,
                                        const DepthOfFieldPass* defocus, const CameraMotionPass* shutter,
                                        const LensEffectsPass* optics, const ColorGradePass* color)
{
    auto target = std::dynamic_pointer_cast<MetalFramebuffer>(destination);
    Check(target && target.get() != this && target->m_Device == m_Device && std::isfinite(exposure) && exposure >= -16 && exposure <= 16, "Invalid Metal world destination/exposure");
    Check(m_Specification.Attachments.Attachments.size()==3 && target->m_Specification.Attachments.Attachments.size()==3 && m_Frame && !Backend().IsFramebufferBound(m_Frame) && target->m_Frame &&
        Backend().IsFramebufferBound(target->m_Frame) && target->m_Frame->Draws.empty() && !target->m_Frame->World &&
        m_Frame->Width == target->m_Frame->Width && m_Frame->Height == target->m_Frame->Height,
        "World conversion requires an unbound world and a bound empty destination of equal extent");
    target->m_Frame->PresentationShader = std::static_pointer_cast<MetalShader>(Backend().LoadShader("WorldPresentation"));
    if (m_OpticalExtent.x && m_OpticalExtent != glm::uvec2(m_Frame->Width,m_Frame->Height) &&
        (shutter || defocus || bloom)) {
        auto spec = m_Specification;
        spec.Width = m_OpticalExtent.x;
        spec.Height = m_OpticalExtent.y;
        if (!m_OpticalGuide) m_OpticalGuide = std::make_shared<MetalFramebuffer>(m_Device,spec);
        else m_OpticalGuide->Resize(spec.Width,spec.Height);
        // This private frame is encoded after World. It owns the dependency, while the
        // presentation packet keeps World as the sharp color and picking source.
        if (!m_Device->m_SpatialShader)
            m_Device->m_SpatialShader = std::make_shared<MetalShader>(m_Device, "SpatialComposition",32);
        auto guide = std::make_shared<MetalRenderer2DFrame>();
        guide->Width = spec.Width;
        guide->Height = spec.Height;
        guide->Attachments = m_OpticalGuide->m_Attachments;
        guide->Attachments->Role = "optical_guide";
        guide->Readback = false;
        guide->QueueOrderedProducer = true;
        guide->SpatialSource = m_Frame;
        guide->SpatialShader = m_Device->m_SpatialShader;
        guide->Scaling = std::make_unique<const MetalRenderer2DFrame::Scale>(*guide);
        target->m_Frame->OpticalGuide = std::move(guide);
    } else m_OpticalGuide.reset();
    if (color) {
        target->m_Frame->ColorGrade = color->Parameters;
        if (color->LUT)
            target->m_Frame->ColorLUT = static_cast<const MetalTexture2D&>(*color->LUT).Snapshot();
    }
    if (optics) {
        MetalLensEffects pass;
        pass.Presentation = optics->Presentation;
        pass.Parameters = optics->Parameters;
        if (optics->DirtTexture)
            pass.Dirt = static_cast<const MetalTexture2D&>(*optics->DirtTexture).Snapshot();
        if (optics->Flare) {
            Check(bloom && !bloom->Levels.empty(), "Lens flare requires an HDR highlight source");
            pass.Flare = static_cast<const MetalFramebuffer&>(*optics->Flare).m_Attachments;
            pass.Shader = std::static_pointer_cast<MetalShader>(Backend().LoadShader("LensFlare"));
            pass.Timing = optics->Timing;
        }
        target->m_Frame->Lens = std::move(pass);
    }
    if (shutter) {
        target->m_Frame->ShutterSubmitted = shutter->Submitted;
        if (shutter->Valid) {
            if (!m_Frame->MotionSource) {
                auto& vectors = static_cast<MetalFramebuffer&>(*shutter->Vectors);
                Check(vectors.m_Frame && vectors.m_Frame->TemporalInput(MetalTemporalRole::Shutter,shutter->Submitted) &&
                    !Backend().IsFramebufferBound(vectors.m_Frame),
                    "Shutter requires an unbound vector producer");
                m_Frame->MotionSource = std::move(vectors.m_Frame);
                m_Frame->MotionSource->Readback = false;
                vectors.m_SubmittedGeneration = true;
            }
            if (!shutter->Vectors || m_Frame->MotionSource->Attachments!=
                static_cast<const MetalFramebuffer&>(*shutter->Vectors).m_Attachments)
                throw std::invalid_argument("Camera vector producer");
            MetalShutter pass;
            pass.TileMax = static_cast<const MetalFramebuffer&>(*shutter->TileMax).m_Attachments;
            pass.NeighborMax = static_cast<const MetalFramebuffer&>(*shutter->NeighborMax).m_Attachments;
            pass.Filtered = static_cast<const MetalFramebuffer&>(*shutter->Filtered).m_Attachments;
            pass.Shader = std::static_pointer_cast<MetalShader>(Backend().LoadShader("ShutterFilter"));
            pass.Parameters = shutter->Parameters;
            pass.Timing = shutter->Timing;
            target->m_Frame->Shutter = std::move(pass);
        }
    }
    if (defocus) {
        MetalDefocus pass;
        pass.Tiles = static_cast<const MetalFramebuffer&>(*defocus->Tiles).m_Attachments;
        pass.DilatedTiles = static_cast<const MetalFramebuffer&>(*defocus->DilatedTiles).m_Attachments;
        pass.Prefiltered = static_cast<const MetalFramebuffer&>(*defocus->Prefiltered).m_Attachments;
        pass.Layers = static_cast<const MetalFramebuffer&>(*defocus->Gathered).m_Attachments;
        pass.Parameters = defocus->Parameters;
        pass.Timing = defocus->Timing;
        pass.TileShader = std::static_pointer_cast<MetalShader>(Backend().LoadShader("DefocusTile"));
        pass.PrefilterShader = std::static_pointer_cast<MetalShader>(Backend().LoadShader("DefocusPrefilter"));
        pass.GatherShader = std::static_pointer_cast<MetalShader>(Backend().LoadShader("DefocusGather"));
        target->m_Frame->Defocus = std::move(pass);
    }
    if (meter) {
        auto pass = std::make_shared<MetalExposureMeter>();
        pass->Histogram = static_cast<const MetalFramebuffer&>(*meter->Histogram).m_Attachments;
        pass->Previous = static_cast<const MetalFramebuffer&>(*meter->Previous).m_Attachments;
        pass->Predecessor = meter->Predecessor;
        pass->Current = static_cast<const MetalFramebuffer&>(*meter->Current).m_Attachments;
        pass->Parameters = meter->Parameters;
        pass->Submitted = meter->Submitted;
        pass->Timing = meter->Timing;
        target->m_Frame->ExposureMeter = std::move(pass);
    }
    if (bloom) {
        auto& packet = *target->m_Frame;
        packet.BloomShader = std::static_pointer_cast<MetalShader>(Backend().LoadShader("BloomFilter"));
        packet.BloomIntensity = bloom->Intensity;
        packet.BloomMetrics = bloom->Timing;
        const auto guide = packet.OpticalGuide ? packet.OpticalGuide->Attachments : m_Frame->Attachments;
        const auto levels = bloom->Levels.size();
        Check(levels>0,"Empty bloom pyramid");
        auto plan = std::make_unique<MetalBloomProgram>();
        plan->View = &packet;
        plan->Guide = packet.OpticalGuide ? packet.OpticalGuide.get() : m_Frame.get();
        plan->Intensity = bloom->Intensity;
        plan->Required = bloom->BuildBloom ? 2*levels-1 : levels;
        plan->Steps.reserve(plan->Required);
        plan->Highlight = std::min<size_t>(2,levels-1);
        const auto& first = bloom->Levels.front();
        const auto& last = bloom->BuildBloom && levels>1 ? first.Up : bloom->Levels.back().Down;
        plan->Terminal = static_cast<const MetalFramebuffer&>(*last).m_Attachments->Targets[0].get();
        auto source = guide;
        auto append = [&](const Ref<Framebuffer>& output,
                          const std::shared_ptr<const MetalFramebufferAttachments>& fine, float mode) {
            const auto& targetAttachments = static_cast<const MetalFramebuffer&>(*output).m_Attachments;
            plan->Steps.push_back({source, fine, targetAttachments,
                bloom->FilterParameters(mode, source->Width, source->Height),
                source->Targets[0].get(), fine->Targets[0].get(), targetAttachments->Targets[0].get()});
            source = targetAttachments;
        };
        for (const auto& level : bloom->Levels)
            append(level.Down, source, source == guide ? 0.f : 1.f);
        if (bloom->BuildBloom)
            for (size_t i = bloom->Levels.size() - 1; i > 0; --i) {
                const auto& fine = bloom->Levels[i - 1];
                append(fine.Up, static_cast<const MetalFramebuffer&>(*fine.Down).m_Attachments, 2.f);
            }
        if (packet.Lens && packet.Lens->Flare) {
            auto& lens = *packet.Lens;
            lens.HighlightSource = plan->Steps.at(plan->Highlight).Output;
            plan->Flare = lens.Flare->Targets[0].get();
            if (lens.Parameters.Shape.w < 0.f) {
                const NS::UInteger columns = (lens.HighlightSource->Width + 3) / 4;
                const NS::UInteger rows = (lens.HighlightSource->Height + 3) / 4;
                plan->Instances = columns * rows * 4;
            }
        }
        packet.Glare = std::move(plan);
    }
    m_Frame->Readback = false;
    target->m_Frame->Exposure = exposure;
    target->m_Frame->World = std::move(m_Frame);
    auto& presentation = *target->m_Frame;
    using Inputs=MetalRenderer2DFrame::WorldInputs;
    presentation.Composition=std::make_unique<const Inputs>(Inputs{
        presentation.World.get(),presentation.OpticalGuide.get(),presentation.World->Attachments.get(),
        presentation.Attachments.get(),presentation.Lens ? presentation.Lens->Dirt.get() : nullptr,
        presentation.ColorLUT.get(),presentation.Lens && presentation.Lens->Presentation.Sensor.z!=0.f});
    if (presentation.ExposureMeter || presentation.Shutter || presentation.Defocus)
        presentation.CameraProgram = std::make_unique<const MetalCameraProgram>(presentation);
    m_SubmittedGeneration = true;
}
}
