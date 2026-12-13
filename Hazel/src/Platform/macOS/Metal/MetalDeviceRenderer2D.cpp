#include "MetalDevice.h"
#include "MetalSpatialScaler.h"
#include "MetalFXTemporal.h"
#include "MetalRenderer2DFrame.h"
#include "MetalFramebuffer.h"
#include "MetalShader.h"
#include "MetalComputePipeline.h"
#include "MetalAmbientOcclusion.h"
#include "MetalTemporalAA.h"
#include "Hazel/Renderer/Scene/SceneSubmission.h"
#include "Hazel/Renderer/Scene/Bloom.h"
#include "MetalExposureMeter.h"
#include "Hazel/Renderer/Drawing/Renderer2DQuad.h"
#include "Hazel/Renderer/Drawing/Renderer3DUniforms.h"
#include <algorithm>
#include <bitset>
#include <chrono>
#include <cstring>
#include <set>
#include <stdexcept>
#include <cstdio>
#include <cstdlib>

namespace Hazel {
namespace {
// Count, occupied words and one bit per local light. Match both shaders.
static_assert(MaxLocalLights == 320);
constexpr unsigned LightTileTexels = 3;
size_t ColorRow(uint32_t width) { return (width * 16 + 255) & ~size_t(255); }
size_t ScalarRow(uint32_t width) { return (size_t(width) * 4 + 255) & ~size_t(255); }
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
MTL::CompareFunction DepthFunction(const RasterState& raster)
{
    return !raster.DepthTest || raster.Compare == DepthCompare::Always ? MTL::CompareFunctionAlways :
        raster.Compare == DepthCompare::Less ? MTL::CompareFunctionLess : MTL::CompareFunctionLessEqual;
}
}
void MetalRenderer2DFrame::CollectAllocations(std::set<const MTL::Allocation*>& allocations) const
{
    for (const auto& target : Attachments->Targets) if (target) allocations.insert(target.get());
    for (const auto& buffer : Buffers) if (buffer) allocations.insert(buffer.get());
    for (const auto &pass : LocalLights) {
        if(pass->Tiles) allocations.insert(pass->Tiles.get());
    }
    for (const auto& draw : Draws) {
        if (draw.MeshVertices) allocations.insert(draw.MeshVertices.get());
        if (draw.MeshIndices) allocations.insert(draw.MeshIndices.get());
        for (const auto& texture : draw.Textures) if (texture) allocations.insert(texture->Texture.get());
    }
    if (OpaqueBeforeTransmission) OpaqueBeforeTransmission->CollectAllocations(allocations);
    if (TransmissionLighting) TransmissionLighting->CollectAllocations(allocations);
    if (TransmissionSnapshot)
        for (const auto& texture : TransmissionSnapshot->Targets)
            if (texture) allocations.insert(texture.get());
    if (AOSource) AOSource->CollectAllocations(allocations);
    if (ShadowSource) ShadowSource->CollectAllocations(allocations);
    if (SpotShadowSource) SpotShadowSource->CollectAllocations(allocations);
    if (PointShadowSource) PointShadowSource->CollectAllocations(allocations);
    if (AO)
        for (auto* texture : AO->Resources->Textures()) if (texture) allocations.insert(texture);
    if(Temporal) {
        for(auto history:{Temporal->Current,Temporal->Previous})if(history)
            for(auto target:history->Color->Targets)if(target)allocations.insert(target.get());
    }
    for (const auto& texture : ReflectionSamples) if (texture) allocations.insert(texture.get());
    if(TemporalSource)TemporalSource->CollectAllocations(allocations);
    if(MotionSource)MotionSource->CollectAllocations(allocations);
    if(CoverageSource)CoverageSource->CollectAllocations(allocations);
    if (ComputeSource) ComputeSource->CollectAllocations(allocations);
    for (const auto& pass : BloomPasses)
        allocations.insert(pass.Output->Targets[0].get());
    if (ExposureMeter)
        for (const auto& target : {ExposureMeter->Histogram, ExposureMeter->Previous, ExposureMeter->Current})
            allocations.insert(target->Targets[0].get());
    if (Defocus) {
        allocations.insert(Defocus->Tiles->Targets[0].get());
        allocations.insert(Defocus->DilatedTiles->Targets[0].get());
        allocations.insert(Defocus->Prefiltered->Targets[0].get());
        allocations.insert(Defocus->Layers->Targets[0].get());
        allocations.insert(Defocus->Layers->Targets[1].get());
    }
    if (Shutter)
        for (const auto& target : {Shutter->TileMax, Shutter->NeighborMax, Shutter->Filtered})
            allocations.insert(target->Targets[0].get());
    if (ColorLUT) allocations.insert(ColorLUT->Texture.get());
    if (Lens) {
        if (Lens->Flare) allocations.insert(Lens->Flare->Targets[0].get());
        if (Lens->Dirt) allocations.insert(Lens->Dirt->Texture.get());
    }
    if (OpticalGuide) OpticalGuide->CollectAllocations(allocations);
    else if (World) World->CollectAllocations(allocations);
    if (FXTemporal) allocations.insert(FXTemporal->Output());
    if (SpatialScaler) allocations.insert(SpatialScaler->Output());
    if (SpatialSource) SpatialSource->CollectAllocations(allocations);
    if (PlanarSource) PlanarSource->CollectAllocations(allocations);
    if (DisplaySource) DisplaySource->CollectAllocations(allocations);
}
void MetalRenderer2DFrame::MarkMipmapsSubmitted() const
{
    if (AOSource) AOSource->MarkMipmapsSubmitted();
    if (ShadowSource) ShadowSource->MarkMipmapsSubmitted();
    if (SpotShadowSource) SpotShadowSource->MarkMipmapsSubmitted();
    if (PointShadowSource) PointShadowSource->MarkMipmapsSubmitted();
    if (FXSubmitted) {
        FXSubmitted->store(true);
        FXTemporal->LastSubmitted = FXSubmitted;
    }
    if(Temporal)Temporal->Submitted->store(true);
    if (SpatialReflectionSubmitted) SpatialReflectionSubmitted->store(true);
    if (ExposureMeter) ExposureMeter->Submitted->store(true);
    if (ShutterSubmitted) ShutterSubmitted->store(true);
    if (OpaqueBeforeTransmission) OpaqueBeforeTransmission->MarkMipmapsSubmitted();
    if (TransmissionLighting) TransmissionLighting->MarkMipmapsSubmitted();
    if(TemporalSource)TemporalSource->MarkMipmapsSubmitted();
    if(MotionSource)MotionSource->MarkMipmapsSubmitted();
    if(CoverageSource)CoverageSource->MarkMipmapsSubmitted();
    if (ComputeSource) ComputeSource->MarkMipmapsSubmitted();
    if (OpticalGuide) OpticalGuide->MarkMipmapsSubmitted();
    else if (World) World->MarkMipmapsSubmitted();
    if (SpatialSource) SpatialSource->MarkMipmapsSubmitted();
    if (PlanarSource) PlanarSource->MarkMipmapsSubmitted();
    if (DisplaySource) DisplaySource->MarkMipmapsSubmitted();
    for (const auto& draw : Draws) for (const auto& texture : draw.Textures) if (texture) texture->MipsSubmitted = true;
}
void MetalRenderer2DFrame::ResolveAmbientOcclusionTimings()
{
    const bool audit = std::getenv("HAZEL_PAVILION_PASS_TIMING") != nullptr;
    for (auto& pass : LocalLights) {
        pass->Resolve();
        if (audit && pass->Timing && pass->Timing->Valid) {
            const auto& t = *pass->Timing;
            // Read the completed tile buffer only during profiling. A listed
            // light still has to pass range, cone and surface tests per sample.
            size_t listed = pass->Count;
            if (pass->Tiled) {
                constexpr unsigned words = MaxLocalLights / 32;
                std::array<uint32_t, words> visible{};
                for (size_t y = 0; y < pass->Tiles->height(); ++y) {
                    const auto* row = static_cast<const uint8_t*>(pass->TileStorage->contents()) + y * pass->RowBytes;
                    for (size_t x = 0; x < pass->Tiles->width() / LightTileTexels; ++x) {
                        std::array<uint32_t, words> mask;
                        std::memcpy(mask.data(), row + x * LightTileTexels * 16 + 8, sizeof(mask));
                        for (unsigned i = 0; i < words; ++i) visible[i] |= mask[i];
                    }
                }
                listed = 0;
                for (auto bits : visible) listed += std::bitset<32>(bits).count();
            }
            std::printf("PAV_LIGHT frame=%llu forward_ms=%.6f csm_ms=%.6f spot_ms=%.6f point_ms=%.6f cull_ms=%.6f upload_ms=%.6f candidates=%llu tiles=%llu dense=%llu lights=%u listed=%zu point_maps=%u tile_bytes=%zu\n",
                (unsigned long long)ProfileSerial,t.ForwardMilliseconds,t.ShadowMilliseconds,t.SpotShadowMilliseconds,
                t.PointShadowMilliseconds,t.CullMilliseconds,t.UploadMilliseconds,(unsigned long long)t.Candidates,
                (unsigned long long)t.Tiles,(unsigned long long)t.DenseTiles,pass->Count,listed,
                unsigned(pass->PointShadowed),size_t(pass->TileStorage->length()));
        }
    }
    if (VisibilityCounts) {
        const auto* counts = static_cast<const uint64_t*>(VisibilityCounts->contents());
        uint64_t samples = 0;
        unsigned draws = 0;
        for (size_t i = 0; i < Draws.size(); ++i)
            if (Draws[i].LocalLights) {
                samples += counts[i];
                ++draws;
            }
        std::printf("FORWARD_VISIBILITY frame=%llu pixels=%ux%u draws=%u samples_passed=%llu\n",
            (unsigned long long)ProfileSerial, Width, Height, draws, (unsigned long long)samples);
        VisibilityCounts.reset();
    }
    if (ReflectionTimestamps) {
        auto result = NS::RetainPtr(ReflectionTimestamps->resolveCounterRange(NS::Range::Make(0, 2)));
        if (result && result->length() == 2 * sizeof(MTL4::TimestampHeapEntry) && ReflectionTimestampFrequency) {
            MTL4::TimestampHeapEntry entries[2];
            std::memcpy(entries, result->bytes(), sizeof(entries));
            if (entries[0].timestamp && entries[1].timestamp >= entries[0].timestamp)
                std::printf("SSR_COMPOSITE_GPU frame=%llu pixels=%ux%u ms=%.6f\n",
                    (unsigned long long)ProfileSerial, Width, Height,
                    double(entries[1].timestamp - entries[0].timestamp) * 1000. / ReflectionTimestampFrequency);
        }
        ReflectionTimestamps.reset();
    }
    if (BloomCounters && BloomTimestampFrequency) {
        const auto count = 2 * (BloomPasses.size() + 1);
        const auto values = NS::RetainPtr(BloomCounters->resolveCounterRange(NS::Range::Make(0, count)));
        if (values && values->length() == count * sizeof(MTL4::TimestampHeapEntry)) {
            BloomTiming result;
            result.Valid = true;
            for (size_t i = 0; i <= BloomPasses.size(); ++i) {
                MTL4::TimestampHeapEntry entries[2];
                const auto* bytes = static_cast<const uint8_t*>(values->bytes());
                std::memcpy(entries, bytes + 2 * i * sizeof(entries[0]), sizeof(entries));
                const auto start = entries[0].timestamp, end = entries[1].timestamp;
                result.Valid &= start && end >= start;
                const auto phase = i == BloomPasses.size() ? 3 : int(BloomPasses[i].Parameters.x);
                if (end >= start)
                    result.Milliseconds[phase] += double(end - start) * 1000. / BloomTimestampFrequency;
                if (i < BloomPasses.size())
                    result.WorkingBytes += BloomPasses[i].Output->Targets[0]->allocatedSize();
            }
            if (result.Valid)
                *BloomMetrics = result;
        }
        BloomCounters.reset();
    }
    if (ExposureMeter) ExposureMeter->ResolveTiming();
    if (Defocus && Defocus->Counters && Defocus->TimestampFrequency) {
        std::array<MTL4::TimestampHeapEntry, 8> entries{};
        const auto values = NS::RetainPtr(Defocus->Counters->resolveCounterRange(NS::Range::Make(0, entries.size())));
        if (values && values->length() == sizeof(entries)) {
            std::memcpy(entries.data(), values->bytes(), sizeof(entries));
            DepthOfFieldTiming result;
            bool valid = true;
            for (size_t i = 0; i < result.Milliseconds.size(); ++i) {
                const auto start = entries[2 * i].timestamp, end = entries[2 * i + 1].timestamp;
                valid &= start && end > start;
                if (end > start)
                    result.Milliseconds[i] = double(end - start) * 1000. / Defocus->TimestampFrequency;
            }
            for (const auto& target : {Defocus->Tiles, Defocus->DilatedTiles, Defocus->Prefiltered, Defocus->Layers})
                for (const auto& texture : target->Targets)
                    if (texture) result.WorkingBytes += texture->allocatedSize();
            if (valid) *Defocus->Timing = result;
        }
        Defocus->Counters.reset();
    }
    if (Shutter && Shutter->Counters && Shutter->TimestampFrequency) {
        std::array<MTL4::TimestampHeapEntry, 6> entries{};
        const auto values = NS::RetainPtr(Shutter->Counters->resolveCounterRange(NS::Range::Make(0, entries.size())));
        if (values && values->length() == sizeof(entries)) {
            std::memcpy(entries.data(), values->bytes(), sizeof(entries));
            CameraMotionTiming result;
            bool valid = true;
            for (size_t i = 0; i < result.Milliseconds.size(); ++i) {
                const auto start = entries[2 * i].timestamp, end = entries[2 * i + 1].timestamp;
                valid &= start && end > start;
                if (end > start)
                    result.Milliseconds[i] = double(end - start) * 1000. / Shutter->TimestampFrequency;
            }
            for (const auto& target : {Shutter->TileMax, Shutter->NeighborMax, Shutter->Filtered})
                result.WorkingBytes += target->Targets[0]->allocatedSize();
            if (!World->Temporal)
                for (const auto& texture : World->MotionSource->Attachments->Targets)
                    if (texture) result.WorkingBytes += texture->allocatedSize();
            if (valid) *Shutter->Timing = result;
        }
        Shutter->Counters.reset();
    }
    if (Lens && Lens->Counters && Lens->TimestampFrequency) {
        MTL4::TimestampHeapEntry entries[2]{};
        const auto values = NS::RetainPtr(Lens->Counters->resolveCounterRange(NS::Range::Make(0, 2)));
        if (values && values->length() == sizeof(entries)) {
            std::memcpy(entries, values->bytes(), sizeof(entries));
            if (entries[0].timestamp && entries[1].timestamp > entries[0].timestamp)
                *Lens->Timing = {double(entries[1].timestamp - entries[0].timestamp) * 1000. / Lens->TimestampFrequency,
                    Lens->Flare->Targets[0]->allocatedSize()};
        }
        Lens->Counters.reset();
    }
    if(AO)AO->ResolveTimings();
    if (audit && World && BloomMetrics) {
        auto total=[](const auto& timing) {
            double sum = 0;
            if (timing) for (auto ms : timing->Milliseconds) sum += ms;
            return sum;
        };
        std::printf("PAV_OPTICS frame=%llu bloom_and_grade_ms=%.6f exposure_ms=%.6f dof_ms=%.6f shutter_ms=%.6f flare_ms=%.6f\n",
            (unsigned long long)ProfileSerial,total(BloomMetrics),
            ExposureMeter && ExposureMeter->Timing ? ExposureMeter->Timing->Milliseconds : 0.,
            Defocus ? total(Defocus->Timing) : 0.,Shutter ? total(Shutter->Timing) : 0.,
            Lens && Lens->Timing ? Lens->Timing->Milliseconds : 0.);
    }
    if(ShadowSource)ShadowSource->ResolveAmbientOcclusionTimings();
    if(PlanarSource)PlanarSource->ResolveAmbientOcclusionTimings();
    if(SpotShadowSource)SpotShadowSource->ResolveAmbientOcclusionTimings();
    if (PointShadowSource) PointShadowSource->ResolveAmbientOcclusionTimings();
    if(Temporal)Temporal->ResolveTimings();
    if (OpaqueBeforeTransmission) OpaqueBeforeTransmission->ResolveAmbientOcclusionTimings();
    if(TemporalSource)TemporalSource->ResolveAmbientOcclusionTimings();
    if(MotionSource)MotionSource->ResolveAmbientOcclusionTimings();
    if(OpticalGuide)OpticalGuide->ResolveAmbientOcclusionTimings();
    else if(World)World->ResolveAmbientOcclusionTimings();
    if (SpatialSource) SpatialSource->ResolveAmbientOcclusionTimings();
    if (DisplaySource) DisplaySource->ResolveAmbientOcclusionTimings();
    if(ComputeSource)ComputeSource->ResolveAmbientOcclusionTimings();
}
void MetalLocalLightPass::Resolve()
{
    if(Resolved || !Timing || !Counters || !Frequency)return;
    Resolved=true;
    auto values=NS::RetainPtr(Counters->resolveCounterRange(NS::Range::Make(0,10)));
    if(!values || values->length()!=10*sizeof(MTL4::TimestampHeapEntry))return;
    MTL4::TimestampHeapEntry entries[10];std::memcpy(entries,values->bytes(),sizeof(entries));
    if(!entries[2].timestamp || entries[3].timestamp<entries[2].timestamp)return;
    Timing->ForwardMilliseconds=double(entries[3].timestamp-entries[2].timestamp)*1000/double(Frequency);
    Timing->ShadowMilliseconds=0;
    if(Shadowed) {
        if(!entries[4].timestamp || entries[5].timestamp<entries[4].timestamp)return;
        Timing->ShadowMilliseconds=double(entries[5].timestamp-entries[4].timestamp)*1000/double(Frequency);
    }
    Timing->SpotShadowMilliseconds = 0;
    if (SpotShadowed) {
        if (!entries[6].timestamp || entries[7].timestamp < entries[6].timestamp) return;
        Timing->SpotShadowMilliseconds = double(entries[7].timestamp - entries[6].timestamp) * 1000 / double(Frequency);
    }
    Timing->PointShadowMilliseconds = 0;
    if (PointShadowed) {
        if (!entries[8].timestamp || entries[9].timestamp < entries[8].timestamp) return;
        Timing->PointShadowMilliseconds = double(entries[9].timestamp - entries[8].timestamp) * 1000 / double(Frequency);
    }
    Timing->CullMilliseconds=0;Timing->DenseTiles=0;Timing->Candidates=0;Timing->Tiles=0;
    if(Tiled) {
        if(!entries[0].timestamp || entries[1].timestamp<entries[0].timestamp)return;
        Timing->CullMilliseconds=double(entries[1].timestamp-entries[0].timestamp)*1000/double(Frequency);
        for(size_t y=0;y<Tiles->height();++y)for(size_t x=0;x<Tiles->width()/LightTileTexels;++x) {
            uint32_t count;std::memcpy(&count,static_cast<const uint8_t*>(TileStorage->contents())+y*RowBytes+x*LightTileTexels*16,4);
            Timing->Candidates+=count;Timing->DenseTiles+=count>64?1:0;++Timing->Tiles;
        }
    }
    Timing->LightBytes=Buffer->length();Timing->TileBytes=TileStorage->length();Timing->Valid=true;
}
void MetalRenderer2DFrame::Complete()
{
    ResolveAmbientOcclusionTimings();
    if (!Readback) return;
    // MetalDevice's ordered shared event has completed this submission.
    const auto* bytes = static_cast<const uint8_t*>(Buffers[0]->contents());
    const auto row = ColorRow(Width), idBase = row * Height, depthBase = idBase + ScalarRow(Width) * Height;
    auto& result = *Result;
    if (!FeedbackError->empty()) { result.Error = *FeedbackError; result.Completed = true; return; }
    if (EditorPicking) {
        for (size_t y = 0; y < Height; ++y) std::memcpy(CompletedEntity.data() + y * Width, bytes + y * ScalarRow(Width), size_t(Width) * 4);
        result.Entity = std::move(CompletedEntity); result.Completed = true; return;
    }
    for (size_t y = 0; y < Height; ++y) for (size_t x = 0; x < Width; ++x)
    {
        const auto pixel = y * Width + x;
        std::memcpy(&CompletedColor[pixel], bytes + y * row + x * 16, 16);
        std::memcpy(&CompletedEntity[pixel], bytes + idBase + y * ScalarRow(Width) + x * 4, 4);
        std::memcpy(&CompletedDepth[pixel], bytes + depthBase + y * ScalarRow(Width) + x * 4, 4);
    }
    result.Color = std::move(CompletedColor); result.Entity = std::move(CompletedEntity); result.Depth = std::move(CompletedDepth);
    result.Completed = true;
}
std::shared_ptr<const FramebufferReadback> MetalDevice::SubmitRenderer2DFrame(const std::shared_ptr<MetalRenderer2DFrame>& quad)
{
    Check(!m_Stopped, "Metal device is stopped");
    Check(quad && quad->Width && quad->Height && quad->Width <= 4096 && quad->Height <= 4096 && uint64_t(quad->Width) * quad->Height <= 8388608 &&
        quad->Attachments, "Unsupported Renderer2D frame extent/attachments");
    auto pool = NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    Poll();
    { std::lock_guard<std::mutex> lock(m_Observer->Mutex);
      Check(m_Observer->Value.Errors == 0, "Metal queue reported an earlier submission error"); }
    auto& slot = m_Frames[m_Next];
    if (slot.Pending) { std::lock_guard<std::mutex> lock(m_Observer->Mutex); ++m_Observer->Value.SkippedBusy; return {}; }
    Check(!quad->Result, "Cannot resubmit an already encoded quad frame");
    slot.Renderer2DCursor = 0;slot.LocalLightCursor=0;
    try { PrepareRenderer2DFrame(quad); slot.Renderer2DBuffers.resize(slot.Renderer2DCursor); Account(quad.get(), true); }
    catch (...) { slot.Renderer2DBuffers.clear(); Account(); throw; }
    const auto serial = m_Serial + 1;
    auto result = std::make_shared<FramebufferReadback>();
    result->Serial = serial; result->Width = quad->Width; result->Height = quad->Height;
    if (quad->Readback) {
        quad->CompletedColor.resize(quad->Width * quad->Height);
        quad->CompletedEntity.resize(quad->CompletedColor.size()); quad->CompletedDepth.resize(quad->CompletedColor.size());
    }
    auto options = NS::TransferPtr(MTL4::CommitOptions::alloc()->init());
    auto observer = m_Observer;
    auto feedbackDone = quad->Feedback;
    auto feedbackError = quad->FeedbackError;
    const bool trace=m_Trace;
    options->addFeedbackHandler(MTL4::CommitFeedbackHandlerFunction([observer, feedbackDone, feedbackError, trace, serial](MTL4::CommitFeedback* feedback) {
        if(trace)std::fprintf(stderr,"M3_OFFSCREEN_FEEDBACK frame=%llu gpu_start=%.9f gpu_end=%.9f\n",
            (unsigned long long)serial,feedback->GPUStartTime(),feedback->GPUEndTime());
        std::lock_guard<std::mutex> lock(observer->Mutex); ++observer->Value.Feedbacks;
        if (auto* error = feedback->error()) { ++observer->Value.Errors; observer->Value.Error = error->localizedDescription()->utf8String(); *feedbackError = observer->Value.Error; }
        feedbackDone->store(true);
        observer->Changed.notify_all();
    }));
    slot.Allocator->reset(); // Poll proved completion before this slot can be selected.
    m_Commands->beginCommandBuffer(slot.Allocator.get());
    m_Commands->useResidencySet(quad->Residency.get());
    EncodeRenderer2DFrame(quad);
    m_Commands->endCommandBuffer();
    quad->Result = result; slot.Quad = quad; slot.Completion.reset();
    const MTL4::CommandBuffer* buffers[] = {m_Commands.get()};
    m_Queue->commit(buffers, 1, options.get()); quad->MarkMipmapsSubmitted(); m_Queue->signalEvent(m_Completed.get(), serial);
    slot.Pending = true;
    { std::lock_guard<std::mutex> lock(m_Observer->Mutex);
      auto& s = m_Observer->Value; ++s.Submitted; ++s.InFlight;
      s.PeakInFlight = std::max(s.PeakInFlight, s.InFlight); if (slot.Serial) ++s.SlotReuses; }
    slot.Serial = serial; m_Serial = serial; m_Next = (m_Next + 1) % m_Frames.size(); Account();
    return result;
}
NS::SharedPtr<MTL::Buffer> MetalDevice::AcquireRenderer2DBuffer(size_t bytes, const void* data)
{
    auto& slot = m_Frames[m_Next];
    Check(!slot.Pending && bytes, "Renderer2D storage reuse requires a retired frame slot");
    if (slot.Renderer2DCursor == slot.Renderer2DBuffers.size()) slot.Renderer2DBuffers.emplace_back();
    auto& buffer = slot.Renderer2DBuffers[slot.Renderer2DCursor++];
    const bool reuse = buffer && buffer->length() >= bytes && buffer->length() / 4 <= bytes;
    if (!reuse) {
        CheckMemoryGrowth("frame-slot buffer");
        if (bytes > m_Device->maxBufferLength())
            throw MetalMemoryAdmissionError("Renderer2D frame-slot buffer exceeds Metal maxBufferLength");
        auto replacement = NS::TransferPtr(m_Device->newBuffer(bytes, MTL::ResourceStorageModeShared));
        if (!replacement)
            throw MetalMemoryAdmissionError("Metal could not allocate a " + std::to_string(bytes) + "-byte frame-slot buffer");
        buffer = std::move(replacement);
    }
    if (data) std::memcpy(buffer->contents(), data, bytes);
    { std::lock_guard<std::mutex> lock(m_Observer->Mutex);
      if (reuse) ++m_Observer->Value.BufferReuses; else ++m_Observer->Value.BufferAllocations; }
    return buffer;
}
NS::SharedPtr<MTL::DepthStencilState> MetalDevice::GetDepthState(const RasterState& raster)
{
    const auto compare = DepthFunction(raster);
    const bool write = raster.DepthTest && raster.DepthWrite;
    const size_t key = (compare == MTL::CompareFunctionLess ? 0 :
                        compare == MTL::CompareFunctionLessEqual ? 2 : 4) + size_t(write);
    auto& state = m_DepthStates[key];
    if (!state) {
        auto descriptor = NS::TransferPtr(MTL::DepthStencilDescriptor::alloc()->init());
        descriptor->setDepthCompareFunction(compare);
        descriptor->setDepthWriteEnabled(write);
        auto candidate = NS::TransferPtr(m_Device->newDepthStencilState(descriptor.get()));
        Check(bool(candidate), "Cannot allocate Metal depth state");
        state = std::move(candidate);
        if (m_Trace) std::printf("METAL_DEPTH_STATE created=%zu\n", key);
    }
    return state;
}
void MetalDevice::PrepareDefocus(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    auto& pass = *frame->Defocus;
    const auto* world = &frame->OpticalInputs();
    auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    table->setInitializeBindings(true);
    table->setMaxBufferBindCount(6);
    table->setMaxTextureBindCount(9);
    table->setMaxSamplerStateBindCount(9);
    NS::Error* error = nullptr;
    if (pass.Timing) {
        auto counters = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
        counters->setType(MTL4::CounterHeapTypeTimestamp);
        counters->setCount(8);
        pass.Counters = NS::TransferPtr(m_Device->newCounterHeap(counters.get(), &error));
        if (pass.Counters) pass.Counters->invalidateCounterRange(NS::Range::Make(0, 8));
        pass.TimestampFrequency = m_Device->queryTimestampFrequency();
    }
    for (size_t i = 0; i < pass.Arguments.size(); ++i) {
        auto& arguments = pass.Arguments[i];
        arguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        Check(bool(arguments), "Cannot allocate defocus arguments");
        auto params = pass.Parameters;
        params.Lens.w = i == 1 || (i == 2 && frame->DefocusFallbackSampler) ? 1.f : 0.f;
        params.Gather.y = frame->DefocusFallbackSampler ? 1.f : 0.f;
        params.Gather.z = frame->Shutter ? (frame->DefocusFallbackSampler ? 2.f : 1.f) : 0.f;
        const auto bytes = i == 3 ? sizeof(params) : sizeof(glm::vec4) * (i == 2 ? 2 : 1);
        auto uniform = AcquireRenderer2DBuffer(bytes, &params);
        arguments->setAddress(uniform->gpuAddress(), 5);
        frame->Residency->addAllocation(uniform.get());
        frame->Buffers.push_back(std::move(uniform));
    }
    pass.Arguments[0]->setTexture(world->Targets[2]->gpuResourceID(), 0);
    pass.Arguments[1]->setTexture(pass.Tiles->Targets[0]->gpuResourceID(), 0);
    pass.Arguments[0]->setSamplerState(frame->OutputSampler->gpuResourceID(), 0);
    pass.Arguments[1]->setSamplerState(frame->OutputSampler->gpuResourceID(), 0);
    pass.Arguments[2]->setTexture(world->Targets[0]->gpuResourceID(), 0);
    pass.Arguments[2]->setTexture(world->Targets[2]->gpuResourceID(), 1);
    pass.Arguments[2]->setTexture(pass.DilatedTiles->Targets[0]->gpuResourceID(), 2);
    pass.Arguments[3]->setTexture(pass.Prefiltered->Targets[0]->gpuResourceID(), 0);
    pass.Arguments[3]->setTexture(pass.DilatedTiles->Targets[0]->gpuResourceID(), 2);
    const auto& sampler = frame->DefocusFallbackSampler ? frame->DefocusFallbackSampler : frame->LinearClampSampler;
    pass.Arguments[2]->setSamplerState(sampler->gpuResourceID(), 0);
    pass.Arguments[2]->setSamplerState(frame->OutputSampler->gpuResourceID(), 1);
    pass.Arguments[2]->setTexture((frame->Shutter ? frame->Shutter->Filtered.get() : world)->Targets[0]->gpuResourceID(), 8);
    pass.Arguments[2]->setSamplerState(sampler->gpuResourceID(), 8);
    pass.Arguments[3]->setSamplerState(sampler->gpuResourceID(), 0);
    for (const auto& target : {pass.Tiles, pass.DilatedTiles, pass.Prefiltered, pass.Layers})
        for (const auto& texture : target->Targets)
            if (texture) frame->Residency->addAllocation(texture.get());
}

void MetalDevice::EncodeDefocus(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    const auto& pass = *frame->Defocus;
    const std::array outputs{pass.Tiles, pass.DilatedTiles, pass.Prefiltered, pass.Layers};
    const std::array shaders{pass.TileShader, pass.TileShader, pass.PrefilterShader, pass.GatherShader};
    for (size_t stage = 0; stage < outputs.size(); ++stage) {
        const auto& output = outputs[stage];
        auto spec = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
        spec->setRenderTargetWidth(output->Width);
        spec->setRenderTargetHeight(output->Height);
        for (unsigned i = 0; i < (stage == 3 ? 2u : 1u); ++i) {
            auto* color = spec->colorAttachments()->object(i);
            color->setTexture(output->Targets[i].get());
            color->setLoadAction(MTL::LoadActionDontCare);
            color->setStoreAction(MTL::StoreActionStore);
        }
        auto* render = m_Commands->renderCommandEncoder(spec.get());
        Check(render != nullptr, "Cannot encode depth of field");
        // Respect the previous frame's reads of these view-local attachments.
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageAll, MTL4::VisibilityOptionDevice);
        render->setRenderPipelineState(shaders[stage]->Pipeline());
        render->setArgumentTable(pass.Arguments[stage].get(), MTL::RenderStageFragment);
        auto* counters = pass.Counters.get();
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, stage * 2);
        render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, stage * 2 + 1);
        render->endEncoding();
    }
}

void MetalDevice::PrepareShutter(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    auto& pass = *frame->Shutter;
    const auto* world = &frame->OpticalInputs();
    const auto& vectors = frame->World->MotionSource->Attachments;
    const std::array inputTiles{(frame->OpticalGuide ? frame->OpticalGuide : frame->World)->Attachments, pass.TileMax, pass.NeighborMax};
    auto spec = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    spec->setInitializeBindings(true);
    spec->setMaxBufferBindCount(6);
    spec->setMaxTextureBindCount(6);
    spec->setMaxSamplerStateBindCount(5);
    NS::Error* error = nullptr;
    if (pass.Timing) {
        auto counters = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
        counters->setType(MTL4::CounterHeapTypeTimestamp);
        counters->setCount(6);
        pass.Counters = NS::TransferPtr(m_Device->newCounterHeap(counters.get(), &error));
        if (pass.Counters) pass.Counters->invalidateCounterRange(NS::Range::Make(0, 6));
        pass.TimestampFrequency = m_Device->queryTimestampFrequency();
    }
    for (size_t i = 0; i < pass.Arguments.size(); ++i) {
        auto& args = pass.Arguments[i];
        args = NS::TransferPtr(m_Device->newArgumentTable(spec.get(), &error));
        Check(bool(args), "Cannot allocate shutter bindings");
        auto parameters = pass.Parameters;
        parameters.Shutter.w = float(i);
        auto uniform = AcquireRenderer2DBuffer(sizeof(parameters), &parameters);
        args->setAddress(uniform->gpuAddress(), 5);
        MTL::Texture* inputs[]{world->Targets[0].get(), world->Targets[2].get(), world->Targets[1].get(),
            vectors->Targets[0].get(), vectors->Targets[1].get(), inputTiles[i]->Targets[0].get()};
        for (size_t slot = 0; slot < std::size(inputs); ++slot) {
            args->setTexture(inputs[slot]->gpuResourceID(), slot);
            frame->Residency->addAllocation(inputs[slot]);
        }
        args->setSamplerState(frame->OutputSampler->gpuResourceID(), 4);
        frame->Residency->addAllocation(uniform.get());
        frame->Buffers.push_back(std::move(uniform));
    }
    frame->Residency->addAllocation(pass.Filtered->Targets[0].get());
}

void MetalDevice::EncodeShutter(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    const auto& pass = *frame->Shutter;
    const std::array outputs{pass.TileMax, pass.NeighborMax, pass.Filtered};
    for (size_t i = 0; i < outputs.size(); ++i) {
        const auto& output = outputs[i];
        auto spec = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
        spec->setRenderTargetWidth(output->Width);
        spec->setRenderTargetHeight(output->Height);
        auto* color = spec->colorAttachments()->object(0);
        color->setTexture(output->Targets[0].get());
        color->setLoadAction(MTL::LoadActionDontCare);
        color->setStoreAction(MTL::StoreActionStore);
        auto* render = m_Commands->renderCommandEncoder(spec.get());
        Check(render != nullptr, "Cannot encode global shutter reconstruction");
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageAll, MTL4::VisibilityOptionDevice);
        render->setRenderPipelineState(pass.Shader->Pipeline());
        render->setArgumentTable(pass.Arguments[i].get(), MTL::RenderStageFragment);
        auto* counters = pass.Counters.get();
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, i * 2);
        render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, i * 2 + 1);
        render->endEncoding();
    }
}

void MetalDevice::PrepareRenderer2DFrame(const std::shared_ptr<MetalRenderer2DFrame>& quad)
{
    if (quad->OpaqueBeforeTransmission) PrepareRenderer2DFrame(quad->OpaqueBeforeTransmission);
    if (quad->TransmissionLighting) PrepareRenderer2DFrame(quad->TransmissionLighting);
    if(quad->TemporalSource)PrepareRenderer2DFrame(quad->TemporalSource);
    if(quad->MotionSource)PrepareRenderer2DFrame(quad->MotionSource);
    if(quad->CoverageSource)PrepareRenderer2DFrame(quad->CoverageSource);
    if (quad->AOSource) PrepareRenderer2DFrame(quad->AOSource);
    if (quad->ShadowSource) PrepareRenderer2DFrame(quad->ShadowSource);
    if (quad->SpotShadowSource) PrepareRenderer2DFrame(quad->SpotShadowSource);
    if (quad->PointShadowSource) PrepareRenderer2DFrame(quad->PointShadowSource);
    if (quad->ComputeSource) PrepareRenderer2DFrame(quad->ComputeSource);
    if (quad->OpticalGuide) PrepareRenderer2DFrame(quad->OpticalGuide);
    else if (quad->World) PrepareRenderer2DFrame(quad->World);
    if (quad->SpatialSource) PrepareRenderer2DFrame(quad->SpatialSource);
    if (quad->PlanarSource) PrepareRenderer2DFrame(quad->PlanarSource);
    if (quad->DisplaySource) PrepareRenderer2DFrame(quad->DisplaySource);
    NS::Error* error = nullptr;
    Check(quad->Attachments && quad->Attachments->Width == quad->Width && quad->Attachments->Height == quad->Height,
        "Framebuffer generation does not match submitted extent");
    auto residency = NS::TransferPtr(MTL::ResidencySetDescriptor::alloc()->init());
    residency->setInitialCapacity(32);
    quad->Residency = NS::TransferPtr(m_Device->newResidencySet(residency.get(), &error));
    Check(bool(quad->Residency), "Cannot allocate quad residency set");
    for (const auto& target : quad->Attachments->Targets)
    {
        if (!target) continue;
        Check(target && target->device() == m_Device.get(), "Framebuffer attachment belongs to a different device");
        quad->Residency->addAllocation(target.get());
    }
    const auto colorRow = ColorRow(quad->Width), idBase = colorRow * quad->Height, depthBase = idBase + ScalarRow(quad->Width) * quad->Height;
    quad->Buffers.push_back(quad->Readback ? AcquireRenderer2DBuffer(quad->EditorPicking ? ScalarRow(quad->Width) * quad->Height : depthBase + ScalarRow(quad->Width) * quad->Height) : NS::SharedPtr<MTL::Buffer>{});
    uint32_t indexCount = 6;
    for (const auto& draw : quad->Draws) if (!draw.IndexedMesh) indexCount = std::max(indexCount, draw.Count);
    std::vector<uint32_t> indices(indexCount);
    for (uint32_t q = 0; q < indexCount / 6; ++q) for (uint32_t i = 0; i < 6; ++i)
        indices[q * 6 + i] = q * 4 + Renderer2DQuadIndices[i];
    quad->Buffers.push_back(AcquireRenderer2DBuffer(indices.size() * sizeof(uint32_t), indices.data()));
    quad->ProfileSerial = m_Serial + 1;
    if (!quad->LocalLights.empty() && std::getenv("HAZEL_PROFILE_FORWARD_VISIBILITY")) {
        const std::vector<uint64_t> initial(quad->Draws.size(), 0);
        quad->VisibilityCounts = AcquireRenderer2DBuffer(initial.size() * sizeof(uint64_t), initial.data());
        quad->Residency->addAllocation(quad->VisibilityCounts.get());
        quad->Buffers.push_back(quad->VisibilityCounts);
    }
    if (quad->OpaqueDrawCount) {
        auto desc=NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
        desc->setTextureType(MTL::TextureType2DMultisample);
        desc->setStorageMode(MTL::StorageModeMemoryless);
        desc->setUsage(MTL::TextureUsageRenderTarget);
        desc->setWidth(quad->Width); desc->setHeight(quad->Height);
        desc->setSampleCount(quad->OpaqueSamples);
        for (size_t i=0;i<quad->OpaqueAttachments.size();++i) {
            desc->setPixelFormat(quad->Attachments->Targets[i == 0 ? 0 : 2]->pixelFormat());
            quad->OpaqueAttachments[i]=NS::TransferPtr(m_Device->newTexture(desc.get()));
            Check(bool(quad->OpaqueAttachments[i]),"Cannot allocate multisampled world attachment");
            // The packet retains this tile-only attachment through completion. It has no backing allocation.
        }
    }
    if (quad->Reflections && quad->Reflections->Options.w == 4) {
        Check(m_Device->supportsFamily(MTL::GPUFamilyApple4) && m_Device->supportsTextureSampleCount(4) &&
            m_Device->areProgrammableSamplePositionsSupported() && m_Device->supports32BitMSAA(),
            "Pavilion tile reflection study requires programmable 4x FP32 MSAA");
        auto descriptor = NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
        descriptor->setTextureType(MTL::TextureType2DMultisample);
        descriptor->setStorageMode(MTL::StorageModeMemoryless);
        descriptor->setUsage(MTL::TextureUsageRenderTarget);
        descriptor->setWidth(quad->Width);
        descriptor->setHeight(quad->Height);
        descriptor->setSampleCount(4);
        const MTL::PixelFormat formats[] = {MTL::PixelFormatRGBA32Float, MTL::PixelFormatR32Sint};
        for (size_t i = 0; i < quad->ReflectionSamples.size(); ++i) {
            descriptor->setPixelFormat(formats[i]);
            quad->ReflectionSamples[i] = NS::TransferPtr(m_Device->newTexture(descriptor.get()));
            Check(bool(quad->ReflectionSamples[i]), "Cannot allocate memoryless reflection samples");
        }
    }
    if (m_Trace && quad->Reflections) {
        auto counter = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
        counter->setType(MTL4::CounterHeapTypeTimestamp);
        counter->setCount(2);
        quad->ReflectionTimestamps = NS::TransferPtr(m_Device->newCounterHeap(counter.get(), &error));
        quad->ReflectionTimestampFrequency = m_Device->queryTimestampFrequency();
        if (quad->ReflectionTimestamps)
            quad->ReflectionTimestamps->invalidateCounterRange(NS::Range::Make(0, 2));
    }
    auto args = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    args->setInitializeBindings(true); args->setMaxBufferBindCount(17);
    using namespace Renderer3DUniforms::ForwardMetalBindings;
    args->setMaxTextureBindCount(TextureCount);
    args->setMaxSamplerStateBindCount(DynamicSamplerCount);
    for (auto &pass:quad->LocalLights) {
        pass->Shadowed=bool(quad->ShadowSource);
        pass->SpotShadowed=bool(quad->SpotShadowSource);
        pass->PointShadowed=bool(quad->PointShadowSource);
        const auto lightStart=std::chrono::steady_clock::now();
        pass->Buffer=AcquireRenderer2DBuffer(pass->Lights->size(),pass->Lights->data());
        quad->Buffers.push_back(pass->Buffer);quad->Residency->addAllocation(pass->Buffer.get());
        const unsigned tx=(quad->Width+pass->TileSize-1)/pass->TileSize,ty=(quad->Height+pass->TileSize-1)/pass->TileSize;
        auto descriptor=NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
        descriptor->setTextureType(MTL::TextureType2D);descriptor->setPixelFormat(MTL::PixelFormatRGBA32Uint);
        descriptor->setWidth(pass->Tiled?tx*LightTileTexels:1);descriptor->setHeight(pass->Tiled?ty:1);
        descriptor->setStorageMode(MTL::StorageModeShared);descriptor->setUsage(MTL::TextureUsageShaderRead|MTL::TextureUsageShaderWrite);
        const size_t alignment=m_Device->minimumLinearTextureAlignmentForPixelFormat(MTL::PixelFormatRGBA32Uint);
        const size_t row=(descriptor->width()*16+alignment-1)/alignment*alignment;
        auto storage=AcquireRenderer2DBuffer(row*descriptor->height());
        pass->TileStorage=storage;pass->RowBytes=row;
        pass->Tiles=NS::TransferPtr(storage->newTexture(descriptor.get(),0,row));
        Check(bool(pass->Tiles),"Cannot allocate local light tile storage");
        quad->Buffers.push_back(storage);quad->Residency->addAllocation(storage.get());quad->Residency->addAllocation(pass->Tiles.get());
        if(pass->Timing) {
            auto &slot=m_Frames[m_Next];
            if(slot.LocalLightCursor==slot.LocalLightCounters.size()) {
                auto counters=NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
                counters->setType(MTL4::CounterHeapTypeTimestamp);counters->setCount(10);
                slot.LocalLightCounters.push_back(NS::TransferPtr(m_Device->newCounterHeap(counters.get(),&error)));
            }
            pass->Counters=slot.LocalLightCounters[slot.LocalLightCursor++];
            Check(bool(pass->Counters),"Cannot allocate local lighting timestamps");
            pass->Counters->invalidateCounterRange(NS::Range::Make(0,10));pass->Frequency=m_Device->queryTimestampFrequency();
        }
        if(pass->Tiled) {
            auto table=NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
            table->setInitializeBindings(true);table->setMaxBufferBindCount(3);table->setMaxTextureBindCount(1);
            pass->Arguments=NS::TransferPtr(m_Device->newArgumentTable(table.get(),&error));
            Check(bool(pass->Arguments),"Cannot allocate local light culling arguments");
            auto camera=AcquireRenderer2DBuffer(pass->Camera.size(),pass->Camera.data());
            struct {glm::uvec4 Size;glm::vec4 Viewport;} extent{{quad->Width,quad->Height,tx,ty},glm::vec4(pass->Viewport)};
            auto constants=AcquireRenderer2DBuffer(sizeof(extent),&extent);
            pass->Arguments->setAddress(pass->Buffer->gpuAddress(),0);
            pass->Arguments->setAddress(camera->gpuAddress(),1);pass->Arguments->setAddress(constants->gpuAddress(),2);
            pass->Arguments->setTexture(pass->Tiles->gpuResourceID(),0);
            for(auto buffer:{camera,constants}){quad->Residency->addAllocation(buffer.get());quad->Buffers.push_back(buffer);}
        }
        if(pass->Timing)pass->Timing->UploadMilliseconds+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-lightStart).count();
    }
    std::set<MTL::Texture*> textures;
    for (auto& draw : quad->Draws)
    {
        if (draw.IndexedMesh)
        {
            auto vertex = NS::TransferPtr(m_Device->newArgumentTable(args.get(), &error));
            auto fragment = NS::TransferPtr(m_Device->newArgumentTable(args.get(), &error));
            Check(bool(vertex) && bool(fragment), "Cannot allocate indexed draw argument tables");
            std::vector<uint8_t> upload;
            std::array<size_t, 8> offsets{};
            for (size_t binding = 0; binding < draw.Uniforms.size(); ++binding) if (!draw.Uniforms[binding].empty()) {
                offsets[binding] = upload.size();
                upload.insert(upload.end(), draw.Uniforms[binding].begin(), draw.Uniforms[binding].end());
                upload.resize((upload.size() + 255) & ~size_t(255));
            }
            const size_t materialOffset = upload.size();
            if (draw.LocalLights)
            {
                constexpr size_t mapCount = ForwardMaterialTextureCount;
                std::array<MTL::ResourceID, 2 * mapCount> handles{};
                for (size_t role = 0; role < mapCount; ++role)
                {
                    const auto& image = draw.Textures[MaterialTextureUnits[role]];
                    Check(bool(image), "Forward draw is missing a material map or its default");
                    handles[role] = image->Texture->gpuResourceID();
                    handles[mapCount + role] = image->Sampler->gpuResourceID();
                }
                const auto* bytes = reinterpret_cast<const uint8_t*>(handles.data());
                upload.insert(upload.end(), bytes, bytes + sizeof(handles));
            }
            Check(!upload.empty(), "Indexed draw has no captured uniforms");
            auto buffer = AcquireRenderer2DBuffer(upload.size(), upload.data());
            for (size_t binding = 0; binding < draw.Uniforms.size(); ++binding) if (!draw.Uniforms[binding].empty()) {
                vertex->setAddress(buffer->gpuAddress() + offsets[binding], binding);
                fragment->setAddress(buffer->gpuAddress() + offsets[binding], binding);
            }
            for (auto resource : {draw.MeshVertices, draw.MeshIndices}) if (resource) {
                Check(resource->device() == m_Device.get(), "Mesh buffer belongs to another device");
                quad->Residency->addAllocation(resource.get());
            }
            if (draw.LocalLights) {
                fragment->setAddress(draw.LocalLights->Buffer->gpuAddress(),7);
                fragment->setAddress(buffer->gpuAddress() + materialOffset, MaterialDescriptorBuffer);
                fragment->setTexture(draw.LocalLights->Tiles->gpuResourceID(), LightTiles);
            }
            if (draw.MeshVertices) vertex->setAddress(draw.MeshVertices->gpuAddress(), 16);
            for (size_t binding = 0; binding < DrawTextures; ++binding) if (auto texture = draw.Textures[binding]) {
                Check(texture->Texture->device() == m_Device.get(), "Material texture belongs to another device");
                if (textures.insert(texture->Texture.get()).second) quad->Residency->addAllocation(texture->Texture.get());
                if (draw.LocalLights && std::find(MaterialTextureUnits.begin(), MaterialTextureUnits.end(),
                                                  binding) != MaterialTextureUnits.end())
                    continue;
                fragment->setTexture(texture->Texture->gpuResourceID(), binding);
                if (binding < DynamicSamplerCount) fragment->setSamplerState(texture->Sampler->gpuResourceID(), binding);
            }
            if(draw.LocalLights && draw.Textures[0]) {
                const std::shared_ptr<MetalRenderer2DFrame> producers[]{
                    quad->ShadowSource, quad->SpotShadowSource, quad->PointShadowSource};
                const unsigned bindings[]{DirectionalShadow, SpotShadow, PointShadow};
                for (unsigned i=0; i<std::size(bindings); ++i) {
                    const auto owner=producers[i] ? producers[i]->Attachments : quad->BorrowedShadows[i];
                    auto texture=owner ? owner->Targets[2] : draw.Textures[0]->Texture;
                    fragment->setTexture(texture->gpuResourceID(),bindings[i]);
                    if (owner) quad->Residency->addAllocation(texture.get());
                }
            }
            if(draw.MeshVertices && draw.Textures[0]) {
                auto aoTexture=draw.Textures[0]->Texture;
                if(quad->AO) {
                    const auto& r=*quad->AO->Resources;
                    const auto debug=quad->AO->DebugView;
                    aoTexture=debug==2?r.Raw:debug==3?r.Edges:debug==4?r.Depth:(r.Upsampled ? r.Upsampled : r.Visibility);
                }
                fragment->setTexture(aoTexture->gpuResourceID(), ScreenAO);
            }
            if (draw.Shader->Artifact().Name=="TransmissionResolve") {
                Check(quad->TransmissionSnapshot && quad->TransmissionLighting, "Optical resolve inputs are missing");
                const auto& background=quad->TransmissionSnapshot->Targets;
                const auto& surface=quad->TransmissionLighting->Attachments->Targets;
                MTL::Texture* inputs[]{background[0].get(), background[2].get(), surface[0].get(),
                    surface[3].get(), surface[5].get(), surface[2].get(), surface[1].get()};
                const unsigned slots[]{1,2,3,4,6,7,9};
                for (unsigned i=0; i<std::size(inputs); ++i) {
                    auto* texture=inputs[i];
                    fragment->setTexture(texture->gpuResourceID(),slots[i]);
                    quad->Residency->addAllocation(texture);
                }
            }
            draw.DepthState = GetDepthState(draw.Raster);
            quad->Buffers.push_back(std::move(buffer));
            quad->Arguments.push_back(std::move(vertex)); quad->Arguments.push_back(std::move(fragment));
            continue;
        }
        const auto descriptorOffset = (256 + draw.Vertices.size() + 255) & ~size_t(255);
        std::vector<uint8_t> upload(descriptorOffset + 512); // aligned immutable camera, vertex and descriptor slices
        std::memcpy(upload.data(), &draw.Camera, sizeof(draw.Camera));
        std::memcpy(upload.data() + 256, draw.Vertices.data(), draw.Vertices.size());
        std::array<MTL::ResourceID, 64> handles;
        for (size_t i = 0; i < 32; ++i)
        {
            const auto& texture = draw.Textures[i];
            Check(texture && texture->Texture->device() == m_Device.get(), "Quad texture belongs to a different device");
            handles[i] = texture->Texture->gpuResourceID(); handles[32 + i] = texture->Sampler->gpuResourceID();
            if (textures.insert(texture->Texture.get()).second) quad->Residency->addAllocation(texture->Texture.get());
        }
        static_assert(sizeof(handles) == 512, "Qualified tier-2 descriptor ABI");
        std::memcpy(upload.data() + descriptorOffset, handles.data(), sizeof(handles));
        auto buffer = AcquireRenderer2DBuffer(upload.size(), upload.data());
        auto vertex = NS::TransferPtr(m_Device->newArgumentTable(args.get(), &error));
        auto fragment = NS::TransferPtr(m_Device->newArgumentTable(args.get(), &error));
        Check(bool(buffer) && bool(vertex) && bool(fragment), "Cannot allocate immutable quad draw version");
        vertex->setAddress(buffer->gpuAddress(), 0); vertex->setAddress(buffer->gpuAddress() + 256, 16);
        if (draw.Shader->Artifact().Name == "Renderer2D_Quad")
            fragment->setAddress(buffer->gpuAddress() + descriptorOffset, 0);
        else if (draw.Shader->Artifact().Name == "Renderer2D_Text") {
            fragment->setTexture(draw.Textures[0]->Texture->gpuResourceID(), 0);
            fragment->setSamplerState(draw.Textures[0]->Sampler->gpuResourceID(), 0);
        }
        draw.DepthState = GetDepthState(draw.Raster);
        quad->Buffers.push_back(std::move(buffer));
        quad->Arguments.push_back(std::move(vertex)); quad->Arguments.push_back(std::move(fragment));
    }
    for (size_t i = quad->Readback ? 0 : 1; i < quad->Buffers.size(); ++i) {
        Check(bool(quad->Buffers[i]), "Cannot allocate quad buffer"); quad->Residency->addAllocation(quad->Buffers[i].get());
    }
    if (quad->SpatialSource) {
        auto sampler = NS::TransferPtr(MTL::SamplerDescriptor::alloc()->init());
        sampler->setMinFilter(MTL::SamplerMinMagFilterLinear);
        sampler->setMagFilter(MTL::SamplerMinMagFilterLinear);
        sampler->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
        sampler->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        quad->SpatialSampler = NS::TransferPtr(m_Device->newSamplerState(sampler.get()));
        auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
        table->setInitializeBindings(true); table->setMaxTextureBindCount(4); table->setMaxSamplerStateBindCount(4); table->setMaxBufferBindCount(6);
        quad->SpatialArguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        Check(bool(quad->SpatialSampler) && bool(quad->SpatialArguments), "Cannot allocate spatial composition bindings");
        for (unsigned i=0; i<3; ++i)
            quad->SpatialArguments->setTexture(quad->SpatialSource->Attachments->Targets[i]->gpuResourceID(), i);
        if (quad->SpatialSource->FXTemporal) {
            for (unsigned i : {1u, 2u}) {
                auto* surface = quad->MotionSource->Attachments->Targets[i].get();
                quad->SpatialArguments->setTexture(surface->gpuResourceID(),i);
                quad->Residency->addAllocation(surface);
            }
        }
        if (quad->SpatialSource->SpatialScaler || quad->SpatialSource->FXTemporal) {
            const auto& input = quad->SpatialSource;
            auto* output = input->FXTemporal ? input->FXTemporal->Output() : input->SpatialScaler->Output();
            quad->Residency->addAllocation(output);
            quad->SpatialArguments->setTexture(output->gpuResourceID(), 0);
        }
        quad->SpatialArguments->setTexture(quad->SpatialSource->Attachments->Targets[0]->gpuResourceID(), 3);
        quad->SpatialArguments->setSamplerState(quad->SpatialSampler->gpuResourceID(), 3);
        const glm::ivec4 extent{quad->Width,quad->Height,(quad->SpatialSource->SpatialScaler || quad->SpatialSource->FXTemporal) ? 1 : 0,0};
        auto uniform = AcquireRenderer2DBuffer(sizeof(extent), &extent);
        quad->SpatialArguments->setAddress(uniform->gpuAddress(), 5);
        quad->Residency->addAllocation(uniform.get());
        quad->Buffers.push_back(std::move(uniform));
        quad->SpatialArguments->setSamplerState(quad->SpatialSampler->gpuResourceID(), 0);
    }
    if (quad->FXTemporal) {
        quad->Residency->addAllocation(quad->FXTemporal->Output());
        quad->Residency->addAllocation(quad->MotionSource->Attachments->Targets[0].get());
    }
    if (quad->SpatialScaler) quad->Residency->addAllocation(quad->SpatialScaler->Output());
    if (quad->OutputShader) {
        const auto& source = quad->DisplaySource ? quad->DisplaySource : quad;
        const auto filter = quad->Presentation.Extent == glm::uvec2(source->Width, source->Height)
            ? MTL::SamplerMinMagFilterNearest : MTL::SamplerMinMagFilterLinear;
        auto sampler = NS::TransferPtr(MTL::SamplerDescriptor::alloc()->init());
        sampler->setMinFilter(filter); sampler->setMagFilter(filter);
        sampler->setSAddressMode(MTL::SamplerAddressModeClampToEdge); sampler->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        quad->OutputSampler = NS::TransferPtr(m_Device->newSamplerState(sampler.get()));
        auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
        table->setInitializeBindings(true); table->setMaxTextureBindCount(2); table->setMaxSamplerStateBindCount(2);
        quad->OutputArguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        Check(bool(quad->OutputSampler) && bool(quad->OutputArguments), "Cannot allocate output pass arguments");
        auto* color = source->SpatialScaler ? source->SpatialScaler->Output() : source->Attachments->Targets[0].get();
        quad->OutputArguments->setTexture(color->gpuResourceID(), 0);
        quad->OutputArguments->setTexture(source->Attachments->Targets[0]->gpuResourceID(), 1);
        quad->OutputArguments->setSamplerState(quad->OutputSampler->gpuResourceID(), 1);
        quad->OutputArguments->setSamplerState(quad->OutputSampler->gpuResourceID(), 0);
    }
    const bool warpColor = quad->Lens && quad->Lens->Presentation.Sensor.z != 0.f;
    const bool explicitWorldFilter = warpColor && !m_Device->supports32BitFloatFiltering();
    if (!quad->BloomPasses.empty() || quad->Defocus || quad->Shutter || (warpColor && !explicitWorldFilter)) {
        auto sampler = NS::TransferPtr(MTL::SamplerDescriptor::alloc()->init());
        sampler->setMinFilter(MTL::SamplerMinMagFilterLinear);
        sampler->setMagFilter(MTL::SamplerMinMagFilterLinear);
        sampler->setSAddressMode(MTL::SamplerAddressModeClampToEdge);
        sampler->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        quad->LinearClampSampler = NS::TransferPtr(m_Device->newSamplerState(sampler.get()));
        Check(bool(quad->LinearClampSampler), "Cannot allocate world post-process sampler");
        if ((quad->Defocus || quad->Shutter) && !m_Device->supports32BitFloatFiltering()) {
            sampler->setMinFilter(MTL::SamplerMinMagFilterNearest);
            sampler->setMagFilter(MTL::SamplerMinMagFilterNearest);
            quad->DefocusFallbackSampler = NS::TransferPtr(m_Device->newSamplerState(sampler.get()));
            Check(bool(quad->DefocusFallbackSampler), "Cannot allocate defocus fallback sampler");
        }
    }
    glm::vec4 defocusLens = quad->Defocus ? quad->Defocus->Parameters.Lens : glm::vec4(0);
    if (quad->Defocus && quad->DefocusFallbackSampler) defocusLens.w = 2;
    const float shutterMode = quad->Shutter ? (quad->DefocusFallbackSampler ? 2.f : 1.f) : 0.f;
    const auto bindDefocusLayers = [&](MTL4::ArgumentTable& arguments, bool enabled, MTL::SamplerState& sampler) {
        const auto& world = (quad->OpticalGuide ? quad->OpticalGuide : quad->World)->Attachments;
        const auto& layers = enabled ? quad->Defocus->Layers : world;
        arguments.setTexture(world->Targets[2]->gpuResourceID(), 4);
        arguments.setTexture(layers->Targets[0]->gpuResourceID(), 5);
        arguments.setTexture(layers->Targets[enabled ? 1 : 0]->gpuResourceID(), 6);
        const auto& bounds = enabled ? quad->Defocus->DilatedTiles : world;
        arguments.setTexture(bounds->Targets[0]->gpuResourceID(), 7);
        const auto defocusSampler = enabled && quad->DefocusFallbackSampler
            ? quad->DefocusFallbackSampler->gpuResourceID() : sampler.gpuResourceID();
        arguments.setSamplerState(defocusSampler, 5);
        arguments.setSamplerState(defocusSampler, 6);
        const auto& layer = quad->Shutter ? quad->Shutter->Filtered : world;
        arguments.setTexture(layer->Targets[0]->gpuResourceID(), 8);
        arguments.setSamplerState(quad->DefocusFallbackSampler
            ? quad->DefocusFallbackSampler->gpuResourceID() : sampler.gpuResourceID(), 8);
    };
    if (!quad->BloomPasses.empty()) {
        if (quad->BloomMetrics) {
            auto counters = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
            counters->setType(MTL4::CounterHeapTypeTimestamp);
            const auto count = 2 * (quad->BloomPasses.size() + 1);
            counters->setCount(count);
            quad->BloomCounters = NS::TransferPtr(m_Device->newCounterHeap(counters.get(), &error));
            if (quad->BloomCounters) {
                quad->BloomCounters->invalidateCounterRange(NS::Range::Make(0, count));
                quad->BloomTimestampFrequency = m_Device->queryTimestampFrequency();
            }
        }
        auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
        table->setInitializeBindings(true);
        table->setMaxBufferBindCount(6);
        table->setMaxTextureBindCount(9);
        table->setMaxSamplerStateBindCount(9);
        for (auto& pass : quad->BloomPasses) {
            pass.Arguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
            Check(bool(pass.Arguments), "Cannot allocate bloom filter bindings");
            const bool defocus = quad->Defocus && pass.Parameters.x == 0;
            const glm::vec4 parameters[]{pass.Parameters, defocus ? defocusLens : glm::vec4(0),
                glm::vec4(0, 0, pass.Parameters.x == 0 ? shutterMode : 0.f, 0)};
            auto uniform = AcquireRenderer2DBuffer(sizeof(parameters), parameters);
            pass.Arguments->setAddress(uniform->gpuAddress(), 5);
            pass.Arguments->setTexture(pass.Source->Targets[0]->gpuResourceID(), 0);
            pass.Arguments->setTexture(pass.Fine->Targets[0]->gpuResourceID(), 1);
            pass.Arguments->setSamplerState(quad->LinearClampSampler->gpuResourceID(), 0);
            pass.Arguments->setSamplerState(quad->LinearClampSampler->gpuResourceID(), 1);
            bindDefocusLayers(*pass.Arguments.get(), defocus, *quad->LinearClampSampler.get());
            quad->Residency->addAllocation(pass.Output->Targets[0].get());
            quad->Residency->addAllocation(uniform.get());
            quad->Buffers.push_back(std::move(uniform));
        }
    }
    if (quad->World) {
        auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
        table->setInitializeBindings(true); table->setMaxBufferBindCount(6); table->setMaxTextureBindCount(quad->Reflections ? 8 : 12); table->setMaxSamplerStateBindCount(quad->Reflections ? 7 : 12);
        quad->PresentationArguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        auto sampler = NS::TransferPtr(MTL::SamplerDescriptor::alloc()->init());
        sampler->setMinFilter(MTL::SamplerMinMagFilterNearest); sampler->setMagFilter(MTL::SamplerMinMagFilterNearest);
        sampler->setSAddressMode(MTL::SamplerAddressModeClampToEdge); sampler->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        if (!quad->OutputSampler) quad->OutputSampler = NS::TransferPtr(m_Device->newSamplerState(sampler.get()));
        auto optics = quad->Lens ? quad->Lens->Presentation : LensPresentation{};
        if (explicitWorldFilter) optics.Gate.w += 2.f;
        WorldPresentationParameters presentation{{quad->Exposure, quad->BloomIntensity,
            quad->ExposureMeter ? 1.f : 0.f, shutterMode}, defocusLens, optics, quad->ColorGrade};
        if (quad->OpticalGuide) {
            presentation.OpticalPixelScale.x = float(quad->OpticalGuide->Width) / quad->Width;
            presentation.OpticalPixelScale.y = float(quad->OpticalGuide->Height) / quad->Height;
        }
        auto uniform = quad->Reflections ? AcquireRenderer2DBuffer(sizeof(*quad->Reflections), &*quad->Reflections) :
            AcquireRenderer2DBuffer(sizeof(presentation), &presentation);
        Check(bool(quad->PresentationArguments) && bool(quad->OutputSampler) && bool(uniform), "Cannot allocate world presentation bindings");
        quad->PresentationArguments->setAddress(uniform->gpuAddress(), 5);
        for (unsigned slot=0; slot<(quad->Reflections ? 6u : 2u); ++slot)
            quad->PresentationArguments->setTexture(quad->World->Attachments->Targets[slot]->gpuResourceID(), slot);
        const auto& worldSampler = warpColor && !explicitWorldFilter ? quad->LinearClampSampler : quad->OutputSampler;
        quad->PresentationArguments->setSamplerState(worldSampler->gpuResourceID(), 0);
        if (quad->Reflections) {
            const auto& producer = quad->PlanarSource ? quad->PlanarSource : quad->World;
            const auto& color = producer->Attachments->Targets[0];
            const auto& identity = quad->SpatialReflectionSubmitted ?
                quad->MotionSource->Attachments->Targets[1] : quad->World->Attachments->Targets[1];
            quad->PresentationArguments->setTexture(identity->gpuResourceID(), 7);
            quad->Residency->addAllocation(identity.get());
            quad->PresentationArguments->setTexture(color->gpuResourceID(), 6);
            quad->PresentationArguments->setSamplerState(quad->OutputSampler->gpuResourceID(), 6);
            quad->Residency->addAllocation(color.get());
        } else {
            auto glow = quad->BloomPasses.empty() ? quad->World->Attachments : quad->BloomPasses.back().Output;
            const auto& sampler = quad->LinearClampSampler ? quad->LinearClampSampler : quad->OutputSampler;
            quad->PresentationArguments->setTexture(glow->Targets[0]->gpuResourceID(), 2);
            quad->PresentationArguments->setSamplerState(sampler->gpuResourceID(), 2);
            const auto gain = quad->ExposureMeter ? quad->ExposureMeter->Current : quad->World->Attachments;
            quad->PresentationArguments->setTexture(gain->Targets[0]->gpuResourceID(), 3);
            bindDefocusLayers(*quad->PresentationArguments.get(), quad->Defocus.has_value(), *sampler.get());
            if (quad->OpticalGuide)
                quad->PresentationArguments->setTexture(quad->World->Attachments->Targets[2]->gpuResourceID(),4);
            const auto& fallback = quad->World->Attachments->Targets[0];
            const auto& flare = quad->Lens && quad->Lens->Flare ? quad->Lens->Flare->Targets[0] : fallback;
            const auto dirt = quad->Lens ? quad->Lens->Dirt : nullptr;
            quad->PresentationArguments->setTexture(flare->gpuResourceID(), 9);
            quad->PresentationArguments->setSamplerState(sampler->gpuResourceID(), 9);
            quad->PresentationArguments->setTexture((dirt ? dirt->Texture : fallback)->gpuResourceID(), 10);
            quad->PresentationArguments->setSamplerState((dirt ? dirt->Sampler : sampler)->gpuResourceID(), 10);
            if (dirt) quad->Residency->addAllocation(dirt->Texture.get());
            const auto& lut = quad->ColorLUT;
            quad->PresentationArguments->setTexture((lut ? lut->Texture : fallback)->gpuResourceID(), 11);
            quad->PresentationArguments->setSamplerState((lut ? lut->Sampler : sampler)->gpuResourceID(), 11);
            if (lut) quad->Residency->addAllocation(lut->Texture.get());
        }
        quad->Residency->addAllocation(uniform.get()); quad->Buffers.push_back(std::move(uniform));
    }
    if (quad->Lens && quad->Lens->Flare) {
        auto& lens = *quad->Lens;
        if (lens.Timing) {
            auto counters = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
            counters->setType(MTL4::CounterHeapTypeTimestamp);
            counters->setCount(2);
            lens.Counters = NS::TransferPtr(m_Device->newCounterHeap(counters.get(), &error));
            if (lens.Counters) {
                lens.Counters->invalidateCounterRange(NS::Range::Make(0, 2));
                lens.TimestampFrequency = m_Device->queryTimestampFrequency();
            }
        }
        auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
        table->setInitializeBindings(true);
        table->setMaxBufferBindCount(6);
        table->setMaxTextureBindCount(1);
        table->setMaxSamplerStateBindCount(1);
        lens.Arguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        Check(bool(lens.Arguments) && bool(quad->LinearClampSampler), "Cannot allocate flare bindings");
        auto uniform = AcquireRenderer2DBuffer(sizeof(lens.Parameters), &lens.Parameters);
        lens.Arguments->setAddress(uniform->gpuAddress(), 5);
        lens.Arguments->setTexture(lens.HighlightSource->Targets[0]->gpuResourceID(), 0);
        lens.Arguments->setSamplerState(quad->LinearClampSampler->gpuResourceID(), 0);
        quad->Residency->addAllocation(lens.Flare->Targets[0].get());
        quad->Residency->addAllocation(uniform.get());
        quad->Buffers.push_back(std::move(uniform));
    }
    if (quad->OutlineShader) {
        auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
        table->setInitializeBindings(true); table->setMaxBufferBindCount(8); table->setMaxTextureBindCount(1);
        quad->OutlineArguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        struct alignas(16) Parameters { int32_t Entity, Radius, FlipY, Padding; glm::vec4 Color, OutputRect; };
        const Parameters values{quad->OutlineEntity, quad->OutlineRadius, 1, 0, quad->OutlineColor,
            glm::vec4(quad->Presentation.Origin, quad->Presentation.Extent)};
        auto buffer = AcquireRenderer2DBuffer(sizeof(values), &values);
        Check(bool(quad->OutlineArguments), "Cannot allocate outline argument table");
        quad->OutlineArguments->setAddress(buffer->gpuAddress(), 7);
        quad->OutlineArguments->setTexture(quad->DisplaySource->Attachments->Targets[1]->gpuResourceID(), 0);
        quad->Residency->addAllocation(buffer.get()); quad->Buffers.push_back(std::move(buffer));
    }
    if (quad->Compute) {
        auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
        table->setInitializeBindings(true); table->setMaxBufferBindCount(1); table->setMaxTextureBindCount(2);
        quad->ComputeArguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        auto buffer = AcquireRenderer2DBuffer(quad->ComputeParameters.size(), quad->ComputeParameters.data());
        Check(bool(quad->ComputeArguments), "Cannot allocate color compute arguments");
        quad->ComputeArguments->setAddress(buffer->gpuAddress(), 0);
        quad->ComputeArguments->setTexture(quad->ComputeSource->Attachments->Targets[0]->gpuResourceID(), 0);
        quad->ComputeArguments->setTexture(quad->Attachments->Targets[0]->gpuResourceID(), 1);
        quad->Residency->addAllocation(buffer.get()); quad->Buffers.push_back(std::move(buffer));
    }
    if (quad->ExposureMeter) PrepareExposure(quad);
    if (quad->Shutter) PrepareShutter(quad);
    if (quad->Defocus) PrepareDefocus(quad);
    if(quad->AO) PrepareAmbientOcclusion(quad);
    if(quad->Temporal)PrepareTemporal(quad);
    quad->Residency->commit();

}
void MetalDevice::EncodeRenderer2DFrame(const std::shared_ptr<MetalRenderer2DFrame>& quad)
{
    const bool lensWarp = quad->Lens && quad->Lens->Presentation.Sensor.z != 0.f;
    if(quad->ShadowSource) {
        for(const auto& pass:quad->LocalLights)if(pass->Counters)m_Commands->writeTimestampIntoHeap(pass->Counters.get(),4);
        m_Commands->useResidencySet(quad->ShadowSource->Residency.get());
        EncodeRenderer2DFrame(quad->ShadowSource);
        for(const auto& pass:quad->LocalLights)if(pass->Counters)m_Commands->writeTimestampIntoHeap(pass->Counters.get(),5);
    }
    if (quad->SpotShadowSource) {
        for (const auto& pass : quad->LocalLights) if (pass->Counters) m_Commands->writeTimestampIntoHeap(pass->Counters.get(), 6);
        m_Commands->useResidencySet(quad->SpotShadowSource->Residency.get());
        EncodeRenderer2DFrame(quad->SpotShadowSource);
        for (const auto& pass : quad->LocalLights) if (pass->Counters) m_Commands->writeTimestampIntoHeap(pass->Counters.get(), 7);
    }
    if (quad->PointShadowSource) {
        for (const auto& pass : quad->LocalLights) if (pass->Counters) m_Commands->writeTimestampIntoHeap(pass->Counters.get(), 8);
        m_Commands->useResidencySet(quad->PointShadowSource->Residency.get());
        EncodeRenderer2DFrame(quad->PointShadowSource);
        for (const auto& pass : quad->LocalLights) if (pass->Counters) m_Commands->writeTimestampIntoHeap(pass->Counters.get(), 9);
    }
    if(quad->AO) EncodeAmbientOcclusion(quad);
    if(quad->Temporal)EncodeTemporal(quad);
    else if (quad->MotionSource) {
        m_Commands->useResidencySet(quad->MotionSource->Residency.get());
        EncodeRenderer2DFrame(quad->MotionSource);
    }
    for (const auto &pass:quad->LocalLights) if(pass->Tiled) {
        auto* compute=m_Commands->computeCommandEncoder();
        if(!compute){m_Commands->endCommandBuffer();throw std::runtime_error("Cannot encode local light culling");}
        compute->barrierAfterQueueStages(MTL::StageAll,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
        if(pass->Counters)compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass->Counters.get(),0);
        compute->setComputePipelineState(pass->Pipeline->Native());compute->setArgumentTable(pass->Arguments.get());
        compute->dispatchThreads({(quad->Width+pass->TileSize-1)/pass->TileSize,(quad->Height+pass->TileSize-1)/pass->TileSize,1},{8,8,1});
        if(pass->Counters)compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass->Counters.get(),1);
        compute->barrierAfterStages(MTL::StageDispatch,MTL::StageFragment,MTL4::VisibilityOptionDevice);
        compute->endEncoding();
    }
    if (quad->ComputeSource) {
        m_Commands->useResidencySet(quad->ComputeSource->Residency.get());
        EncodeRenderer2DFrame(quad->ComputeSource);
        auto* compute = m_Commands->computeCommandEncoder();
        Check(compute != nullptr, "Cannot encode native color compute pass");
        compute->barrierAfterQueueStages(MTL::StageAll, MTL::StageDispatch | MTL::StageBlit, MTL4::VisibilityOptionDevice);
        compute->setComputePipelineState(quad->Compute->Native());
        compute->setArgumentTable(quad->ComputeArguments.get());
        compute->dispatchThreads({quad->Width, quad->Height, 1}, {8,8,1});
        for (size_t i = 1; i < 3; ++i) compute->copyFromTexture(quad->ComputeSource->Attachments->Targets[i].get(), quad->Attachments->Targets[i].get());
        compute->barrierAfterStages(MTL::StageDispatch | MTL::StageBlit, MTL::StageAll, MTL4::VisibilityOptionDevice);
        compute->endEncoding();
    }
    if (quad->SpatialSource) {
        m_Commands->useResidencySet(quad->SpatialSource->Residency.get());
        EncodeRenderer2DFrame(quad->SpatialSource);

    }
    if (quad->DisplaySource) {
        m_Commands->useResidencySet(quad->DisplaySource->Residency.get());
        EncodeRenderer2DFrame(quad->DisplaySource);
        auto pass = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
        auto* color = pass->colorAttachments()->object(0);
        color->setTexture(quad->Attachments->Targets[0].get());
        const auto& output = quad->Presentation;
        color->setLoadAction(output.Extent == output.Allocation ? MTL::LoadActionDontCare : MTL::LoadActionClear);
        color->setClearColor(MTL::ClearColor(0,0,0,1)); color->setStoreAction(MTL::StoreActionStore);
        auto* render = m_Commands->renderCommandEncoder(pass.get());
        Check(render != nullptr, "Cannot encode editor display output");
        render->setViewport({double(output.Origin.x), double(output.Origin.y), double(output.Extent.x), double(output.Extent.y), 0, 1});
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageFragment, MTL4::VisibilityOptionDevice);
        render->setRenderPipelineState(quad->OutputShader->Pipeline());
        render->setArgumentTable(quad->OutputArguments.get(), MTL::RenderStageFragment);
        render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        if (quad->OutlineShader) {
            render->setRenderPipelineState(quad->OutlineShader->Pipeline());
            render->setArgumentTable(quad->OutlineArguments.get(), MTL::RenderStageFragment);
            render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        }
        render->endEncoding();
        return;
    }
    if (quad->OpaqueBeforeTransmission) {
        m_Commands->useResidencySet(quad->OpaqueBeforeTransmission->Residency.get());
        EncodeRenderer2DFrame(quad->OpaqueBeforeTransmission);
        m_Commands->useResidencySet(quad->TransmissionLighting->Residency.get());
        EncodeRenderer2DFrame(quad->TransmissionLighting);
        auto* copy=m_Commands->computeCommandEncoder();
        Check(copy!=nullptr, "Cannot capture immutable opaque transmission input");
        copy->barrierAfterQueueStages(MTL::StageAll, MTL::StageBlit, MTL4::VisibilityOptionDevice);
        for (unsigned i : {0u,2u})
            copy->copyFromTexture(quad->Attachments->Targets[i].get(),quad->TransmissionSnapshot->Targets[i].get());
        copy->barrierAfterStages(MTL::StageBlit, MTL::StageAll, MTL4::VisibilityOptionDevice);
        copy->endEncoding();
    }
    if (quad->World) {
        const auto& producer = quad->OpticalGuide ? quad->OpticalGuide : quad->World;
        m_Commands->useResidencySet(producer->Residency.get());
        EncodeRenderer2DFrame(producer);
        if (quad->PlanarSource) {
            m_Commands->useResidencySet(quad->PlanarSource->Residency.get());
            EncodeRenderer2DFrame(quad->PlanarSource);
        }
        if (quad->ExposureMeter) EncodeExposure(quad);
        if (quad->Shutter) EncodeShutter(quad);
        if (quad->Defocus) EncodeDefocus(quad);
        auto* counters = quad->BloomCounters.get();
        size_t timestamp = 0;
        for (const auto& bloom : quad->BloomPasses) {
            auto pass = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
            auto* color = pass->colorAttachments()->object(0);
            color->setTexture(bloom.Output->Targets[0].get());
            color->setLoadAction(MTL::LoadActionDontCare);
            color->setStoreAction(MTL::StoreActionStore);
            auto* render = m_Commands->renderCommandEncoder(pass.get());
            Check(render != nullptr, "Cannot encode HDR bloom filter");
            // Includes readers of this per-view scratch from earlier frames.
            render->barrierAfterQueueStages(MTL::StageAll, MTL::StageAll, MTL4::VisibilityOptionDevice);
            render->setRenderPipelineState(quad->BloomShader->Pipeline());
            render->setArgumentTable(bloom.Arguments.get(), MTL::RenderStageFragment);
            if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp++);
            render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp++);
            render->endEncoding();
        }
        if (quad->Lens && quad->Lens->Flare) {
            const auto& lens = *quad->Lens;
            auto spec = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
            spec->setRenderTargetWidth(lens.Flare->Width);
            spec->setRenderTargetHeight(lens.Flare->Height);
            auto* color = spec->colorAttachments()->object(0);
            color->setTexture(lens.Flare->Targets[0].get());
            color->setLoadAction(MTL::LoadActionDontCare);
            color->setStoreAction(MTL::StoreActionStore);
            auto* render = m_Commands->renderCommandEncoder(spec.get());
            Check(render != nullptr, "Cannot encode lens flare");
            render->barrierAfterQueueStages(MTL::StageAll, MTL::StageAll, MTL4::VisibilityOptionDevice);
            render->setRenderPipelineState(lens.Shader->Pipeline());
            render->setArgumentTable(lens.Arguments.get(), MTL::RenderStageFragment);
            auto* counters = lens.Counters.get();
            if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, 0);
            render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, 1);
            render->endEncoding();
        }
        if (quad->ReflectionSamples[0]) {
            auto spec = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
            const MTL::SamplePosition positions[] = {{.25f,.25f},{.75f,.25f},{.25f,.75f},{.75f,.75f}};
            spec->setSamplePositions(positions, 4);
            auto* radiance = spec->colorAttachments()->object(0);
            radiance->setTexture(quad->ReflectionSamples[0].get());
            radiance->setResolveTexture(quad->Attachments->Targets[0].get());
            radiance->setLoadAction(MTL::LoadActionDontCare);
            radiance->setStoreAction(MTL::StoreActionMultisampleResolve);
            auto* sampleIdentity = spec->colorAttachments()->object(1);
            sampleIdentity->setTexture(quad->ReflectionSamples[1].get());
            sampleIdentity->setLoadAction(MTL::LoadActionDontCare);
            sampleIdentity->setStoreAction(MTL::StoreActionDontCare);
            auto* tile = m_Commands->renderCommandEncoder(spec.get());
            Check(tile != nullptr, "Cannot encode memoryless reflection resolve");
            tile->setLabel(NS::String::string("Pavilion spatial reflections (memoryless)", NS::UTF8StringEncoding));
            tile->barrierAfterQueueStages(MTL::StageAll, MTL::StageFragment, MTL4::VisibilityOptionDevice);
            tile->setRenderPipelineState(quad->PresentationShader->Pipeline());
            tile->setArgumentTable(quad->PresentationArguments.get(), MTL::RenderStageFragment);
            if (quad->ReflectionTimestamps)
                tile->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, quad->ReflectionTimestamps.get(), 0);
            tile->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            if (quad->ReflectionTimestamps)
                tile->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, quad->ReflectionTimestamps.get(), 1);
            tile->endEncoding();
        }
        if (!lensWarp) {
            auto* copy = m_Commands->computeCommandEncoder();
            if (!copy) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot encode world depth transfer"); }
            copy->barrierAfterQueueStages(MTL::StageAll, MTL::StageBlit, MTL4::VisibilityOptionDevice);
            const auto& depthProducer = quad->SpatialReflectionSubmitted ? quad->MotionSource : quad->World;
            if (quad->ReflectionSamples[0])
                copy->copyFromTexture(depthProducer->Attachments->Targets[1].get(), quad->Attachments->Targets[1].get());
            copy->copyFromTexture(depthProducer->Attachments->Targets[2].get(), quad->Attachments->Targets[2].get());
            copy->barrierAfterStages(MTL::StageBlit, MTL::StageAll, MTL4::VisibilityOptionDevice);
            copy->endEncoding();
        }
    }
    if (!quad->ComputeSource) {
    std::set<MTL::Texture*> mipmaps;
    for (const auto& draw : quad->Draws) for (const auto& texture : draw.Textures)
        if (texture && !texture->MipsSubmitted && texture->Texture->mipmapLevelCount() > 1) mipmaps.insert(texture->Texture.get());
    if (!mipmaps.empty()) {
        auto* compute = m_Commands->computeCommandEncoder();
        if (!compute) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot encode texture mipmap generation"); }
        for (auto* texture : mipmaps) compute->generateMipmaps(texture);
        compute->endEncoding();
    }
    auto pass = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
    for (size_t i = 0; i < quad->Attachments->Targets.size(); ++i)
    {
        if(i==2 || !quad->Attachments->Targets[i])continue;
        auto* attachment = pass->colorAttachments()->object(i<2 ? i : i-1);
        attachment->setTexture(quad->Attachments->Targets[i].get()); attachment->setLoadAction((quad->Temporal || quad->ReflectionSamples[0] || quad->OpaqueBeforeTransmission) ? MTL::LoadActionLoad : MTL::LoadActionClear);
        attachment->setStoreAction(MTL::StoreActionStore);
        attachment->setClearColor(i == 0 ? MTL::ClearColor{quad->Clear.r, quad->Clear.g, quad->Clear.b, quad->Clear.a} : (i == 1 ? MTL::ClearColor{double(quad->ClearEntity), 0, 0, 0} : MTL::ClearColor{0, 0, 0, 0}));
    }
    pass->depthAttachment()->setTexture(quad->Attachments->Targets[2].get()); pass->depthAttachment()->setLoadAction(((quad->World && !lensWarp) || quad->Temporal || quad->OpaqueBeforeTransmission) ? MTL::LoadActionLoad : MTL::LoadActionClear);
    pass->depthAttachment()->setStoreAction(MTL::StoreActionStore); pass->depthAttachment()->setClearDepth(1);
    if (quad->VisibilityCounts) {
        pass->setVisibilityResultBuffer(quad->VisibilityCounts.get());
        pass->setVisibilityResultType(MTL::VisibilityResultTypeReset);
    }
    for(const auto &local:quad->LocalLights)if(local->Counters)m_Commands->writeTimestampIntoHeap(local->Counters.get(),2);
    auto* render = m_Commands->renderCommandEncoder(pass.get());
    if (!render) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot create quad encoder"); }
    if(quad->QueueOrderedProducer)render->barrierAfterQueueStages(MTL::StageAll,MTL::StageAll,MTL4::VisibilityOptionDevice);
    if (!quad->LocalLights.empty() || quad->ShadowSource || quad->SpotShadowSource || quad->PointShadowSource || quad->AO || quad->World || quad->Temporal || quad->OpaqueBeforeTransmission || !mipmaps.empty()) render->barrierAfterQueueStages(MTL::StageAll, MTL::StageFragment, MTL4::VisibilityOptionDevice);
    auto& timingSlot=m_Frames[m_Next];
    const size_t timingIndex=2+2*timingSlot.TimedRasterPasses.size();
    auto* timingHeap=timingIndex<128 ? timingSlot.PresentationCounters.get() : nullptr;
    if (timingHeap) {
        timingSlot.TimedRasterPasses.push_back(quad->SpatialSource ? "output_composition" : quad->Attachments->Role);
        timingHeap->invalidateCounterRange(NS::Range{timingIndex,2});
        render->writeTimestamp(MTL4::TimestampGranularityPrecise,MTL::RenderStageFragment,timingHeap,timingIndex);
    }
    auto* boundPipeline = quad->World && !quad->ReflectionSamples[0] ? quad->PresentationShader->Pipeline() : nullptr;
    if (boundPipeline) render->setRenderPipelineState(boundPipeline);
    // Metal starts each encoder with full-target viewport/scissor, no culling,
    // clockwise winding and disabled depth writes. Cache only within this pass.
    glm::ivec4 boundViewport{0,0,quad->Width,quad->Height}, boundClip=boundViewport;
    auto boundCull=MTL::CullModeNone;
    auto boundWinding=MTL::WindingClockwise;
    auto boundDepth=MTL::CompareFunctionAlways;
    bool boundDepthWrite=false;
    if (quad->SpatialSource) {
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageFragment, MTL4::VisibilityOptionDevice);
        RasterState raster; raster.DepthTest=true; raster.DepthWrite=true; raster.Compare=DepthCompare::Always;
        render->setDepthStencilState(GetDepthState(raster).get());
        boundDepthWrite=true;
        boundPipeline=quad->SpatialShader->Pipeline();
        render->setRenderPipelineState(boundPipeline);
        render->setArgumentTable(quad->SpatialArguments.get(), MTL::RenderStageFragment);
        render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    }
    if (quad->World && !quad->ReflectionSamples[0]) {
        if (lensWarp) {
            RasterState raster;
            raster.Compare = DepthCompare::Always;
            render->setDepthStencilState(GetDepthState(raster).get());
            boundDepthWrite = true;
        }
        render->setArgumentTable(quad->PresentationArguments.get(), MTL::RenderStageFragment);
        auto* counters = quad->BloomCounters.get();
        const auto timestamp = 2 * quad->BloomPasses.size();
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp);
        if (quad->ReflectionTimestamps)
            render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, quad->ReflectionTimestamps.get(), 0);
        render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp + 1);
        if (quad->ReflectionTimestamps)
            render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, quad->ReflectionTimestamps.get(), 1);
    }
    auto drawRange = [&](size_t first, size_t end, bool multisample) {
        for (size_t i = first; i < end; ++i) {
            const auto &draw = quad->Draws[i];
            auto *pipeline = (multisample ? draw.MultisampleShader : draw.Shader)->Pipeline();
            if (pipeline != boundPipeline) {
                boundPipeline = pipeline;
                render->setRenderPipelineState(boundPipeline);
            }
            const auto depth = DepthFunction(draw.Raster);
            const bool depthWrite = draw.Raster.DepthTest && draw.Raster.DepthWrite;
            if (depth != boundDepth || depthWrite != boundDepthWrite) {
                render->setDepthStencilState(draw.DepthState.get());
                boundDepth = depth;
                boundDepthWrite = depthWrite;
            }
            const auto &viewport = draw.Raster.Viewport;
            if (viewport != boundViewport) {
                render->setViewport(
                    {double(viewport.x), double(viewport.y), double(viewport.z), double(viewport.w), 0, 1});
                boundViewport = viewport;
            }
            const auto cull = draw.Raster.Cull == CullFace::None   ? MTL::CullModeNone
                              : draw.Raster.Cull == CullFace::Back ? MTL::CullModeBack
                                                                   : MTL::CullModeFront;
            if (cull != boundCull) {
                render->setCullMode(cull);
                boundCull = cull;
            }
            const auto winding = draw.Raster.Clockwise ? MTL::WindingCounterClockwise : MTL::WindingClockwise;
            if (winding != boundWinding) {
                render->setFrontFacingWinding(winding);
                boundWinding = winding;
            }
            auto clip = draw.Raster.ClipEnabled ? draw.Raster.ClipRect : glm::ivec4(0, 0, quad->Width, quad->Height);
            const int left = std::clamp(clip.x, 0, int(quad->Width)), bottom = std::clamp(clip.y, 0, int(quad->Height));
            const int right = int(std::clamp<int64_t>(int64_t(clip.x) + std::max(clip.z, 0), left, int(quad->Width)));
            const int top = int(std::clamp<int64_t>(int64_t(clip.y) + std::max(clip.w, 0), bottom, int(quad->Height)));
            if (right == left || top == bottom || viewport.z <= 0 || viewport.w <= 0)
                continue;
            const glm::ivec4 clipped{left, bottom, right - left, top - bottom};
            if (clipped != boundClip) {
                render->setScissorRect({size_t(left), size_t(bottom), size_t(right - left), size_t(top - bottom)});
                boundClip = clipped;
            }
            render->setArgumentTable(quad->Arguments[i * 2].get(), MTL::RenderStageVertex);
            render->setArgumentTable(quad->Arguments[i * 2 + 1].get(), MTL::RenderStageFragment);
            const auto &indices = draw.IndexedMesh ? draw.MeshIndices : quad->Buffers[1];
            const size_t offset = size_t(draw.FirstIndex) * 4;
            if (quad->VisibilityCounts && !multisample)
                render->setVisibilityResultMode(draw.LocalLights ? MTL::VisibilityResultModeCounting
                                                                 : MTL::VisibilityResultModeDisabled,
                                                i * sizeof(uint64_t));
            render->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, draw.Count, MTL::IndexTypeUInt32,
                                          indices->gpuAddress() + offset, indices->length() - offset);
        }
    };
    auto restartEncoder = [&](MTL4::RenderPassDescriptor *descriptor) {
        render->endEncoding();
        render = m_Commands->renderCommandEncoder(descriptor);
        Check(render != nullptr, "Cannot create multisample world encoder");
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageAll, MTL4::VisibilityOptionDevice);
        boundPipeline = nullptr;
        boundViewport = {0, 0, quad->Width, quad->Height};
        boundClip = boundViewport;
        boundCull = MTL::CullModeNone;
        boundWinding = MTL::WindingClockwise;
        boundDepth = MTL::CompareFunctionAlways;
        boundDepthWrite = false;
    };
    if (quad->OpaqueDrawCount) {
        drawRange(0, quad->OpaqueDrawCount, false);
        auto ms = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
        auto *color = ms->colorAttachments()->object(0);
        color->setTexture(quad->OpaqueAttachments[0].get());
        color->setLoadAction(MTL::LoadActionClear);
        color->setClearColor(pass->colorAttachments()->object(0)->clearColor());
        color->setStoreAction(MTL::StoreActionMultisampleResolve);
        color->setResolveTexture(quad->Attachments->Targets[0].get());
        auto *depth = ms->depthAttachment();
        depth->setTexture(quad->OpaqueAttachments[1].get());
        depth->setLoadAction(MTL::LoadActionClear);
        depth->setClearDepth(1);
        depth->setStoreAction(MTL::StoreActionDontCare);
        restartEncoder(ms.get());
        render->setLabel(NS::String::string("Hazel opaque HDR MSAA", NS::UTF8StringEncoding));
        drawRange(0, quad->OpaqueDrawCount, true);
        if (quad->OpaqueDrawCount < quad->Draws.size()) {
            for (unsigned i = 0; i < 5; ++i)
                if (pass->colorAttachments()->object(i)->texture())
                    pass->colorAttachments()->object(i)->setLoadAction(MTL::LoadActionLoad);
            pass->depthAttachment()->setLoadAction(MTL::LoadActionLoad);
            if (quad->VisibilityCounts)
                pass->setVisibilityResultType(MTL::VisibilityResultTypeAccumulate);
            restartEncoder(pass.get());
            drawRange(quad->OpaqueDrawCount, quad->Draws.size(), false);
        }
    } else
        drawRange(0, quad->Draws.size(), false);
    if (timingHeap)
        render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, timingHeap,
                               timingIndex + 1);
    if (quad->AO && quad->AO->Counters)
        render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, quad->AO->Counters.get(),
                               5);
    if (quad->SpatialScaler || quad->FXTemporal)
        render->barrierAfterStages(MTL::StageFragment, MTL::StageAll, MTL4::VisibilityOptionDevice);
    render->endEncoding();
    for(const auto &local:quad->LocalLights)if(local->Counters)m_Commands->writeTimestampIntoHeap(local->Counters.get(),3);
    }
    if (quad->SpatialScaler || quad->FXTemporal) {
        auto& slot = m_Frames[m_Next];
        const size_t index = 2 + 2 * slot.TimedRasterPasses.size();
        auto* heap = index < 128 ? slot.PresentationCounters.get() : nullptr;
        if (heap) {
            slot.TimedRasterPasses.push_back(quad->FXTemporal ? "metalfx_temporal" : "metalfx_spatial");
            heap->invalidateCounterRange(NS::Range{index, 2});
            m_Commands->writeTimestampIntoHeap(heap, index);
        }
        if (quad->FXTemporal) {
            auto& targets = quad->Attachments->Targets;
            quad->FXTemporal->Encode(m_Commands.get(), targets[0].get(), targets[2].get(),
                quad->MotionSource->Attachments->Targets[0].get(), quad->FXTemporal->Output(),
                quad->FXSampleOffset.x, quad->FXSampleOffset.y,
                quad->FXReset || quad->FXTemporal->LastSubmitted.lock() != quad->FXPredecessor);
        } else quad->SpatialScaler->Encode(m_Commands.get(), quad->Attachments->Targets[0].get());
        if (heap) m_Commands->writeTimestampIntoHeap(heap, index + 1);
    }
    if (!quad->Readback) return;
    const auto colorRow = ColorRow(quad->Width), idBase = colorRow * quad->Height, depthBase = idBase + ScalarRow(quad->Width) * quad->Height;
    auto* copy = m_Commands->computeCommandEncoder();
    if (!copy) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot create quad readback encoder"); }
    copy->barrierAfterQueueStages(MTL::StageAll, MTL::StageBlit, MTL4::VisibilityOptionDevice);
    if (quad->EditorPicking) {
        copy->copyFromTexture(quad->Attachments->Targets[1].get(), 0, 0, {0,0,0}, {quad->Width,quad->Height,1}, quad->Buffers[0].get(), 0, ScalarRow(quad->Width), 0);
    } else for (size_t i = 0; i < 3; ++i)
        copy->copyFromTexture(quad->Attachments->Targets[i].get(), 0, 0, {0, 0, 0}, {quad->Width, quad->Height, 1}, quad->Buffers[0].get(),
            i == 0 ? 0 : i == 1 ? idBase : depthBase, i == 0 ? colorRow : ScalarRow(quad->Width), 0);
    copy->endEncoding();
}

}
