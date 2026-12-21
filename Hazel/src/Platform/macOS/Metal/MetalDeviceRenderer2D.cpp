#include "MetalDevice.h"
#include "MetalRendererAPI.h"
#include "Hazel/Renderer/RenderCommand.h"
#include "MetalAcceleration.h"
#include "MetalSpatialScaler.h"
#include "MetalFXTemporal.h"
#include "MetalRenderer2DFrame.h"
#include "MetalEdgeProbe.h"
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
MetalRenderer2DFrame::RasterProgram::RasterProgram(const MetalRenderer2DFrame& frame,uint64_t recording)
    : Target(&frame), Recording(recording)
{
    OverlayFirst=frame.OverlayFirst.value_or(Target.Count);
    Batches.reserve(Target.Count);
    size_t region=0;
    const auto* atlas=frame.LocalShadow.get();
    if (frame.ShadowAtlas && (atlas ? (!atlas->Count || atlas->Count>atlas->Regions.size() ||
        atlas->Regions[atlas->Count-1].End!=Target.Count) : frame.CascadeEnds.back()!=Target.Count))
        throw std::invalid_argument("Incomplete atlas range");

    for (const auto& draw : frame.Draws) {
        if (Batches.size()>=OverlayFirst && draw.IndexedMesh)
            throw std::invalid_argument("Unexpected mesh after editor overlay boundary");
        const auto& scene=draw.Scene;
        auto* indices=draw.IndexedMesh ? draw.MeshIndices.get() : frame.Buffers[1].get();
        const auto offset=size_t(draw.FirstIndex)*4+(scene.Indices ? scene.Indices->Offset : 0);
        const size_t bytes=size_t(draw.Count)*4;
        if (!indices || !bytes || draw.Count%3 || offset>indices->length() || bytes>indices->length()-offset ||
            !draw.Shader || !draw.DepthState)
            throw std::invalid_argument("Invalid raster batch");
        if (scene.Indices && (indices!=scene.Indices->Storage->Native.get() ||
            (uint64_t(draw.FirstIndex)+draw.Count)*4>scene.Indices->Bytes ||
            scene.Binding.Count!=draw.Count || scene.Binding.First!=draw.FirstIndex ||
            scene.Binding.InstanceVersion!=scene.Object->Version || scene.Binding.MaterialVersion!=scene.Material->Version ||
            scene.Binding.Previous!=(scene.Previous ? scene.Previous->Version : 0)))
            throw std::invalid_argument("Stale raster selection");
        if (scene.Remap) {
            if (Surfaces.empty()) Surfaces.resize(Target.Count);
            Surfaces[Batches.size()]=frame.InputsFor(draw);
        }

        const auto& state=draw.Raster;
        const auto viewport=state.Viewport;
        auto clip=state.ClipEnabled ? state.ClipRect : glm::ivec4(0,0,frame.Width,frame.Height);
        const int x=std::clamp(clip.x,0,int(frame.Width)), y=std::clamp(clip.y,0,int(frame.Height));
        const int right=int(std::clamp<int64_t>(int64_t(clip.x)+clip.z,x,frame.Width));
        const int top=int(std::clamp<int64_t>(int64_t(clip.y)+clip.w,y,frame.Height));
        clip={x,y,right-x,top-y};
        const bool depthWrite=state.DepthTest && state.DepthWrite;
        const bool visible=right>x && top>y && viewport.z>0 && viewport.w>0;
        if (atlas) {
            while (region<atlas->Count && Batches.size()>=atlas->Regions[region].End) ++region;
            if (region==atlas->Count || viewport!=atlas->Regions[region].Tile || clip!=viewport || !depthWrite || !visible)
                throw std::invalid_argument("Local shadow coverage");
        } else if (frame.ShadowAtlas) {
            while (region<4 && Batches.size()>=frame.CascadeEnds[region]) ++region;
            const int side=int(frame.Width/2);
            const glm::ivec4 tile(int(region%2)*side,int(region/2)*side,side,side);
            if (region==4 || viewport!=tile || !depthWrite || x>tile.x || y>tile.y ||
                right<tile.x+side || top<tile.y+side)
                throw std::invalid_argument("Directional cascade coverage");
        }
        const auto cull=state.Cull==CullFace::None ? MTL::CullModeNone :
            state.Cull==CullFace::Back ? MTL::CullModeBack : MTL::CullModeFront;
        Batches.push_back({draw.Shader->Pipeline(),draw.MultisampleShader ? draw.MultisampleShader->Pipeline() : nullptr,
            draw.DepthState.get(),indices,frame.Arguments.at(2*Batches.size()).get(),
            frame.Arguments.at(2*Batches.size()+1).get(),offset,draw.Count,viewport,clip,DepthFunction(state),cull,
            state.Clockwise ? MTL::WindingCounterClockwise : MTL::WindingClockwise,
            depthWrite,bool(draw.LocalLights),visible});
        DrawCount+=visible;
        ReplayCount+=visible && bool(draw.MultisampleShader);
    }
}

void MetalRenderer2DFrame::CollectAllocations(std::set<const MTL::Allocation*>& allocations) const
{
    for (const auto& output:Skin.Writes)
        for (const auto& input:{output->Skin->Bind,output->Skin->Palette})
            allocations.insert(input->Storage->Native.get());
    for (const auto& target : Attachments->Targets) if (target) allocations.insert(target.get());
    for (const auto& buffer : Buffers) if (buffer) allocations.insert(buffer.get());
    for (const auto &pass : LocalLights) {
        if(pass->Tiles) allocations.insert(pass->Tiles.get());
    }
    for (const auto& draw : Draws) {
        const auto& scene = draw.Scene;
        for (const auto& slice : {scene.Previous,scene.Object,scene.Material,scene.Descriptors,scene.Selection,scene.History,scene.View,scene.Remap})
            if (slice) allocations.insert(slice->Storage->Native.get());
        for (const auto& slice : scene.Lighting) if (slice) allocations.insert(slice->Storage->Native.get());
        if (draw.MeshVertices) allocations.insert(draw.MeshVertices.get());
        if (draw.MeshIndices) allocations.insert(draw.MeshIndices.get());
        for (const auto& texture : draw.Textures) if (texture) allocations.insert(texture->Texture.get());
    }
    if (OpaqueBeforeTransmission) OpaqueBeforeTransmission->CollectAllocations(allocations);
    if (TransmissionLighting) TransmissionLighting->CollectAllocations(allocations);
    if (TransmissionSnapshot)
        for (const auto& texture : TransmissionSnapshot->Targets)
            if (texture) allocations.insert(texture.get());
    if (Trial) {
        if (Trial->RayLighting) allocations.insert(Trial->RayLighting->Storage->Native.get());
        for (const auto& r:Trial->Receivers) r->CollectAllocations(allocations);
        if (Trial->Work) Trial->Work->CollectAllocations(allocations);
    }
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
    for (const auto& pass : BloomPasses())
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
void MetalRenderer2DFrame::MarkMipmapsSubmitted(const std::shared_ptr<GPU::Receipt>& submission) const
{
    Skin.Submitted(submission);
    if (Trial) {
        Trial->Storage->LastUse = submission;
        for (const auto& r : Trial->Receivers) r->MarkMipmapsSubmitted(submission);
    }
    if (AO) AO->Serial=submission->Serial;
    if (AOSource) AOSource->MarkMipmapsSubmitted(submission);
    if (ShadowSource) ShadowSource->MarkMipmapsSubmitted(submission);
    if (SpotShadowSource) SpotShadowSource->MarkMipmapsSubmitted(submission);
    if (PointShadowSource) PointShadowSource->MarkMipmapsSubmitted(submission);
    if (FXSubmitted) {
        FXSubmitted->store(true);
        FXTemporal->LastSubmitted = FXSubmitted;
    }
    if (Temporal) {
        if (auto& current=Temporal->Current) {
            current->Writer=submission;
            current->Color->TemporalWriter=submission;
        }
        Temporal->Submitted->store(true);
    }
    if (SpatialReflectionSubmitted) SpatialReflectionSubmitted->store(true);
    if (ExposureMeter) {
        ExposureMeter->Current->GainReceipt = submission;
        ExposureMeter->Current->GainWriter = ExposureMeter->Submitted;
        ExposureMeter->Submitted->Publish(submission);
    }
    if (ShutterSubmitted) ShutterSubmitted->store(true);
    if (OpaqueBeforeTransmission) OpaqueBeforeTransmission->MarkMipmapsSubmitted(submission);
    if (TransmissionLighting) TransmissionLighting->MarkMipmapsSubmitted(submission);
    if(TemporalSource)TemporalSource->MarkMipmapsSubmitted(submission);
    if(MotionSource)MotionSource->MarkMipmapsSubmitted(submission);
    if(CoverageSource)CoverageSource->MarkMipmapsSubmitted(submission);
    if (ComputeSource) ComputeSource->MarkMipmapsSubmitted(submission);
    if (OpticalGuide) OpticalGuide->MarkMipmapsSubmitted(submission);
    else if (World) World->MarkMipmapsSubmitted(submission);
    if (SpatialSource) SpatialSource->MarkMipmapsSubmitted(submission);
    if (PlanarSource) PlanarSource->MarkMipmapsSubmitted(submission);
    if (DisplaySource) DisplaySource->MarkMipmapsSubmitted(submission);
    for (const auto& image : Generate) image->LastWriter = submission;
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
        const auto count = 2 * (BloomPasses().size() + 1);
        const auto values = NS::RetainPtr(BloomCounters->resolveCounterRange(NS::Range::Make(0, count)));
        if (values && values->length() == count * sizeof(MTL4::TimestampHeapEntry)) {
            BloomTiming result;
            result.Valid = true;
            for (size_t i = 0; i <= BloomPasses().size(); ++i) {
                MTL4::TimestampHeapEntry entries[2];
                const auto* bytes = static_cast<const uint8_t*>(values->bytes());
                std::memcpy(entries, bytes + 2 * i * sizeof(entries[0]), sizeof(entries));
                const auto start = entries[0].timestamp, end = entries[1].timestamp;
                result.Valid &= start && end >= start;
                const auto phase = i == BloomPasses().size() ? 3 : int(BloomPasses()[i].Parameters.x);
                if (end >= start)
                    result.Milliseconds[phase] += double(end - start) * 1000. / BloomTimestampFrequency;
                if (i < BloomPasses().size())
                    result.WorkingBytes += BloomPasses()[i].Output->Targets[0]->allocatedSize();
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
    // Retirement can run outside the presentation pool. Drain the
    // autoreleased counter result after copying the completed timings.
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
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
MetalRenderer2DFrame::ReadProgram::ReadProgram(const MetalRenderer2DFrame& frame,uint64_t recording)
    : Input(&frame), Recording(recording)
{
    const MTL::PixelFormat formats[]{MTL::PixelFormatRGBA32Float,MTL::PixelFormatR32Sint,MTL::PixelFormatDepth32Float};
    const auto add=[&](unsigned i,size_t offset) {
        auto* t=Input.Planes[i];
        const auto row=i ? ScalarRow(frame.Width) : ColorRow(frame.Width);
        if (!t || t->pixelFormat()!=formats[i] || t->textureType()!=MTL::TextureType2D ||
            t->width()!=frame.Width || t->height()!=frame.Height || t->sampleCount()!=1 ||
            t->mipmapLevelCount()!=1 || t->storageMode()==MTL::StorageModeMemoryless)
            throw std::invalid_argument("Invalid framebuffer readback plane");
        Steps[Count++]={i,t,offset,row};
        Bytes=std::max(Bytes,offset+row*frame.Height);
    };
    if (frame.EditorPicking) {
        if (!frame.Editor || !frame.Editor->Pick) throw std::invalid_argument("Missing editor readback request");
        for (unsigned i=0;i<frame.Editor->Copies();++i) {
            const unsigned plane=frame.Editor->Plane(i);
            add(plane,(plane-1)*ScalarRow(frame.Width)*frame.Height);
        }
    } else {
        if (Input.Planes[0]) {
            add(0,0);
            add(1,Bytes);
        } else if (Input.Planes[1]) throw std::invalid_argument("Incomplete framebuffer readback");
        add(2,Bytes);
    }
}

void MetalRenderer2DFrame::Complete()
{
    if (FeedbackError->empty()) ResolveAmbientOcclusionTimings();
    if (!Result) return;
    auto& result=*Result;
    if (!FeedbackError->empty()) result.Error=*FeedbackError;
    else if (Readback) {
        // Poll has observed this slot's ordered event and successful feedback.
        if (!Read || !ReadStaging || ReadStaging!=Buffers[0].get() || StoredReceiver!=Read->Recording)
            throw std::logic_error("Missing completed framebuffer transfer");
        const auto* bytes=static_cast<const uint8_t*>(ReadStaging->contents());
        for (size_t i=0;i<Read->Count;++i) {
            const auto& step=Read->Steps[i];
            auto* output=step.Plane==0 ? static_cast<void*>(CompletedColor.data()) :
                step.Plane==1 ? static_cast<void*>(CompletedEntity.data()) : static_cast<void*>(CompletedDepth.data());
            const size_t size=size_t(Width)*(step.Plane ? 4 : 16);
            for (size_t y=0;y<Height;++y)
                std::memcpy(static_cast<uint8_t*>(output)+y*size,bytes+step.Offset+y*step.Pitch,size);
        }
        result.Color=std::move(CompletedColor);
        result.Entity=std::move(CompletedEntity);
        result.Depth=std::move(CompletedDepth);
    }
    result.Completed=true;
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
    try { PrepareAndAdmit(quad); }
    catch (...) { slot.Renderer2DBuffers.clear(); Account(); throw; }
    const auto serial = m_Serial + 1;
    auto result = std::make_shared<FramebufferReadback>();
    result->Serial = serial; result->Width = quad->Width; result->Height = quad->Height;
    if (quad->Readback) {
        const auto pixels=quad->Width*quad->Height;
        if (quad->Attachments->Targets[0]) {
            quad->CompletedColor.resize(pixels);
            quad->CompletedEntity.resize(pixels);
        }
        quad->CompletedDepth.resize(pixels);
    }
    SubmitOffscreen(quad,{});
    quad->Result = result;
    return result;
}

void MetalDevice::SubmitOffscreen(const std::shared_ptr<MetalRenderer2DFrame>& quad,
                                  const std::shared_ptr<MetalRayWork>& rays)
{
    auto& slot = m_Frames[m_Next];
    const auto serial = m_Serial + 1;
    auto options = NS::TransferPtr(MTL4::CommitOptions::alloc()->init());
    auto observer = m_Observer;
    auto feedbackError = quad ? quad->FeedbackError : nullptr;
    const bool trace=m_Trace;
    auto submission = slot.BeginSubmission(m_Registry.Device(), serial);
    options->addFeedbackHandler(MTL4::CommitFeedbackHandlerFunction([observer, feedbackError, trace, serial, submission](MTL4::CommitFeedback* feedback) {
        if(trace)std::fprintf(stderr,"M3_OFFSCREEN_FEEDBACK frame=%llu gpu_start=%.9f gpu_end=%.9f\n",
            (unsigned long long)serial,feedback->GPUStartTime(),feedback->GPUEndTime());
        std::lock_guard<std::mutex> lock(observer->Mutex); ++observer->Value.Feedbacks;
        if (auto* error = feedback->error()) { ++observer->Value.Errors; observer->Value.Error = error->localizedDescription()->utf8String(); if (feedbackError) *feedbackError = observer->Value.Error; }
        submission->Report(!feedback->error());
        observer->Changed.notify_all();
    }));
    slot.Allocator->reset(); // Poll proved completion before this slot can be selected.
    m_DirectionalRecording.reset();
    BeginCommands(slot);
    if (rays) {
        if (m_Inspection) m_Inspection->Encoding(rays->InspectionPacket,m_Recording);
        rays->Encode(m_Commands.get(),m_Recording,m_GraphStats);
    }
    else {
        m_Commands->useResidencySet(quad->Residency.get());
        EncodeRenderer2DFrame(quad);
    }
    m_Commands->endCommandBuffer();
    if (C1::active && quad) C1::active->CheckRecording();
    slot.Rays = rays ? rays : m_DirectionalRecording.lock(); slot.Quad = quad; slot.Completion.reset();
    const MTL4::CommandBuffer* buffers[] = {m_Commands.get()};
    m_Queue->commit(buffers, 1, options.get());
    if (C1::active && quad) C1::active->Submitted(submission.get());
    if (slot.Rays) {
        slot.Rays->Submitted(submission);
        if (!rays) m_RayState=slot.Rays->DirectionalState();
    }
    if (quad) quad->MarkMipmapsSubmitted(submission);
    m_Queue->signalEvent(m_Completed.get(), serial);
    slot.Pending = true;
    { std::lock_guard<std::mutex> lock(m_Observer->Mutex);
      auto& s = m_Observer->Value; ++s.Submitted; ++s.InFlight;
      s.PeakInFlight = std::max(s.PeakInFlight, s.InFlight); if (slot.Serial) ++s.SlotReuses; }
    if (m_Inspection) m_Inspection->Commit(serial,m_Recording,rays ? "ray" : "offscreen",m_GraphStats.Barriers);
    slot.Serial = serial; m_Serial = serial; m_Next = (m_Next + 1) % m_Frames.size(); Account();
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
    auto bind = [&](unsigned stage, unsigned slot, MTL::Texture* actual) {
        const auto& camera = *frame->CameraProgram;
        const auto& step = camera.Steps[camera.FocusStart+stage];
        pass.Arguments[stage]->setTexture(step.Binding(slot,actual),slot);
    };
    bind(0,0,world->Targets[2].get());
    bind(1,0,pass.Tiles->Targets[0].get());
    pass.Arguments[0]->setSamplerState(frame->OutputSampler->gpuResourceID(), 0);
    pass.Arguments[1]->setSamplerState(frame->OutputSampler->gpuResourceID(), 0);
    bind(2,0,world->Targets[0].get());
    bind(2,1,world->Targets[2].get());
    bind(2,2,pass.DilatedTiles->Targets[0].get());
    bind(3,0,pass.Prefiltered->Targets[0].get());
    bind(3,2,pass.DilatedTiles->Targets[0].get());
    const auto& sampler = frame->DefocusFallbackSampler ? frame->DefocusFallbackSampler : frame->LinearClampSampler;
    pass.Arguments[2]->setSamplerState(sampler->gpuResourceID(), 0);
    pass.Arguments[2]->setSamplerState(frame->OutputSampler->gpuResourceID(), 1);
    bind(2,8,(frame->Shutter ? frame->Shutter->Filtered.get() : world)->Targets[0].get());
    pass.Arguments[2]->setSamplerState(sampler->gpuResourceID(), 8);
    pass.Arguments[3]->setSamplerState(sampler->gpuResourceID(), 0);
    for (const auto& target : {pass.Tiles, pass.DilatedTiles, pass.Prefiltered, pass.Layers})
        for (const auto& texture : target->Targets)
            if (texture) frame->Residency->addAllocation(texture.get());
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
            const auto& camera = *frame->CameraProgram;
            const auto& step = camera.Steps[camera.ShutterStart+i];
            args->setTexture(step.Binding(unsigned(slot),inputs[slot]),slot);
            frame->Residency->addAllocation(inputs[slot]);
        }
        args->setSamplerState(frame->OutputSampler->gpuResourceID(), 4);
        frame->Residency->addAllocation(uniform.get());
        frame->Buffers.push_back(std::move(uniform));
    }
    frame->Residency->addAllocation(pass.Filtered->Targets[0].get());
}

void MetalDevice::EncodeCamera(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    auto reject = [&] {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Camera operation recording");
    };
    const auto& camera = *frame->CameraProgram;
    if (frame->CameraAdmitted!=&camera || !camera.Matches(*frame) ||
        frame->World->StoredReceiver!=m_Recording ||
        (frame->OpticalGuide && frame->OpticalGuide->StoredReceiver!=m_Recording) ||
        (frame->Shutter && frame->World->MotionSource->StoredReceiver!=m_Recording)) reject();
    frame->CameraAdmitted = nullptr;
    // The leading histogram and reduction share one compute encoder.
    if (camera.ShutterStart) EncodeExposure(frame);
    for (size_t i=camera.ShutterStart; i<camera.Steps.size(); ++i) {
        const auto& step = camera.Steps[i];
        const auto* output = step.Output;
        const bool focus = step.Owner==MetalCameraProgram::Effect::Focus;
        auto* arguments = focus ? frame->Defocus->Arguments[step.Index].get() : frame->Shutter->Arguments[step.Index].get();
        auto* counters = focus ? frame->Defocus->Counters.get() : frame->Shutter->Counters.get();
        auto spec = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
        spec->setRenderTargetWidth(output->Width);
        spec->setRenderTargetHeight(output->Height);
        for (unsigned slot=0; slot<output->Targets.size() && output->Targets[slot]; ++slot) {
            auto* color = spec->colorAttachments()->object(slot);
            color->setTexture(output->Targets[slot].get());
            color->setLoadAction(MTL::LoadActionDontCare);
            color->setStoreAction(MTL::StoreActionStore);
            if (color->texture()!=output->Targets[slot].get() || color->loadAction()!=MTL::LoadActionDontCare ||
                color->storeAction()!=MTL::StoreActionStore) reject();
        }
        // A fresh encoder and the unscissored fullscreen triangle cover the
        // complete target, including both near and far gather attachments.
        if (spec->renderTargetWidth()!=output->Width || spec->renderTargetHeight()!=output->Height ||
            !arguments || !step.Shader) reject();
        auto* render = m_Commands->renderCommandEncoder(spec.get());
        if (!render) reject();
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageAll, MTL4::VisibilityOptionDevice);
        render->setRenderPipelineState(step.Shader->Pipeline());
        render->setArgumentTable(arguments, MTL::RenderStageFragment);
        const auto timestamp = step.Index*2;
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp);
        render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp+1);
        render->endEncoding();
    }
}

std::shared_ptr<MetalDirectionalStorage> MetalDevice::AcquireDirectionalStorage(uint32_t width, uint32_t height, bool mirror, bool editor)
{
    // Bounded by queue depth, regardless of size changes. No cache per view
    // or historical extent. Receipt success alone cannot retire CPU readers.
    static_assert(std::tuple_size_v<decltype(m_DirectionalPool)> == std::tuple_size_v<decltype(m_Frames)>);
    Check(MetalDirectionalTrial::Supported(width,height) && editor==m_Editor && !m_Registry.Device()->Failed, "directional target");
    Check(!TrimIdleMemory(), "pressure");
    const auto completed = m_Completed->signaledValue();
    const auto outputFormat=mirror ? MTL::PixelFormatRGBA16Float : MTL::PixelFormatR8Unorm;
    auto empty = m_DirectionalPool.end();
    std::shared_ptr<MetalDirectionalStorage> result;
    for (auto it = m_DirectionalPool.begin(); it != m_DirectionalPool.end(); ++it) {
        if (!*it) { empty = it; continue; }
        const auto& previous = (*it)->LastUse;
        if (it->use_count() == 1 && (!previous || previous->Valid(completed))) {
            if ((*it)->Visibility->pixelFormat()!=outputFormat || (*it)->Visibility->width()!=width ||
                (*it)->Visibility->height()!=height) {
                it->reset();
                empty=it;
                continue;
            }
            result = *it;
            break;
        }
    }
    const bool reuse = bool(result);
    if (!reuse) {
        Check(empty != m_DirectionalPool.end(), "all receiver sets leased");
        CheckMemoryGrowth("directional receiver");
        // Conservative row alignment. Account() checks actual backing, AS,
        // overlays and all readers together before any encoder starts.
        const uint64_t pixels=uint64_t((width+255u)&~255u)*height;
        Check(pixels*(mirror ? 40u : 33u)<=AvailableMemory(),"receiver memory budget");
        auto texture = [&](MTL::PixelFormat format, MTL::StorageMode mode, MTL::TextureUsage usage) {
            auto* desc = MTL::TextureDescriptor::texture2DDescriptor(format, width, height, false);
            desc->setStorageMode(mode);
            desc->setUsage(usage);
            auto image = NS::TransferPtr(m_Device->newTexture(desc));
            Check(bool(image), "directional allocation");
            return image;
        };
        result = std::make_shared<MetalDirectionalStorage>();
        for (size_t k = 0; k < result->Planes.size(); ++k) {
            auto& plane = result->Planes[k];
            plane.Width = width;
            plane.Height = height;
            plane.Role = k ? "receiver_plane" : "receiver_point";
            plane.Targets[0] = texture(MTL::PixelFormatRGBA32Float, MTL::StorageModePrivate,
                                      MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
            if (m_FailDirectionalForTesting) {
                m_FailDirectionalForTesting = false;
                throw std::runtime_error("injected partial receiver allocation");
            }
            // Only color 0 crosses this render pass. Retain the established
            // pipeline formats and depth test, without storing ID or depth.
            plane.Targets[1] = texture(MTL::PixelFormatR32Sint, MTL::StorageModeMemoryless, MTL::TextureUsageRenderTarget);
            plane.Targets[2] = texture(MTL::PixelFormatDepth32Float, MTL::StorageModeMemoryless, MTL::TextureUsageRenderTarget);
        }
        result->Visibility = texture(outputFormat, MTL::StorageModePrivate,
                                     MTL::TextureUsageShaderWrite | MTL::TextureUsageShaderRead);
        auto& live = m_AttachmentGenerations;
        live.erase(std::remove_if(live.begin(), live.end(), [](const auto& weak) { return weak.expired(); }), live.end());
        for (auto& plane : result->Planes)
            live.emplace_back(std::shared_ptr<const MetalFramebufferAttachments>(result, &plane));
        *empty = result;
    }
    for (auto& set : m_DirectionalPool) if (set) set->LastRequest = m_Serial + 1;
    std::lock_guard<std::mutex> lock(m_Observer->Mutex);
    auto& stats = m_Observer->Value;
    (reuse ? stats.AttachmentReuses : stats.AttachmentAllocations) += 2;
    return result;
}

void MetalDevice::DropDirectional(MetalRenderer2DFrame* consumer)
{
    auto& trial = consumer->Trial;
    auto parent=trial->Mirror ? trial->Resolve.lock() : nullptr;
    auto uniform=trial->ResolveUniform;
    if (trial->Mirror) {
        Check(parent && parent->World.get()==consumer && uniform,"lost mirror parent");
        parent->Residency->removeAllocation(trial->Output.get());
    }
    if (trial->Shadow) {
        const auto& atlas = consumer->ShadowInputs[0].Generation->Targets[2];
        for (size_t i = 0; i < consumer->Draws.size(); ++i) {
            const auto& draw = consumer->Draws[i];
            if (draw.IndexedMesh && draw.LocalLights && draw.Scene.Remap) {
                consumer->Arguments.at(2*i+1)->setAddress(draw.Scene.Lighting[5]->Address(),5);
                consumer->Arguments.at(2*i+1)->setTexture(consumer->DirectionalBinding(atlas.get()),
                    Renderer3DUniforms::ForwardMetalBindings::DirectionalShadow);
            }
        }
    }
    consumer->Residency->removeAllocation(trial->Output.get());
    if (trial->Editor) {
        trial->Editor->BudgetRefused=true;
        if (trial->Shadow) trial->Editor->Sun.Reason="Frame memory budget";
        if (trial->Mirror) trial->Editor->Mirror.Reason="Frame memory budget";
    }
    trial.reset();
    TrimDirectionalStorage();
    CompileImages(*consumer);
    if (parent) {
        CompileImages(*parent);
        const auto& fallback=*parent->Reflection;
        std::memcpy(uniform->contents(),&fallback.Parameters,sizeof(fallback.Parameters));
        parent->PresentationArguments->setTexture(fallback.Inputs[6]->gpuResourceID(),6);
        parent->Residency->addAllocation(fallback.Inputs[6]);
        parent->Residency->commit();
        std::fprintf(stderr,"A2R_FALLBACK frame budget\n");
    }
    consumer->Residency->commit();
}

void MetalDevice::PrepareAndAdmit(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    MetalRenderer2DFrame* consumer = nullptr;
    PrepareRenderer2DFrame(frame, &consumer);
    auto& slot = m_Frames[m_Next];
    slot.Renderer2DBuffers.resize(slot.Renderer2DCursor);
    try { Account(frame.get(), true); }
    catch (const MetalMemoryAdmissionError&) {
        if (!consumer) throw;
        // The whole frame, including the optional work, failed admission.
        // No encoding yet. Restore every conventional binding and plan before
        // retrying admission once. Never change a submitted argument table.
        DropDirectional(consumer);
        Account(frame.get(), true);
        std::fprintf(stderr, "A2H_FALLBACK prepare frame budget\n");
    }
}

MetalRenderer2DFrame::OpaqueProgram::OpaqueProgram(MetalRenderer2DFrame& frame, MTL::Device* device,
                                                   uint64_t recording)
    : View(&frame), Target(frame.Attachments.get()), Recording(recording), Samples(frame.OpaqueSamples),
      Count(frame.OpaqueDrawCount==frame.Draws.size() ? 2 : 3),
      Steps{{{Phase::Center,0,frame.OpaqueDrawCount}, {Phase::Resolve,0,frame.OpaqueDrawCount},
             {Phase::Resume,frame.OpaqueDrawCount,frame.Draws.size()}}}
{
    if (!frame.OpaqueDrawCount || frame.OpaqueDrawCount>frame.Draws.size() || Samples<=1 ||
        !Target->Targets[0] || !Target->Targets[1] || !Target->Targets[2])
        throw std::invalid_argument("Opaque raster scope");
    for (size_t i=0; i<frame.Draws.size(); ++i) {
        const auto& variant=frame.Draws[i].MultisampleShader;
        if (bool(variant)!=(i<frame.OpaqueDrawCount) || (variant && variant->RasterSamples()!=Samples))
            throw std::invalid_argument("Opaque raster variant");
    }

    auto desc=NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    desc->setTextureType(MTL::TextureType2DMultisample);
    desc->setStorageMode(MTL::StorageModeMemoryless);
    desc->setUsage(MTL::TextureUsageRenderTarget);
    desc->setWidth(frame.Width); desc->setHeight(frame.Height);
    desc->setSampleCount(Samples);
    for (size_t i=0; i<Tiles.size(); ++i) {
        desc->setPixelFormat(Target->Targets[i==0 ? 0 : 2]->pixelFormat());
        // The packet retains tile-only textures through completion.
        frame.OpaqueAttachments[i]=NS::TransferPtr(device->newTexture(desc.get()));
        Tiles[i]=frame.OpaqueAttachments[i].get();
        Check(Tiles[i]!=nullptr,"Cannot allocate multisampled world attachment");
    }
}

bool MetalRenderer2DFrame::OpaqueProgram::Matches(const MetalRenderer2DFrame& frame, uint64_t recording) const
{
    return View==&frame && Target==frame.Attachments.get() && Recording==recording &&
        Steps[Count-1].End==frame.Draws.size() && Tiles[0]==frame.OpaqueAttachments[0].get() &&
        Tiles[1]==frame.OpaqueAttachments[1].get();
}

void MetalDevice::PrepareDisplay(const std::shared_ptr<MetalRenderer2DFrame>& quad)
{
    NS::Error* error=nullptr;
    const auto& source = quad->DisplaySource ? quad->DisplaySource : quad;
    const auto filter = quad->Presentation.Extent == glm::uvec2(source->Width, source->Height)
        ? MTL::SamplerMinMagFilterNearest : MTL::SamplerMinMagFilterLinear;
    // Two immutable filter states are independent of texture generations.
    auto& cached=m_EditorOutputSamplers[filter==MTL::SamplerMinMagFilterLinear];
    if (quad->DisplaySource && cached) quad->OutputSampler=cached;
    else {
        auto sampler = NS::TransferPtr(MTL::SamplerDescriptor::alloc()->init());
        sampler->setMinFilter(filter); sampler->setMagFilter(filter);
        sampler->setSAddressMode(MTL::SamplerAddressModeClampToEdge); sampler->setTAddressMode(MTL::SamplerAddressModeClampToEdge);
        quad->OutputSampler = NS::TransferPtr(m_Device->newSamplerState(sampler.get()));
        if (quad->DisplaySource) cached=quad->OutputSampler;
    }
    auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    table->setInitializeBindings(true); table->setMaxTextureBindCount(2); table->setMaxSamplerStateBindCount(2);
    quad->OutputArguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
    Check(bool(quad->OutputSampler) && bool(quad->OutputArguments), "Cannot allocate output pass arguments");
    const auto& display=quad->DisplaySource ? source->Editor->Display : *quad->Player;
    quad->OutputArguments->setTexture(display.Binding(0,display.Color), 0);
    quad->OutputArguments->setTexture(display.Binding(1,source->Attachments->Targets[0].get()), 1);
    quad->OutputArguments->setSamplerState(quad->OutputSampler->gpuResourceID(), 1);
    quad->OutputArguments->setSamplerState(quad->OutputSampler->gpuResourceID(), 0);
    if (quad->DisplaySource && quad->DisplaySource->Editor->Outline) {
        const auto& program=*quad->DisplaySource->Editor;
        const auto& outline=*program.Outline;
        auto table = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
        table->setInitializeBindings(true); table->setMaxBufferBindCount(8); table->setMaxTextureBindCount(1);
        quad->OutlineArguments = NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error));
        struct alignas(16) Parameters { int32_t Entity, Radius, FlipY, Padding; glm::vec4 Color, OutputRect; };
        const Parameters values{outline.Entity, outline.Radius, 1, 0, outline.Color,
            glm::vec4(program.Display.Fit.Origin, program.Display.Fit.Extent)};
        auto buffer = AcquireRenderer2DBuffer(sizeof(values), &values);
        Check(bool(quad->OutlineArguments), "Cannot allocate outline argument table");
        quad->OutlineArguments->setAddress(buffer->gpuAddress(), 7);
        quad->OutlineArguments->setTexture(program.Display.Source->Targets[1]->gpuResourceID(), 0);
        quad->Residency->addAllocation(buffer.get()); quad->Buffers.push_back(std::move(buffer));
    }
}

void MetalDevice::PrepareRenderer2DFrame(const std::shared_ptr<MetalRenderer2DFrame>& quad,
                                         MetalRenderer2DFrame** directional)
{
    if (quad->Temporal) {
        const auto& owner=quad->Temporal->Submitted;
        if (!quad->MotionSource || !quad->MotionSource->TemporalInput(MetalTemporalRole::Center,owner) ||
            !quad->TemporalSource || !quad->TemporalSource->TemporalInput(MetalTemporalRole::Radiance,owner) ||
            bool(quad->CoverageSource)!=bool(quad->Temporal->GeometryComposite) ||
            (quad->CoverageSource && !quad->CoverageSource->TemporalInput(MetalTemporalRole::Coverage,owner)))
            throw std::invalid_argument("Temporal producer identity");
    }
    if (quad->Scaling ? !quad->Scaling->Matches(*quad) : bool(quad->SpatialSource))
        throw std::invalid_argument("Spatial packet identity");
    if (quad->Reflections && !quad->Reflections->Matches(*quad))
        throw std::invalid_argument("Reflection packet identity");
    if (quad->Composition ? !quad->Composition->Matches(*quad) : (quad->World && !quad->Reflections))
        throw std::invalid_argument("World packet identity");
    if (quad->Player ? !quad->Player->Matches(*quad) : (quad->OutputShader && !quad->DisplaySource))
        throw std::invalid_argument("Player presentation identity");
    // Reject a substituted packet before it can be prepared a second time.
    if (quad->Optical ? !quad->Optical->Matches(*quad) :
        bool(quad->OpaqueBeforeTransmission || quad->TransmissionLighting || quad->TransmissionSnapshot))
        throw std::invalid_argument("Transmission packet identity");
    if (quad->OpaqueBeforeTransmission) PrepareRenderer2DFrame(quad->OpaqueBeforeTransmission, directional);
    if (quad->TransmissionLighting) PrepareRenderer2DFrame(quad->TransmissionLighting, directional);
    if(quad->TemporalSource)PrepareRenderer2DFrame(quad->TemporalSource, directional);
    if(quad->MotionSource)PrepareRenderer2DFrame(quad->MotionSource, directional);
    if(quad->CoverageSource)PrepareRenderer2DFrame(quad->CoverageSource, directional);
    if (quad->AOSource) PrepareRenderer2DFrame(quad->AOSource, directional);
    if (quad->ShadowSource) PrepareRenderer2DFrame(quad->ShadowSource, directional);
    if (quad->SpotShadowSource) PrepareRenderer2DFrame(quad->SpotShadowSource, directional);
    if (quad->PointShadowSource) PrepareRenderer2DFrame(quad->PointShadowSource, directional);
    if (quad->ComputeSource) PrepareRenderer2DFrame(quad->ComputeSource, directional);
    if (quad->OpticalGuide) PrepareRenderer2DFrame(quad->OpticalGuide, directional);
    else if (quad->World) PrepareRenderer2DFrame(quad->World, directional);
    if (quad->SpatialSource) PrepareRenderer2DFrame(quad->SpatialSource, directional);
    if (quad->PlanarSource) PrepareRenderer2DFrame(quad->PlanarSource, directional);
    if (quad->DisplaySource || quad->Export) {
        const auto& source=quad->DisplaySource;
        if (!source || !source->Editor || !source->Editor->Matches(*quad))
            throw std::invalid_argument("Editor packet identity");
        PrepareRenderer2DFrame(source, directional);
        if (source->EditorAdmission.Recording!=m_Recording+1 || source->EditorAdmission.Program!=source->Editor.get())
            throw std::invalid_argument("Editor plan was not admitted");
        auto* target=quad->Attachments->Targets[0].get();
        Check(quad->Residency && target->device()==m_Device.get() && quad->Draws.empty(),
            "Editor display requires the UI batch and an empty destination");
        quad->Residency->addAllocation(target);
        PrepareDisplay(quad);
        return;
    }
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
        if (target->storageMode() != MTL::StorageModeMemoryless) quad->Residency->addAllocation(target.get());
    }
    if (quad->Readback)
        quad->Read=std::make_unique<const MetalRenderer2DFrame::ReadProgram>(*quad,m_Recording+1);
    quad->Buffers.push_back(quad->Read ? AcquireRenderer2DBuffer(quad->Read->Bytes) : NS::SharedPtr<MTL::Buffer>{});
    uint32_t indexCount = 6;
    for (const auto& draw : quad->Draws) if (!draw.IndexedMesh) indexCount = std::max(indexCount, draw.Count);
    std::vector<uint32_t> indices(indexCount);
    for (uint32_t q = 0; q < indexCount / 6; ++q) for (uint32_t i = 0; i < 6; ++i)
        indices[q * 6 + i] = q * 4 + Renderer2DQuadIndices[i];
    quad->Buffers.push_back(AcquireRenderer2DBuffer(indices.size() * sizeof(uint32_t), indices.data()));
    quad->ProfileSerial = m_Serial + 1;
    if (m_Scene) m_Scene->Admit(*quad);
    for (auto& draw : quad->Draws) {
        draw.DepthState=GetDepthState(draw.Raster);
        if (draw.IndexedMesh) {
            // Fullscreen sky has no scene row. Freeze its sole block before
            // either optional or conventional admission, just like a 2D stream.
            if (!draw.Scene.Vertices) {
                const auto& name=draw.Shader->Artifact().Name;
                const bool motion=name=="SkyMotion";
                const auto& bytes=draw.Uniforms[motion ? 5 : 6];
                if ((!motion && name!="EnvironmentSky") || draw.FirstIndex || draw.Count!=3 ||
                    bytes.size()!=(motion ? sizeof(Renderer3DUniforms::MotionData) : sizeof(Renderer3DUniforms::EnvironmentData)))
                    throw std::invalid_argument("Sky draw layout");
                auto buffer=AcquireRenderer2DBuffer(bytes.size(),bytes.data());
                draw.Stream=buffer.get();
                quad->Buffers.push_back(std::move(buffer));
            }
            continue;
        }
        const auto descriptorOffset = draw.DescriptorOffset();
        std::vector<uint8_t> upload(descriptorOffset + 512); // aligned immutable camera, vertex and descriptor slices
        std::memcpy(upload.data(), &draw.Camera, sizeof(draw.Camera));
        std::memcpy(upload.data() + 256, draw.Vertices.data(), draw.Vertices.size());
        std::array<MTL::ResourceID, 64> handles;
        for (size_t i = 0; i < 32; ++i)
        {
            const auto& texture = draw.Textures[i];
            Check(texture && texture->Texture->device() == m_Device.get(), "Quad texture belongs to a different device");
            handles[i] = texture->Texture->gpuResourceID(); handles[32 + i] = texture->Sampler->gpuResourceID();
        }
        static_assert(sizeof(handles) == 512, "Qualified tier-2 descriptor ABI");
        std::memcpy(upload.data() + descriptorOffset, handles.data(), sizeof(handles));
        auto buffer = AcquireRenderer2DBuffer(upload.size(), upload.data());
        draw.Stream=buffer.get();
        quad->Buffers.push_back(std::move(buffer));
    }
    if (!quad->LocalLights.empty() && std::getenv("HAZEL_PROFILE_FORWARD_VISIBILITY")) {
        const std::vector<uint64_t> initial(quad->Draws.size(), 0);
        quad->VisibilityCounts = AcquireRenderer2DBuffer(initial.size() * sizeof(uint64_t), initial.data());
        quad->Residency->addAllocation(quad->VisibilityCounts.get());
        quad->Buffers.push_back(quad->VisibilityCounts);
    }
    if (quad->RecordingMultisample)
        throw std::invalid_argument("Unclosed opaque raster scope");
    if (quad->OpaqueDrawCount || (!quad->Draws.empty() && quad->Draws.front().MultisampleShader))
        quad->Opaque=std::make_unique<const MetalRenderer2DFrame::OpaqueProgram>(*quad,m_Device.get(),m_Recording+1);
    if (quad->Reflections && quad->Reflections->Parameters.Options.w == 4) {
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
    if (m_Trace && quad->Reflections && !std::getenv("HAZEL_A2R_TIMING")) {
        auto counter = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
        counter->setType(MTL4::CounterHeapTypeTimestamp);
        counter->setCount(2);
        quad->ReflectionTimestamps = NS::TransferPtr(m_Device->newCounterHeap(counter.get(), &error));
        quad->ReflectionTimestampFrequency = m_Device->queryTimestampFrequency();
        if (quad->ReflectionTimestamps)
            quad->ReflectionTimestamps->invalidateCounterRange(NS::Range::Make(0, 2));
    }
    auto args = NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    args->setInitializeBindings(true); args->setMaxBufferBindCount(18);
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
            pass->CullCamera = camera;
            pass->CullExtent = constants;
            pass->Arguments->setAddress(pass->Buffer->gpuAddress(),0);
            pass->Arguments->setAddress(camera->gpuAddress(),1);pass->Arguments->setAddress(constants->gpuAddress(),2);
            pass->Arguments->setTexture(pass->Tiles->gpuResourceID(),0);
            for(auto buffer:{camera,constants}){quad->Residency->addAllocation(buffer.get());quad->Buffers.push_back(buffer);}
        }
        if(pass->Timing)pass->Timing->UploadMilliseconds+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-lightStart).count();
    }
    // Freeze table identities before graph admission. Only their backend
    // contents are populated afterwards using the accepted pages and slots.
    quad->Arguments.reserve(2*quad->Draws.size());
    for (size_t i=0;i<2*quad->Draws.size();++i) {
        auto table=NS::TransferPtr(m_Device->newArgumentTable(args.get(), &error));
        Check(bool(table),"Cannot allocate raster argument table");
        quad->Arguments.push_back(std::move(table));
    }
    while (auto t=quad->Trial) {
        try {
            Check(MetalDirectionalTrial::Supported(quad->Width,quad->Height) && !quad->OpaqueDrawCount &&
                  (!t->Shadow || quad->ShadowInputs[0].Generation) && quad->ShadowsReady(0),"target");
            Check(t->Matches(*quad),"hybrid recorded view, revision or receiver pair");
            if (t->Mirror) {
                auto parent=t->Resolve.lock();
                Check(parent && parent->World==quad && parent->Reflections && !parent->Reflections->Parameters.Options.w &&
                    !parent->Reflections->Parameters.Options.x && !parent->PlanarSource && !parent->OpticalGuide &&
                    parent->Width==quad->Width && parent->Height==quad->Height && parent->Attachments!=quad->Attachments,
                    "mirror destination");
                if (const auto* fault=std::getenv("HAZEL_A2R_FAULT");
                    t->Count && std::getenv("HAZEL_A2H_COUNT") && fault && !std::strcmp(fault,"partial")) m_FailDirectionalForTesting=true;
            }
            Check(directional && !*directional, "directional consumer");
            t->Storage = AcquireDirectionalStorage(quad->Width, quad->Height,t->Mirror!=0,bool(t->Editor));
            t->Output = t->Storage->Visibility;
            for (size_t k = 0; k < t->Receivers.size(); ++k) {
                auto& packet = t->Receivers[k];
                packet->Attachments = std::shared_ptr<const MetalFramebufferAttachments>(t->Storage, &t->Storage->Planes[k]);
                PrepareRenderer2DFrame(packet);
                size_t i=0;
                for(const auto& draw:quad->Draws) if(draw.LocalLights && draw.Scene.Remap) {
                    const auto& r=packet->Draws.at(i++);
                    Check(draw.Scene.Vertices && draw.Scene.Vertices==r.Scene.Vertices &&
                          draw.Scene.Indices==r.Scene.Indices && draw.Scene.Instance.lock()==r.Scene.Instance.lock() &&
                          draw.Scene.Material==r.Scene.Material && draw.Textures[0]==r.Textures[0] &&
                          draw.FirstIndex==r.FirstIndex && draw.Count && draw.Count==r.Count &&
                          draw.Scene.Binding.Indices.w==r.Scene.Binding.Indices.w,
                          "surface backing");
                    using namespace Renderer3DUniforms;
                    Check(draw.Scene.View && draw.Scene.View->Bytes==sizeof(ViewData) &&
                          r.Scene.View && r.Scene.View->Bytes==sizeof(ViewData) &&
                          r.Scene.History && r.Scene.History->Bytes==sizeof(MotionData),
                          "missing receiver camera");
                    const auto& surface=*static_cast<const ViewData*>(draw.Scene.View->Data());
                    const auto& receiver=*static_cast<const ViewData*>(r.Scene.View->Data());
                    const auto& motion=*static_cast<const MotionData*>(r.Scene.History->Data());
                    Check(surface.VP==t->VP && receiver.VP==t->VP && surface.Eye==receiver.Eye &&
                          glm::vec3(surface.Eye)==t->Eye && surface.LightDirection==receiver.LightDirection &&
                          surface.Incident==receiver.Incident &&
                          glm::vec2(motion.Valid.z,motion.Valid.w)==t->ReceiverCode(k),"receiver role or camera");
                    Check(draw.Raster.Viewport==glm::ivec4(0,0,quad->Width,quad->Height) &&
                        r.Raster.Viewport==draw.Raster.Viewport && !r.Raster.ClipEnabled && !draw.Raster.ClipEnabled &&
                        draw.Raster.Cull==r.Raster.Cull && draw.Raster.Clockwise==r.Raster.Clockwise &&
                        r.Raster.DepthTest && r.Raster.DepthWrite && r.Raster.Compare==DepthCompare::Less &&
                        draw.Raster.DepthTest && draw.Raster.DepthWrite && draw.Raster.Compare==DepthCompare::Less,"raster");
                }
                Check(i && i==packet->Draws.size(),"draw order");
            }
            auto& api=static_cast<MetalRendererAPI&>(RenderCommand::Backend());
            if (const auto* fault=std::getenv("HAZEL_A2R_FAULT"); t->Mirror && t->Count && std::getenv("HAZEL_A2H_COUNT") && fault) {
                if (!std::strcmp(fault,"device")) throw std::runtime_error("device unavailable");
                if (!std::strcmp(fault,"cancel")) throw std::runtime_error("cancel before dispatch");
            }
            if (t->Shadow) t->RayLighting=m_Scene->VisibilityLighting(*quad);
            t->Work=api.PrepareDirectional(*t);
            Check(bool(t->Work),"ray preparation");
            CompileImages(*quad);
            Check(quad->AdmittedRays==t->Work.get(),"missing admitted hybrid work");
            quad->Residency->addAllocation(t->Output.get());
            *directional = quad.get();
            t->ShadowFallback.reset();
            break;
        } catch(const std::exception& e) {
            if (t->Editor) {
                if (t->Mirror) t->Editor->Mirror.Reason=e.what();
                if (t->Shadow && !t->ShadowFallback)
                    t->Editor->Sun.Reason=t->Panel>=0 ? "Panel requires combined pass" : e.what();
            }
            else std::fprintf(stderr,"%s_FALLBACK prepare %s\n",t->Mirror?"A2R":"A2H",e.what());
            // No encoding or publication yet. Only an independently
            // recorded shadow packet from this exact view may replace it.
            auto fallback=std::move(t->ShadowFallback);
            if (!t->Mirror || !fallback || fallback->Mirror || !fallback->Shadow ||
                !fallback->Matches(*quad)) fallback.reset();
            quad->Trial=std::move(fallback);
        }
    }
    if(!quad->Trial) CompileImages(*quad);
    std::set<MTL::Texture*> textures;
    const auto encodingStart = m_GraphTrace ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const auto* program=quad->AdmittedRaster;
    for (size_t ordinal=0;program && ordinal<program->Batches.size();++ordinal)
    {
        const auto& draw=quad->Draws[ordinal];
        const auto& vertex=quad->Arguments[2*ordinal];
        const auto& fragment=quad->Arguments[2*ordinal+1];
        if (draw.IndexedMesh)
        {
            if (draw.Stream) {
                const bool motion=draw.Shader->Artifact().Name=="SkyMotion";
                fragment->setAddress(draw.Stream->gpuAddress(),motion ? 5 : 6);
                quad->Residency->addAllocation(draw.MeshIndices.get());
                if (!motion) {
                    const auto& sky=draw.Textures[5];
                    if (!sky->Image->Bytes) quad->Residency->addAllocation(sky->Texture.get());
                    fragment->setTexture(sky->Texture->gpuResourceID(),5);
                    fragment->setSamplerState(sky->Sampler->gpuResourceID(),5);
                }
                continue;
            }
            std::vector<uint8_t> upload;
            std::array<size_t, 8> offsets{};
            for (size_t binding = 0; binding < draw.Uniforms.size(); ++binding) if (!draw.Uniforms[binding].empty()) {
                offsets[binding] = upload.size();
                upload.insert(upload.end(), draw.Uniforms[binding].begin(), draw.Uniforms[binding].end());
                upload.resize((upload.size() + 255) & ~size_t(255));
            }
            const auto& scene = draw.Scene;
            const bool coverage = bool(scene.Descriptors);
            Check(coverage || !upload.empty(), "Indexed draw has no captured uniforms");
            NS::SharedPtr<MTL::Buffer> buffer;
            if (!upload.empty()) buffer = AcquireRenderer2DBuffer(upload.size(), upload.data());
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
                fragment->setTexture(draw.LocalLights->Tiles->gpuResourceID(), LightTiles);
            }
            if (scene.Vertices) {
                const auto vertices=scene.Vertices->Address();
                vertex->setAddress(vertices,16);
                vertex->setAddress(scene.Object->Address(),3);
                fragment->setAddress(scene.Object->Address(),3);
                if (scene.Previous) {
                    vertex->setAddress(scene.Previous->Address(),17);
                    vertex->setAddress(scene.History->Address(),5);
                    fragment->setAddress(scene.History->Address(),5);
                }
                if (coverage) {
                    vertex->setAddress(scene.View->Address(),2);
                    const auto descriptors=scene.Descriptors->Address();
                    fragment->setAddress(descriptors,0);
                    if (auto* p=C1::active; p && p->atlas && (p->atlas==quad.get() || p->root==quad.get())) {
                        if (p->bound==5) throw std::logic_error("C1 binding capacity");
                        p->bindings[p->bound++]={vertex.get(),fragment.get(),vertices,descriptors};
                    }
                    fragment->setAddress(scene.Material->Storage->Native->gpuAddress(),4);
                    fragment->setAddress(scene.Selection->Address(),scene.Remap ? 9 : 6);
                    if (scene.Remap) {
                        fragment->setAddress(scene.View->Address(),2);
                        fragment->setAddress(scene.Remap->Address(),10);
                        for (unsigned slot : {0u,1u,5u,6u})
                            if (scene.Lighting[slot])
                                fragment->setAddress(slot==5 && draw.LocalLights && quad->Trial && quad->Trial->Shadow ?
                                    quad->Trial->RayLighting->Address() : scene.Lighting[slot]->Address(),slot == 0 ? 8 : slot);
                    }
                }
            }
            for (size_t binding = 0; binding < DrawTextures; ++binding) if (auto texture = draw.Textures[binding]) {
                Check(texture->Texture->device() == m_Device.get(), "Material texture belongs to another device");
                if ((!texture->Image || !texture->Image->Bytes) && textures.insert(texture->Texture.get()).second) quad->Residency->addAllocation(texture->Texture.get());
                if (coverage && binding < MaterialTextureCount) continue;
                const auto index = coverage ? binding - MaterialTextureCount : 0;
                const auto unit = !coverage ? binding : draw.LocalLights ? EnvironmentUnits.at(index) : 11;
                const auto sampler = !coverage ? binding : draw.LocalLights ? EnvironmentSamplers.at(index) : 11;
                fragment->setTexture(texture->Texture->gpuResourceID(), unit);
                fragment->setSamplerState(texture->Sampler->gpuResourceID(), sampler);
            }
            if (scene.Remap)
                for (const auto& [slot, texture] : program->Surfaces[ordinal])
                    if (texture) {
                        if (quad->Trial && quad->Trial->Shadow && draw.LocalLights && slot==Renderer3DUniforms::ForwardMetalBindings::DirectionalShadow)
                            fragment->setTexture(quad->Trial->Output->gpuResourceID(),slot);
                        else {
                            auto* probe=C1::active;
                            const bool observe=probe && probe->root==quad.get() && probe->atlas &&
                                slot==Renderer3DUniforms::ForwardMetalBindings::DirectionalShadow;
                            auto* actual=observe && probe->stale ? probe->stale->Targets[2].get() : texture;
                            const bool directionalAtlas = draw.LocalLights && quad->ShadowInputs[0].Generation &&
                                slot == Renderer3DUniforms::ForwardMetalBindings::DirectionalShadow;
                            using namespace Renderer3DUniforms::ForwardMetalBindings;
                            const size_t local = slot == SpotShadow ? 1 : slot == PointShadow ? 2 : 0;
                            const auto id = !draw.LocalLights && quad->Optical ? quad->Optical->Binding(slot,actual) :
                                directionalAtlas ? quad->DirectionalBinding(actual) :
                                draw.LocalLights && local && quad->ShadowInputs[local].Generation ?
                                    quad->LocalBinding(local,actual) : actual->gpuResourceID();
                            if (draw.LocalLights && slot==Renderer3DUniforms::ForwardMetalBindings::ScreenAO) {
                                if (quad->AO && !quad->AO->Admitted) throw std::invalid_argument("AO not admitted");
                                auto* expected=quad->AO ? quad->AO->Admitted->Output : draw.Textures[0]->Texture.get();
                                if (actual!=expected || id._impl!=expected->gpuResourceID()._impl)
                                    throw std::invalid_argument("AO forward binding");
                            }
                            fragment->setTexture(id,slot);
                            if (observe) probe->Bind(*quad,fragment.get(),actual,id,slot);
                        }
                    }
            if (buffer) quad->Buffers.push_back(std::move(buffer));
            continue;
        }
        for (const auto& texture:draw.Textures)
            if (textures.insert(texture->Texture.get()).second) quad->Residency->addAllocation(texture->Texture.get());
        auto* buffer=draw.Stream;
        const auto descriptorOffset=draw.DescriptorOffset();
        vertex->setAddress(buffer->gpuAddress(), 0); vertex->setAddress(buffer->gpuAddress() + 256, 16);
        if (draw.Shader->Artifact().Name == "Renderer2D_Quad")
            fragment->setAddress(buffer->gpuAddress() + descriptorOffset, 0);
        else if (draw.Shader->Artifact().Name == "Renderer2D_Text") {
            fragment->setTexture(draw.Textures[0]->Texture->gpuResourceID(), 0);
            fragment->setSamplerState(draw.Textures[0]->Sampler->gpuResourceID(), 0);
        }
    }
    if (m_GraphTrace) m_GraphStats.EncodeUS +=
        std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-encodingStart).count();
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
        const auto& scale=*quad->Scaling;
        const auto& child=*quad->SpatialSource;
        const auto& pick=child.FXTemporal ? quad->MotionSource->Attachments : child.Attachments;
        auto* alpha=child.Attachments->Targets[0].get();
        auto* color=child.FXTemporal ? child.FXTemporal->Output() :
                    child.SpatialScaler ? child.SpatialScaler->Output() : alpha;
        MTL::Texture* bindings[]{color,pick->Targets[1].get(),pick->Targets[2].get(),alpha};
        for (unsigned i=0;i<4;++i) {
            auto* texture=bindings[i];
            quad->SpatialArguments->setTexture(scale.Binding(i,texture),i);
            if ((i==0 && (scale.Spatial || scale.Temporal)) || (scale.Temporal && (i==1 || i==2)))
                quad->Residency->addAllocation(texture);
        }
        quad->SpatialArguments->setSamplerState(quad->SpatialSampler->gpuResourceID(), 3);
        const glm::ivec4 extent{quad->Width,quad->Height,(scale.Spatial || scale.Temporal) ? 1 : 0,0};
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
    if (quad->Player) PrepareDisplay(quad);
    const bool warpColor = quad->Lens && quad->Lens->Presentation.Sensor.z != 0.f;
    const bool explicitWorldFilter = warpColor && !m_Device->supports32BitFloatFiltering();
    if (!quad->BloomPasses().empty() || quad->Defocus || quad->Shutter || (warpColor && !explicitWorldFilter)) {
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
    const auto cameraInput = [&](unsigned slot, MTL::Texture* actual, bool layers) {
        return quad->CameraProgram ? quad->CameraProgram->Export(slot,actual,layers) : actual->gpuResourceID();
    };
    const auto bindDefocusLayers = [&](MTL4::ArgumentTable& arguments, bool enabled, MTL::SamplerState& sampler) {
        const auto& world = (quad->OpticalGuide ? quad->OpticalGuide : quad->World)->Attachments;
        const auto& layers = enabled ? quad->Defocus->Layers : world;
        arguments.setTexture(cameraInput(4,world->Targets[2].get(),enabled), 4);
        arguments.setTexture(cameraInput(5,layers->Targets[0].get(),enabled), 5);
        arguments.setTexture(cameraInput(6,layers->Targets[enabled ? 1 : 0].get(),enabled), 6);
        const auto& bounds = enabled ? quad->Defocus->DilatedTiles : world;
        arguments.setTexture(cameraInput(7,bounds->Targets[0].get(),enabled), 7);
        const auto defocusSampler = enabled && quad->DefocusFallbackSampler
            ? quad->DefocusFallbackSampler->gpuResourceID() : sampler.gpuResourceID();
        arguments.setSamplerState(defocusSampler, 5);
        arguments.setSamplerState(defocusSampler, 6);
        const auto& layer = quad->Shutter ? quad->Shutter->Filtered : world;
        arguments.setTexture(cameraInput(8,layer->Targets[0].get(),enabled), 8);
        arguments.setSamplerState(quad->DefocusFallbackSampler
            ? quad->DefocusFallbackSampler->gpuResourceID() : sampler.gpuResourceID(), 8);
    };
    if (!quad->BloomPasses().empty()) {
        if (quad->BloomMetrics) {
            auto counters = NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
            counters->setType(MTL4::CounterHeapTypeTimestamp);
            const auto count = 2 * (quad->BloomPasses().size() + 1);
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
        if (quad->GlareRecording!=m_Recording+1)
            throw std::invalid_argument("Glare program not admitted");
        quad->BloomTables.clear();
        quad->BloomTables.reserve(quad->BloomPasses().size());
        for (const auto& pass : quad->BloomPasses()) {
            auto& bindings = quad->BloomTables.emplace_back(NS::TransferPtr(m_Device->newArgumentTable(table.get(), &error)));
            Check(bool(bindings), "Cannot allocate bloom filter bindings");
            const bool defocus = quad->Defocus && pass.Parameters.x == 0;
            const glm::vec4 parameters[]{pass.Parameters, defocus ? defocusLens : glm::vec4(0),
                glm::vec4(0, 0, pass.Parameters.x == 0 ? shutterMode : 0.f, 0)};
            auto uniform = AcquireRenderer2DBuffer(sizeof(parameters), parameters);
            bindings->setAddress(uniform->gpuAddress(), 5);
            bindings->setTexture(MetalBloomProgram::Binding(pass.Source->Targets[0].get(),pass.Input), 0);
            bindings->setTexture(MetalBloomProgram::Binding(pass.Fine->Targets[0].get(),pass.Detail), 1);
            bindings->setSamplerState(quad->LinearClampSampler->gpuResourceID(), 0);
            bindings->setSamplerState(quad->LinearClampSampler->gpuResourceID(), 1);
            bindDefocusLayers(*bindings.get(), defocus, *quad->LinearClampSampler.get());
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
        const auto* reflection=quad->Reflection.get();
        auto uniform = reflection ? AcquireRenderer2DBuffer(sizeof(reflection->Parameters), &reflection->Parameters) :
            AcquireRenderer2DBuffer(sizeof(presentation), &presentation);
        Check(bool(quad->PresentationArguments) && bool(quad->OutputSampler) && bool(uniform), "Cannot allocate world presentation bindings");
        quad->PresentationArguments->setAddress(uniform->gpuAddress(), 5);
        const auto& composition=quad->Composition;
        for (unsigned slot=0; !reflection && slot<2; ++slot) {
            auto* texture=quad->World->Attachments->Targets[slot].get();
            quad->PresentationArguments->setTexture(composition ? composition->Binding(slot,texture) :
                texture->gpuResourceID(), slot);
        }
        const auto& worldSampler = warpColor && !explicitWorldFilter ? quad->LinearClampSampler : quad->OutputSampler;
        quad->PresentationArguments->setSamplerState(worldSampler->gpuResourceID(), 0);
        if (reflection) {
            quad->ReflectionTable=quad->PresentationArguments.get();
            if (reflection->Mirror()) quad->World->Trial->ResolveUniform=uniform;
            for (unsigned slot=0;slot<reflection->Inputs.size();++slot) {
                auto* t=reflection->Inputs[slot];
                quad->ReflectionTable->setTexture(t->gpuResourceID(),slot);
                if (slot>=6) quad->Residency->addAllocation(t);
            }
            quad->ReflectionTable->setSamplerState(quad->OutputSampler->gpuResourceID(),6);
        } else {
            auto glow = quad->BloomPasses().empty() ? quad->World->Attachments : quad->BloomPasses().back().Output;
            const auto& sampler = quad->LinearClampSampler ? quad->LinearClampSampler : quad->OutputSampler;
            quad->PresentationArguments->setTexture(MetalBloomProgram::Binding(glow->Targets[0].get(),
                quad->Glare ? quad->Glare->Terminal : quad->World->Attachments->Targets[0].get()), 2);
            quad->PresentationArguments->setSamplerState(sampler->gpuResourceID(), 2);
            const auto gain = quad->ExposureMeter ? quad->ExposureMeter->Current : quad->World->Attachments;
            quad->PresentationArguments->setTexture(cameraInput(3,gain->Targets[0].get(),false), 3);
            bindDefocusLayers(*quad->PresentationArguments.get(), quad->Defocus.has_value(), *sampler.get());
            if (quad->OpticalGuide)
                quad->PresentationArguments->setTexture(composition->Binding(4,quad->World->Attachments->Targets[2].get()),4);
            const auto& fallback = quad->World->Attachments->Targets[0];
            const auto& flare = quad->Lens && quad->Lens->Flare ? quad->Lens->Flare->Targets[0] : fallback;
            const auto dirt = quad->Lens ? quad->Lens->Dirt : nullptr;
            quad->PresentationArguments->setTexture(MetalBloomProgram::Binding(flare.get(),
                quad->Glare && quad->Glare->Flare ? quad->Glare->Flare : fallback.get()), 9);
            quad->PresentationArguments->setSamplerState(sampler->gpuResourceID(), 9);
            quad->PresentationArguments->setTexture(composition->Binding(10,(dirt ? dirt->Texture : fallback).get()), 10);
            quad->PresentationArguments->setSamplerState((dirt ? dirt->Sampler : sampler)->gpuResourceID(), 10);
            if (dirt) quad->Residency->addAllocation(dirt->Texture.get());
            const auto& lut = quad->ColorLUT;
            quad->PresentationArguments->setTexture(composition->Binding(11,(lut ? lut->Texture : fallback).get()), 11);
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
        lens.Arguments->setTexture(MetalBloomProgram::Binding(lens.HighlightSource->Targets[0].get(),
            quad->Glare->Steps[quad->Glare->Highlight].Target), 0);
        lens.Arguments->setSamplerState(quad->LinearClampSampler->gpuResourceID(), 0);
        quad->Residency->addAllocation(lens.Flare->Targets[0].get());
        quad->Residency->addAllocation(uniform.get());
        quad->Buffers.push_back(std::move(uniform));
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
void MetalDevice::EncodeRenderer2DFrame(const std::shared_ptr<MetalRenderer2DFrame>& quad,
                                        const MetalRenderer2DFrame* spatialConsumer)
{
    // Trial owns the native work through submission. An abandoned recording
    // cannot supply a second attempt, even with the same receiver pool slot.
    const auto& trial=quad->Trial;
    if (trial ? (!trial->Work || trial->Work.get()!=quad->AdmittedRays || !trial->Matches(*quad) ||
                 !trial->Work->MatchesDirectional(*trial,m_Recording)) : quad->AdmittedRays!=nullptr) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Hybrid recording identity");
    }
    if (m_Inspection) m_Inspection->Encoding(quad->InspectionPacket,m_Recording);
    const auto* segments=quad->OpaqueAdmitted;
    if (segments!=quad->Opaque.get() || (segments ? !segments->Matches(*quad,m_Recording) :
        bool(quad->OpaqueAttachments[0] || quad->OpaqueAttachments[1]))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Opaque raster admission");
    }
    quad->Skin.Encode(m_Commands.get(),m_Recording,m_GraphStats);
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
        if (quad->ComputeSource->StoredReceiver!=m_Recording) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Missing compute input");
        }
        auto* compute = m_Commands->computeCommandEncoder();
        Check(compute != nullptr, "Cannot encode native color compute pass");
        compute->barrierAfterQueueStages(MTL::StageAll, MTL::StageDispatch | MTL::StageBlit, MTL4::VisibilityOptionDevice);
        compute->setComputePipelineState(quad->Compute->Native());
        compute->setArgumentTable(quad->ComputeArguments.get());
        compute->dispatchThreads({quad->Width, quad->Height, 1}, {8,8,1});
        for (size_t i = 1; i < 3; ++i) compute->copyFromTexture(quad->ComputeSource->Attachments->Targets[i].get(), quad->Attachments->Targets[i].get());
        compute->barrierAfterStages(MTL::StageDispatch | MTL::StageBlit, MTL::StageAll, MTL4::VisibilityOptionDevice);
        compute->endEncoding();
        // DispatchColorTo also stores the signed ID and depth via the two
        // ordered blits above. This branch does not enter the raster encoder.
        quad->StoredReceiver=m_Recording;
    }
    if (quad->SpatialSource) {
        m_Commands->useResidencySet(quad->SpatialSource->Residency.get());
        EncodeRenderer2DFrame(quad->SpatialSource,quad.get());
        const auto& scale=*quad->Scaling;
        if (scale.Source->StoredReceiver!=m_Recording ||
            ((scale.Temporal || scale.Spatial) && scale.Source->ScaledRecording!=m_Recording) ||
            (scale.Temporal && (scale.Center->StoredReceiver!=m_Recording || scale.Vectors->StoredReceiver!=m_Recording))) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Missing spatial producer");
        }

    }
    if (quad->DisplaySource) {
        const auto& source=*quad->DisplaySource;
        const auto& ticket=source.EditorAdmission;
        if (!ticket.Program || ticket.Program!=source.Editor.get() || ticket.Recording!=m_Recording ||
            !ticket.Program->Matches(*quad)) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Unadmitted editor output");
        }
        const auto& program=*ticket.Program;
        m_Commands->useResidencySet(source.Residency.get());
        EncodeRenderer2DFrame(quad->DisplaySource);
        if (source.StoredReceiver!=m_Recording || (program.Display.Scaler && source.ScaledRecording!=m_Recording) ||
            ticket.Copied!=program.Copies()) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Incomplete editor source");
        }
        auto pass = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
        auto* color = pass->colorAttachments()->object(0);
        color->setTexture(program.Target->Targets[0].get());
        const auto& output = program.Display.Fit;
        color->setLoadAction(MTL::LoadActionClear);
        color->setClearColor(MTL::ClearColor(0,0,0,1)); color->setStoreAction(MTL::StoreActionStore);
        if (color->texture()!=quad->Attachments->Targets[0].get() || color->level() || color->slice() ||
            color->loadAction()!=MTL::LoadActionClear || color->storeAction()!=MTL::StoreActionStore) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Editor destination store");
        }
        auto* render = m_Commands->renderCommandEncoder(pass.get());
        if (!render) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot encode editor output"); }
        render->setViewport({double(output.Origin.x), double(output.Origin.y), double(output.Extent.x), double(output.Extent.y), 0, 1});
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageFragment, MTL4::VisibilityOptionDevice);
        unsigned draws=0;
        const auto draw=[&](MetalShader* shader, MTL4::ArgumentTable* table) {
            render->setRenderPipelineState(shader->Pipeline());
            render->setArgumentTable(table, MTL::RenderStageFragment);
            render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            ++draws;
        };
        draw(program.Shader,quad->OutputArguments.get());
        if (program.Outline) draw(program.Outline->Shader.get(),quad->OutlineArguments.get());
        render->endEncoding();
        if (draws!=1u+bool(program.Outline)) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Incomplete editor draw sequence");
        }
        quad->StoredReceiver=m_Recording;
        return;
    }
    if (quad->OpaqueBeforeTransmission) {
        m_Commands->useResidencySet(quad->OpaqueBeforeTransmission->Residency.get());
        EncodeRenderer2DFrame(quad->OpaqueBeforeTransmission);
        m_Commands->useResidencySet(quad->TransmissionLighting->Residency.get());
        EncodeRenderer2DFrame(quad->TransmissionLighting);
        const auto& optical = *quad->Optical;
        if (!optical.Matches(*quad) || quad->OpaqueBeforeTransmission->StoredReceiver!=m_Recording ||
            quad->TransmissionLighting->StoredReceiver!=m_Recording) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Transmission child store");
        }
        auto* copy=m_Commands->computeCommandEncoder();
        Check(copy!=nullptr, "Cannot capture immutable opaque transmission input");
        copy->barrierAfterQueueStages(MTL::StageAll, MTL::StageBlit, MTL4::VisibilityOptionDevice);
        unsigned copied = 0;
        for (auto i : optical.Copies) {
            auto* source = optical.Target->Targets[i].get();
            auto* destination = optical.Snapshot->Targets[i].get();
            copy->copyFromTexture(source,destination);
            if (source==quad->Attachments->Targets[i].get() && destination==quad->TransmissionSnapshot->Targets[i].get())
                copied |= 1u << i;
        }
        copy->barrierAfterStages(MTL::StageBlit, MTL::StageAll, MTL4::VisibilityOptionDevice);
        copy->endEncoding();
        if (copied!=5) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Transmission snapshot copies");
        }
    }
    const auto* reflection=quad->Reflection.get();
    if (bool(quad->Reflections)!=bool(reflection) || (reflection &&
        (!reflection->Matches(*quad) || reflection->Recording!=m_Recording ||
         quad->ReflectionTable!=quad->PresentationArguments.get()))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Unadmitted reflection program");
    }
    const bool tiled=reflection && reflection->Tiled();
    unsigned reflectionSteps=0;
    if (quad->World) {
        const auto& producer = quad->OpticalGuide ? quad->OpticalGuide : quad->World;
        m_Commands->useResidencySet(producer->Residency.get());
        EncodeRenderer2DFrame(producer);
        if (const auto& input=quad->Composition; input &&
            (!input->Matches(*quad) || input->Sharp->StoredReceiver!=m_Recording ||
             producer->StoredReceiver!=m_Recording || lensWarp!=input->Warp)) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Missing sharp or optical store");
        }
        if(auto t=producer->Trial; t && t->Mirror)
            Check(t->Resolve.lock()==quad && producer->StoredReceiver==m_Recording &&
                  t->ResolveUniform && t->Work==m_DirectionalRecording.lock(),"mirror producer not stored");
        if (reflection && reflection->Planar.Writer) {
            m_Commands->useResidencySet(quad->PlanarSource->Residency.get());
            EncodeRenderer2DFrame(quad->PlanarSource);
        }
        if (reflection && !reflection->Matches(*quad,m_Recording)) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Missing reflection store");
        }
        if (quad->CameraProgram) EncodeCamera(quad);
        auto* counters = quad->BloomCounters.get();
        size_t timestamp = 0;
        const auto* glare = quad->Glare.get();
        if (glare && (quad->GlareRecording!=m_Recording || glare->Guide!=producer.get() ||
                      producer->StoredReceiver!=m_Recording || glare->Required!=quad->BloomTables.size())) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Glare recording identity");
        }
        // A full-screen triangle with the default viewport and scissor overwrites
        // the complete, single-level output. Flare uses additive draws on black.
        const auto checkStore = [&](auto* color, MTL::Texture* target, MTL::LoadAction load) {
            const auto clear = color->clearColor();
            if ((load==MTL::LoadActionClear && (clear.red!=0 || clear.green!=0 || clear.blue!=0 || clear.alpha!=0)) ||
                color->texture()!=target || color->level() || color->slice() || color->resolveTexture() ||
                color->loadAction()!=load || color->storeAction()!=MTL::StoreActionStore) {
                m_Commands->endCommandBuffer();
                throw std::invalid_argument("Glare native store");
            }
        };
        size_t filtered = 0;
        for (const auto& bloom : quad->BloomPasses()) {
            auto pass = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
            auto* color = pass->colorAttachments()->object(0);
            color->setTexture(bloom.Output->Targets[0].get());
            color->setLoadAction(MTL::LoadActionDontCare);
            color->setStoreAction(MTL::StoreActionStore);
            checkStore(color,bloom.Target,MTL::LoadActionDontCare);
            auto* render = m_Commands->renderCommandEncoder(pass.get());
            Check(render != nullptr, "Cannot encode HDR bloom filter");
            // Includes readers of this per-view scratch from earlier frames.
            render->barrierAfterQueueStages(MTL::StageAll, MTL::StageAll, MTL4::VisibilityOptionDevice);
            render->setRenderPipelineState(quad->BloomShader->Pipeline());
            render->setArgumentTable(quad->BloomTables[filtered].get(), MTL::RenderStageFragment);
            if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp++);
            render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp++);
            render->endEncoding();
            ++filtered;
        }
        if (glare && filtered!=glare->Required) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Incomplete bloom recording");
        }
        if (glare && glare->Flare) {
            const auto& lens = *quad->Lens;
            auto spec = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
            spec->setRenderTargetWidth(lens.Flare->Width);
            spec->setRenderTargetHeight(lens.Flare->Height);
            auto* color = spec->colorAttachments()->object(0);
            color->setTexture(lens.Flare->Targets[0].get());
            color->setClearColor(MTL::ClearColor(0.,0.,0.,0.));
            color->setLoadAction(MTL::LoadActionClear);
            color->setStoreAction(MTL::StoreActionStore);
            checkStore(color,glare->Flare,MTL::LoadActionClear);
            auto* render = m_Commands->renderCommandEncoder(spec.get());
            Check(render != nullptr, "Cannot encode lens flare");
            render->barrierAfterQueueStages(MTL::StageAll, MTL::StageAll, MTL4::VisibilityOptionDevice);
            render->setRenderPipelineState(lens.Shader->Pipeline());
            render->setArgumentTable(lens.Arguments.get(), MTL::RenderStageVertex | MTL::RenderStageFragment);
            auto* counters = lens.Counters.get();
            if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageVertex, counters, 0);
            if (glare->Instances) {
                render->drawPrimitives(MTL::PrimitiveTypeTriangleStrip, NS::UInteger(0), NS::UInteger(4), glare->Instances);
            } else {
                render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
            }
            if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, 1);
            render->endEncoding();
        }
        if (tiled) {
            auto spec = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
            const MTL::SamplePosition positions[] = {{.25f,.25f},{.75f,.25f},{.25f,.75f},{.75f,.75f}};
            spec->setSamplePositions(positions, 4);
            auto* radiance = spec->colorAttachments()->object(0);
            radiance->setTexture(reflection->Tiles[0]);
            radiance->setResolveTexture(quad->Attachments->Targets[0].get());
            radiance->setLoadAction(MTL::LoadActionClear);
            radiance->setStoreAction(MTL::StoreActionMultisampleResolve);
            auto* sampleIdentity = spec->colorAttachments()->object(1);
            sampleIdentity->setTexture(reflection->Tiles[1]);
            sampleIdentity->setLoadAction(MTL::LoadActionClear);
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
            ++reflectionSteps;
        }
        if (!lensWarp) {
            auto* copy = m_Commands->computeCommandEncoder();
            if (!copy) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot encode world depth transfer"); }
            copy->barrierAfterQueueStages(MTL::StageAll, MTL::StageBlit, MTL4::VisibilityOptionDevice);
            if (tiled) {
                copy->copyFromTexture(reflection->Inputs[7],reflection->Destination.Planes[1]);
                ++reflectionSteps;
            }
            auto* from=reflection ? reflection->Depth() : quad->World->Attachments->Targets[2].get();
            auto* to=quad->Attachments->Targets[2].get();
            if (const auto& input=quad->Composition; input &&
                (from!=input->Source->Targets[2].get() || to!=input->Target->Targets[2].get() ||
                 from->pixelFormat()!=to->pixelFormat() || from->width()!=to->width() || from->height()!=to->height())) {
                copy->endEncoding();
                m_Commands->endCommandBuffer();
                throw std::invalid_argument("World depth transfer");
            }
            copy->copyFromTexture(from,to);
            if (reflection) ++reflectionSteps;
            copy->barrierAfterStages(MTL::StageBlit, MTL::StageAll, MTL4::VisibilityOptionDevice);
            copy->endEncoding();
        }
    }
    if (!quad->ComputeSource) {
    std::set<MTL::Texture*> mipmaps;
    for (const auto& image : quad->Generate) {
        if (image->Native.Recording == m_Recording) continue;
        mipmaps.insert(image->Native.Texture.get());
        ++m_GraphStats.MipWrites;
    }
    if (!mipmaps.empty()) {
        auto* compute = m_Commands->computeCommandEncoder();
        if (!compute) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot encode texture mipmap generation"); }
        for (auto* texture : mipmaps) {
            compute->generateMipmaps(texture);
            if (auto* p=C1::active; p && p->atlas==quad.get() &&
                texture==quad->Draws.front().Textures[0]->Texture.get()) {
                p->mips=m_Recording;
                p->Log("mips","recording=%llu id=%llu",C1::Probe::U(m_Recording),p->ID(texture));
            }
        }
        compute->endEncoding();
        for (const auto& image : quad->Generate) image->Native.Recording=m_Recording;
    }
    if (auto t=quad->Trial) {
        Check(m_DirectionalRecording.expired(),"multiple directional requests");
        for(const auto& r:t->Receivers) {
            m_Commands->useResidencySet(r->Residency.get());
            EncodeRenderer2DFrame(r);
            Check(r->StoredReceiver==m_Recording,"missing receiver store");
        }
        if (m_Inspection) m_Inspection->Encoding(t->Work->InspectionPacket,m_Recording);
        t->Work->Encode(m_Commands.get(),m_Recording,m_GraphStats);
        m_DirectionalRecording=t->Work;
        quad->WaitForSurfaceInputs=true;
    }
    if (quad->AO && (quad->AO->Recording!=m_Recording || quad->AO->Resources->EncodedBy.lock()!=quad->AO)) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("AO not encoded for this view");
    }
    if (!quad->ShadowsReady(m_Recording)) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Shadow depth not stored in this recording");
    }
    auto pass = NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
    for (size_t i = 0; i < quad->Attachments->Targets.size(); ++i)
    {
        if(i==2 || !quad->Attachments->Targets[i])continue;
        auto* attachment = pass->colorAttachments()->object(i<2 ? i : i-1);
        attachment->setTexture(quad->Attachments->Targets[i].get()); attachment->setLoadAction((quad->Temporal || tiled || quad->OpaqueBeforeTransmission) ? MTL::LoadActionLoad : MTL::LoadActionClear);
        attachment->setStoreAction(quad->Attachments->Targets[i]->storageMode() == MTL::StorageModeMemoryless ?
            MTL::StoreActionDontCare : MTL::StoreActionStore);
        attachment->setClearColor(i == 0 ? MTL::ClearColor{quad->Clear.r, quad->Clear.g, quad->Clear.b, quad->Clear.a} : (i == 1 ? MTL::ClearColor{double(quad->ClearEntity), 0, 0, 0} : MTL::ClearColor{0, 0, 0, 0}));
    }
    pass->depthAttachment()->setTexture(quad->Attachments->Targets[2].get()); pass->depthAttachment()->setLoadAction(((quad->World && !lensWarp) || quad->Temporal || quad->OpaqueBeforeTransmission) ? MTL::LoadActionLoad : MTL::LoadActionClear);
    const auto& depthTarget = quad->Attachments->Targets[2];
    pass->depthAttachment()->setStoreAction(depthTarget && depthTarget->storageMode() == MTL::StorageModeMemoryless ?
        MTL::StoreActionDontCare : MTL::StoreActionStore);
    pass->depthAttachment()->setClearDepth(1);
    if (quad->VisibilityCounts) {
        pass->setVisibilityResultBuffer(quad->VisibilityCounts.get());
        pass->setVisibilityResultType(MTL::VisibilityResultTypeReset);
    }
    for(const auto &local:quad->LocalLights)if(local->Counters)m_Commands->writeTimestampIntoHeap(local->Counters.get(),2);
    if (auto* probe=C1::active) {
        probe->Begin(*quad,pass.get(),m_Recording);
        if (probe->failure) {
            m_Commands->endCommandBuffer();
            probe->Reject();
        }
    }

    const auto& colorTarget=quad->Attachments->Targets[0];
    const bool ambient=quad->QueueOrderedProducer && colorTarget &&
                       colorTarget->pixelFormat()==MTL::PixelFormatRGB10A2Unorm;
    const auto storedAttachments = [&](bool resumed) {
        for (size_t i=0; i<quad->Attachments->Targets.size(); ++i) {
            auto* target = quad->Attachments->Targets[i].get();
            if (!target) continue;
            const MTL::RenderPassAttachmentDescriptor* attachment = i==2 ?
                static_cast<MTL::RenderPassAttachmentDescriptor*>(pass->depthAttachment()) :
                static_cast<MTL::RenderPassAttachmentDescriptor*>(pass->colorAttachments()->object(i<2 ? i : i-1));
            if (attachment->texture()!=target || attachment->level() || attachment->slice() ||
                attachment->resolveTexture() || attachment->storeAction()!=MTL::StoreActionStore ||
                (resumed && attachment->loadAction()!=MTL::LoadActionLoad) ||
                (segments && !resumed && attachment->loadAction()!=MTL::LoadActionClear)) return false;
        }
        return true;
    };
    if ((quad->ReflectionInput || reflection) && (!storedAttachments(tiled) ||
        pass->depthAttachment()->loadAction()!=(reflection ? MTL::LoadActionLoad : MTL::LoadActionClear))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Reflection attachment store");
    }
    if (segments && !storedAttachments(false)) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Opaque center store");
    }
    if ((quad->Optical || quad->TransmissionProducer) && !storedAttachments(bool(quad->Optical))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Transmission attachment store");
    }
    if (quad->TemporalOwner && !quad->Optical) {
        const auto& planes=quad->Attachments->Targets;
        const bool vectors=quad->TemporalRole!=MetalTemporalRole::Radiance;
        auto* id=pass->colorAttachments()->object(1);
        auto* depth=pass->depthAttachment();
        auto* color=pass->colorAttachments()->object(0);
        const auto zero=color->clearColor();
        if (!quad->TemporalInput(quad->TemporalRole,quad->TemporalOwner) || !storedAttachments(false) ||
            !planes[1] || planes[1]->pixelFormat()!=MTL::PixelFormatR32Sint ||
            !planes[2] || planes[2]->pixelFormat()!=MTL::PixelFormatDepth32Float ||
            bool(planes[0])!=(quad->TemporalRole!=MetalTemporalRole::Coverage) ||
            (planes[0] && planes[0]->pixelFormat()!=MTL::PixelFormatRGBA32Float) ||
            (vectors && (id->loadAction()!=MTL::LoadActionClear || id->clearColor().red!=-1 ||
                depth->loadAction()!=MTL::LoadActionClear || depth->clearDepth()!=1 ||
                (planes[0] && (color->loadAction()!=MTL::LoadActionClear ||
                    zero.red!=0 || zero.green!=0 || zero.blue!=0 || zero.alpha!=0))))) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Temporal native attachments");
        }
    }
    if ((quad->Composition || quad->Player || quad->Temporal || quad->Editor) &&
        (!storedAttachments(bool(quad->Temporal)) || (quad->Composition &&
         pass->depthAttachment()->loadAction()!=(quad->Composition->Warp ? MTL::LoadActionClear : MTL::LoadActionLoad)))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Composition attachment store");
    }
    if (quad->Scaling && !storedAttachments(false)) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Spatial attachment store");
    }
    const auto* batches=quad->AdmittedRaster;
    if (batches!=quad->Raster.get() || (batches && (batches->Recording!=m_Recording ||
        !batches->Target.Matches(quad.get()) || batches->Batches.size()*2!=quad->Arguments.size()))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Unadmitted raster program");
    }
    if (ambient || quad->ShadowAtlas) {
        const auto stored=[](auto* a,MTL::Texture* target) {
            return target && a->texture()==target && !a->level() && !a->slice() && !a->resolveTexture() &&
                   a->loadAction()==MTL::LoadActionClear && a->storeAction()==MTL::StoreActionStore;
        };
        if ((ambient && !stored(pass->colorAttachments()->object(0),colorTarget.get())) ||
            !stored(pass->depthAttachment(),depthTarget.get()) ||
            (quad->ShadowAtlas && pass->depthAttachment()->clearDepth() != 1)) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument(quad->ShadowAtlas ? "Shadow depth store" : "AO attachment store");
        }
    }
    auto* render = m_Commands->renderCommandEncoder(pass.get());
    if (!render) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot create quad encoder"); }
    if (quad->Skin.Reads) {
        render->barrierAfterQueueStages(MTL::StageDispatch,MTL::StageVertex,MTL4::VisibilityOptionDevice);
        if (C1::active) C1::active->vertexBarrier=true;
        ++m_GraphStats.Barriers;
    }
    if (quad->WaitForDispatch) {
        render->barrierAfterQueueStages(MTL::StageDispatch, MTL::StageFragment, MTL4::VisibilityOptionDevice);
        ++m_GraphStats.Barriers;
    }
    if (quad->WaitForMips) {
        render->barrierAfterQueueStages(MTL::StageBlit, MTL::StageFragment, MTL4::VisibilityOptionDevice);
        if (C1::active) C1::active->mipBarrier=true;
        ++m_GraphStats.Barriers;
    }
    if(quad->QueueOrderedProducer)render->barrierAfterQueueStages(MTL::StageAll,MTL::StageAll,MTL4::VisibilityOptionDevice);
    if (quad->WaitForSurfaceInputs || !quad->LocalLights.empty() || quad->ShadowSource || quad->SpotShadowSource || quad->PointShadowSource || quad->AO || quad->World || quad->Temporal || quad->OpaqueBeforeTransmission || !mipmaps.empty()) {
        render->barrierAfterQueueStages(MTL::StageAll, MTL::StageFragment, MTL4::VisibilityOptionDevice);
        if (C1::active && C1::active->root==quad.get()) C1::active->fragmentBarrier=true;
    }
    auto& timingSlot=m_Frames[m_Next];
    const size_t timingIndex=2+2*timingSlot.TimedRasterPasses.size();
    auto* timingHeap=timingIndex<128 ? timingSlot.PresentationCounters.get() : nullptr;
    if (timingHeap) {
        timingSlot.TimedRasterPasses.push_back(quad->SpatialSource ? "output_composition" : quad->Attachments->Role);
        timingHeap->invalidateCounterRange(NS::Range{timingIndex,2});
        render->writeTimestamp(MTL4::TimestampGranularityPrecise,MTL::RenderStageFragment,timingHeap,timingIndex);
    }
    auto* boundPipeline = quad->World && !tiled ? quad->PresentationShader->Pipeline() : nullptr;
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
    if (quad->World && !tiled) {
        if (lensWarp) {
            RasterState raster;
            raster.Compare = DepthCompare::Always;
            render->setDepthStencilState(GetDepthState(raster).get());
            boundDepthWrite = true;
        }
        render->setArgumentTable(quad->PresentationArguments.get(), MTL::RenderStageFragment);
        auto* counters = quad->BloomCounters.get();
        const auto timestamp = 2 * quad->BloomPasses().size();
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp);
        if (quad->ReflectionTimestamps)
            render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, quad->ReflectionTimestamps.get(), 0);
        render->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        if (reflection) ++reflectionSteps;
        if (counters) render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, counters, timestamp + 1);
        if (quad->ReflectionTimestamps)
            render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, quad->ReflectionTimestamps.get(), 1);
    }
    if (reflection && reflectionSteps!=(tiled ? 3u : 2u)) {
        render->endEncoding();
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Incomplete reflection resolve");
    }
    size_t encodedDraws=0, replayedDraws=0;
    using Phase=MetalRenderer2DFrame::OpaqueProgram::Phase;
    unsigned encodedSegments=0;
    const auto rejectSegment=[&] {
        render->endEncoding();
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Opaque raster execution");
    };
    auto drawRange = [&](size_t first, size_t end, bool multisample) {
        if (segments) {
            if (encodedSegments>=segments->Count) rejectSegment();
            const auto& expected=segments->Steps[encodedSegments];
            if (first!=expected.First || end!=expected.End ||
                multisample!=(expected.Operation==Phase::Resolve)) rejectSegment();
        }
        for (size_t i = first; i < end; ++i) {
            const auto& batch=batches->Batches[i];
            if (!batch.Visible) continue;
            auto* pipeline=multisample ? batch.Replay : batch.Pipeline;
            if (pipeline != boundPipeline) {
                boundPipeline = pipeline;
                render->setRenderPipelineState(boundPipeline);
            }
            const auto depth=batch.Compare;
            const bool depthWrite=batch.WriteDepth;
            if (depth != boundDepth || depthWrite != boundDepthWrite) {
                render->setDepthStencilState(batch.Depth);
                boundDepth = depth;
                boundDepthWrite = depthWrite;
            }
            const auto& viewport=batch.Viewport;
            if (viewport != boundViewport) {
                render->setViewport(
                    {double(viewport.x), double(viewport.y), double(viewport.z), double(viewport.w), 0, 1});
                boundViewport = viewport;
            }
            const auto cull=batch.Cull;
            if (cull != boundCull) {
                render->setCullMode(cull);
                boundCull = cull;
            }
            const auto winding=batch.Winding;
            if (winding != boundWinding) {
                render->setFrontFacingWinding(winding);
                boundWinding = winding;
            }
            const auto& clip=batch.Clip;
            if (clip!=boundClip) {
                render->setScissorRect({size_t(clip.x),size_t(clip.y),size_t(clip.z),size_t(clip.w)});
                boundClip=clip;
            }
            render->setArgumentTable(batch.Vertex, MTL::RenderStageVertex);
            render->setArgumentTable(batch.Fragment, MTL::RenderStageFragment);
            if (quad->VisibilityCounts && !multisample)
                render->setVisibilityResultMode(batch.CountVisibility ? MTL::VisibilityResultModeCounting
                                                                      : MTL::VisibilityResultModeDisabled,
                                                i * sizeof(uint64_t));
            render->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle,batch.Count,MTL::IndexTypeUInt32,
                batch.Indices->gpuAddress()+batch.Offset,size_t(batch.Count)*sizeof(uint32_t));
            if (multisample) ++replayedDraws; else ++encodedDraws;
            if (C1::active) C1::active->Draw(*quad,i,boundViewport,boundClip,depthWrite);
        }
        ++encodedSegments;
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
    if (segments) {
        for (unsigned i=0; i<segments->Count; ++i) {
            const auto& step=segments->Steps[i];
            if (step.Operation==Phase::Resolve) {
                auto ms=NS::TransferPtr(MTL4::RenderPassDescriptor::alloc()->init());
                auto* color=ms->colorAttachments()->object(0);
                color->setTexture(segments->Tiles[0]);
                color->setLoadAction(MTL::LoadActionClear);
                color->setClearColor(pass->colorAttachments()->object(0)->clearColor());
                color->setStoreAction(MTL::StoreActionMultisampleResolve);
                color->setResolveTexture(segments->Target->Targets[0].get());
                auto* depth=ms->depthAttachment();
                depth->setTexture(segments->Tiles[1]);
                depth->setLoadAction(MTL::LoadActionClear);
                depth->setClearDepth(1);
                depth->setStoreAction(MTL::StoreActionDontCare);
                if (color->texture()!=segments->Tiles[0] || color->loadAction()!=MTL::LoadActionClear ||
                    color->level() || color->slice() || color->resolveLevel() || color->resolveSlice() ||
                    color->resolveTexture()!=segments->Target->Targets[0].get() ||
                    color->storeAction()!=MTL::StoreActionMultisampleResolve ||
                    depth->texture()!=segments->Tiles[1] || depth->loadAction()!=MTL::LoadActionClear ||
                    depth->level() || depth->slice() || depth->resolveTexture() ||
                    depth->storeAction()!=MTL::StoreActionDontCare) {
                    render->endEncoding();
                    m_Commands->endCommandBuffer();
                    throw std::invalid_argument("Opaque MSAA resolve");
                }
                restartEncoder(ms.get());
                render->setLabel(NS::String::string("Hazel opaque HDR MSAA", NS::UTF8StringEncoding));
            } else if (step.Operation==Phase::Resume) {
                for (unsigned slot=0; slot<5; ++slot)
                    if (pass->colorAttachments()->object(slot)->texture())
                        pass->colorAttachments()->object(slot)->setLoadAction(MTL::LoadActionLoad);
                pass->depthAttachment()->setLoadAction(MTL::LoadActionLoad);
                if (quad->VisibilityCounts)
                    pass->setVisibilityResultType(MTL::VisibilityResultTypeAccumulate);
                if (!storedAttachments(true)) {
                    render->endEncoding();
                    m_Commands->endCommandBuffer();
                    throw std::invalid_argument("Opaque raster continuation");
                }
                restartEncoder(pass.get());
            }
            drawRange(step.First,step.End,step.Operation==Phase::Resolve);
        }
        if (encodedSegments!=segments->Count) rejectSegment();
    } else if (batches) {
        drawRange(0,batches->OverlayFirst,false);
        if (batches->OverlayFirst<batches->Batches.size())
            drawRange(batches->OverlayFirst,batches->Batches.size(),false);
    }
    if (timingHeap)
        render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, timingHeap,
                               timingIndex + 1);
    if (quad->AO && quad->AO->Counters)
        render->writeTimestamp(MTL4::TimestampGranularityPrecise, MTL::RenderStageFragment, quad->AO->Counters.get(),
                               5);
    if (quad->SpatialScaler || quad->FXTemporal)
        render->barrierAfterStages(MTL::StageFragment, MTL::StageAll, MTL4::VisibilityOptionDevice);
    render->endEncoding();
    if (batches && (encodedDraws!=batches->DrawCount || replayedDraws!=batches->ReplayCount)) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Incomplete raster execution");
    }
    if (C1::active) C1::active->End(*quad);
    quad->StoredReceiver=m_Recording;
    if (quad->ShadowAtlas || ambient) {
        quad->Attachments->DepthWriter = quad;
        quad->Attachments->DepthRecording = m_Recording;
    }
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
        // Verify the concrete call arguments against the receiving packet.
        // A queued predecessor is valid even before CPU completion. A newer
        // submission to this scaler invalidates the old temporal dependency.
        const auto* scale=spatialConsumer ? spatialConsumer->Scaling.get() : nullptr;
        const auto& targets=quad->Attachments->Targets;
        auto* color=targets[0].get();
        auto* output=quad->FXTemporal ? quad->FXTemporal->Output() : quad->SpatialScaler->Output();
        const auto* display=quad->Editor ? &quad->Editor->Display : quad->Player.get();
        if (quad->StoredReceiver!=m_Recording ||
            (quad->SpatialScaler && (scale ? scale->Spatial!=quad->SpatialScaler.get() ||
                !scale->Spatial->Matches(*quad,spatialConsumer->Width,spatialConsumer->Height) :
                !display || display->Scaler!=quad->SpatialScaler.get() ||
                !display->Scaler->Matches(*quad,display->Fit.Extent.x,display->Fit.Extent.y))) ||
            (scale && (scale->Source!=quad.get() || color!=scale->Slots[3] || output!=scale->Slots[0])) ||
            (quad->Player && (output!=quad->Player->Color || color!=quad->Player->Source->Targets[0].get()))) {
            m_Commands->endCommandBuffer();
            throw std::invalid_argument("Scaler input or output");
        }
        if (quad->FXTemporal) {
            auto* depth=targets[2].get();
            auto* vectors=quad->MotionSource->Attachments->Targets[0].get();
            const auto jitter=quad->FXSampleOffset;
            if (!scale || scale->Temporal!=quad->FXTemporal.get() || scale->Depth!=depth ||
                scale->Motion!=vectors || scale->Jitter!=jitter || scale->Vectors->StoredReceiver!=m_Recording) {
                m_Commands->endCommandBuffer();
                throw std::invalid_argument("Temporal scaler binding");
            }
            const bool reset=scale->Reset || quad->FXTemporal->LastSubmitted.lock()!=scale->Prior;
            quad->FXTemporal->Encode(m_Commands.get(),color,depth,vectors,output,jitter.x,jitter.y,reset);
        } else quad->SpatialScaler->Encode(m_Commands.get(),color);
        quad->ScaledRecording=m_Recording;
        if (heap) m_Commands->writeTimestampIntoHeap(heap, index + 1);
    }
    auto& ticket=quad->EditorAdmission;
    if (quad->Editor && (ticket.Recording!=m_Recording || ticket.Program!=quad->Editor.get() ||
        quad->StoredReceiver!=m_Recording || bool(ticket.Program->Pick)!=quad->Readback ||
        quad->EditorPicking!=quad->Readback || (quad->Readback && ticket.Staging!=quad->Buffers[0].get()))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Unadmitted editor readback");
    }
    const auto* read=quad->Read.get();
    if (bool(read)!=quad->Readback || (read && (!quad->ReadStaging ||
        quad->ReadStaging!=quad->Buffers[0].get() || read->Recording!=m_Recording ||
        !read->Input.Matches(quad.get(),m_Recording)))) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Unadmitted framebuffer transfer");
    }
    if (!read) return;
    auto* copy=m_Commands->computeCommandEncoder();
    if (!copy) { m_Commands->endCommandBuffer(); throw std::runtime_error("Cannot create quad readback encoder"); }
    copy->barrierAfterQueueStages(MTL::StageAll,MTL::StageBlit,MTL4::VisibilityOptionDevice);
    if (C1::active) C1::active->blitBarrier=true;
    size_t copied=0;
    for (size_t i=0;i<read->Count;++i) {
        const auto& step=read->Steps[i];
        copy->copyFromTexture(step.Source,0,0,{0,0,0},{quad->Width,quad->Height,1},
            quad->ReadStaging,step.Offset,step.Pitch,0);
        if (C1::active) C1::active->Copy(*quad,step.Plane,step.Source,quad->ReadStaging,step.Offset,step.Pitch);
        ++copied;
    }
    if (ticket.Program) ticket.Copied=unsigned(copied);
    if (copied!=read->Count) {
        copy->endEncoding();
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("Incomplete framebuffer transfer");
    }
    copy->endEncoding();
}

}
