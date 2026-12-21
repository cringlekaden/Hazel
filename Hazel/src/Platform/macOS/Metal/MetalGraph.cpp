#include "MetalDevice.h"
#include "Hazel/Renderer/Drawing/Renderer2DQuad.h"
#include "MetalAcceleration.h"
#include "Hazel/Renderer/Scene/DirectionalShadows.h"
#include "Hazel/Renderer/Scene/PointShadows.h"
#include "Hazel/Renderer/Scene/SpotShadows.h"
#include "MetalFramebuffer.h"
#include "MetalTemporalAA.h"
#include "MetalFXTemporal.h"
#include "MetalSpatialScaler.h"
#include "MetalShader.h"
#include "MetalAmbientOcclusion.h"
#include <unordered_map>
#include "MetalRenderer2DFrame.h"
#include "MetalExposureMeter.h"
#include "MetalEdgeProbe.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <unordered_set>

namespace Hazel
{
uint64_t MetalDevice::AvailableMemory() const
{
    CheckMemoryGrowth("device registry");
    const auto used = m_Device->currentAllocatedSize();
    return used < m_NativeBudget ? m_NativeBudget - used : 0;
}

MTL::ResourceID MetalRenderer2DFrame::DirectionalBinding(MTL::Texture* actual) const
{
    const auto& input = ShadowInputs[0];
    if (!actual || !input.Generation || actual != input.Generation->Targets[2].get())
        throw std::invalid_argument("Directional atlas binding");
    return actual->gpuResourceID();
}

MTL::ResourceID MetalRenderer2DFrame::LocalBinding(size_t index, MTL::Texture* actual) const
{
    const auto& input = ShadowInputs.at(index);
    if (!actual || !input.Generation || !input.Writer || input.Writer->Attachments != input.Generation ||
        actual != input.Generation->Targets[2].get())
        throw std::invalid_argument("Local atlas binding");
    return actual->gpuResourceID();
}

bool MetalRenderer2DFrame::ShadowsReady(uint64_t recording) const
{
    const MetalRenderer2DFrame* children[]{ShadowSource.get(),SpotShadowSource.get(),PointShadowSource.get()};
    for (size_t i=0; i<ShadowInputs.size(); ++i) {
        const auto& input = ShadowInputs[i];
        const auto& writer = input.Writer;
        if (children[i] != (input.Borrowed ? nullptr : writer.get())) return false;
        if (!writer) {
            if (input.Generation || input.Borrowed) return false;
            continue;
        }
        if (!input.Borrowed && writer->ShadowView.lock().get() != this) return false;
        const auto& layout = writer->LocalShadow;
        if (i ? (!layout || size_t(layout->Kind) != i) : bool(layout)) return false;
        const auto& generation = input.Generation;
        if (!generation || writer->Attachments != generation || !writer->ShadowAtlas ||
            writer->Draws.size() != input.DrawCount || writer->Width != generation->Width ||
            writer->Height != generation->Height) return false;
        if (recording && (generation->DepthRecording != recording || generation->DepthWriter.lock() != writer))
            return false;
    }
    return true;
}

bool MetalRenderer2DFrame::Transmission::Matches(const MetalRenderer2DFrame& resolve) const
{
    const auto& world = resolve.OpaqueBeforeTransmission;
    const auto& surface = resolve.TransmissionLighting;
    if (!world || !surface || Opaque.lock()!=world || Surface.lock()!=surface ||
        !world->TransmissionProducer || !surface->TransmissionProducer ||
        Target!=world->Attachments || Target!=resolve.Attachments || Lighting!=surface->Attachments ||
        Snapshot!=resolve.TransmissionSnapshot || Target==Lighting || Target==Snapshot || Snapshot==Lighting)
        return false;
    for (const auto* generation : {Target.get(),Lighting.get(),Snapshot.get()})
        if (!generation || generation->Width!=resolve.Width || generation->Height!=resolve.Height) return false;
    for (size_t i=0; i<Borrowed.size(); ++i) {
        const auto& input = surface->ShadowInputs[i];
        if (input.Writer!=Borrowed[i].Writer || input.Generation!=Borrowed[i].Generation ||
            bool(input.Writer)!=input.Borrowed) return false;
    }
    return true;
}

MTL::ResourceID MetalRenderer2DFrame::Transmission::Binding(unsigned slot, MTL::Texture* actual) const
{
    for (const auto& [unit,texture] : Inputs)
        if (unit==slot && actual && actual==texture) return actual->gpuResourceID();
    throw std::invalid_argument("Transmission plane binding");
}

MetalRenderer2DFrame::SurfaceInputs MetalRenderer2DFrame::InputsFor(const MetalRenderer2DDraw& draw) const
{
    using namespace Renderer3DUniforms::ForwardMetalBindings;
    SurfaceInputs inputs{};
    if (draw.LocalLights) {
        const auto& lighting = draw.Scene.Lighting;
        auto block = [&](unsigned slot, auto& value) {
            const auto& slice = lighting[slot];
            if (!slice || slice->Bytes != sizeof(value)) throw std::invalid_argument("Missing shadow parameters");
            std::memcpy(&value,slice->Data(),sizeof(value));
        };
        DirectionalShadowData sun;
        SpotShadowData spot;
        PointShadowData point;
        block(5,sun);
        block(1,spot);
        block(0,point);
        glm::vec2 extent[3]{};
        if (sun.Range.z >= .5f) extent[0] = glm::vec2(2 * sun.Parameters.x);
        for (unsigned i=0; i<MaxSpotShadows; ++i) if (spot.LightIndices[i]) {
            const auto tile = spot.Tiles[i];
            extent[1] = glm::max(extent[1],glm::vec2(tile.x + tile.y,tile.y));
        }
        if (point.Parameters.x > 0) extent[2] = glm::vec2(3,2) * point.Parameters.y;
        // Match the sealed slot and region to the actual forward uniform slices.
        if (const auto& writer = ShadowInputs[1].Writer) {
            const auto* layout = writer->LocalShadow.get();
            if (!layout || layout->Count > MaxSpotShadows) throw std::invalid_argument("Spot layout");
            for (unsigned i=0; i<MaxSpotShadows; ++i) {
                const auto& region = layout->Regions[i];
                const auto& tile = spot.Tiles[i];
                if ((i < layout->Count) != bool(spot.LightIndices[i]) ||
                    (i < layout->Count && (region.Light != spot.LightIndices[i] ||
                     glm::vec4(region.Tile) != glm::vec4(tile.x,0,tile.y,tile.y))))
                    throw std::invalid_argument("Spot or rectangle shadow region");
            }
        }
        if (const auto& writer = ShadowInputs[2].Writer) {
            const auto* layout = writer->LocalShadow.get();
            if (!layout || layout->Count != PointShadowFaces) throw std::invalid_argument("Point layout");
            for (unsigned i=0; i<PointShadowFaces; ++i) {
                const auto& region = layout->Regions[i];
                if (float(region.Light) != point.Parameters.x ||
                    glm::vec4(region.Tile) != point.Parameters.y * glm::vec4(i%3,i/3,1,1))
                    throw std::invalid_argument("Point shadow face");
            }
        }
        const unsigned bindings[]{DirectionalShadow,SpotShadow,PointShadow};
        for (unsigned i=0; i<3; ++i) {
            const auto& owner = ShadowInputs[i].Generation;
            if (extent[i].x && (!owner || extent[i] != glm::vec2(owner->Width,owner->Height)))
                throw std::invalid_argument("Missing or mismatched shadow atlas");
            inputs[i] = {bindings[i],owner ? owner->Targets[2].get() : draw.Textures[0]->Texture.get()};
        }
        auto* visibility = draw.Textures[0]->Texture.get();
        // A missing packet cannot be hidden by the neutral binding when
        // the forward shader will actually load screen visibility.
        const auto& environment=lighting[6];
        if (!environment || environment->Bytes!=sizeof(Renderer3DUniforms::EnvironmentData))
            throw std::invalid_argument("Missing forward environment");
        glm::vec4 options;
        std::memcpy(&options,reinterpret_cast<const unsigned char*>(environment->Data())+
                    offsetof(Renderer3DUniforms::EnvironmentData,Options),sizeof(options));
        if ((options.y>0 || options.z>0) && (!AO || options.z!=float(AO->DebugView)))
            throw std::invalid_argument("Missing AO producer");
        if (AO) visibility=AO->Output;
        inputs[3] = {ScreenAO,visibility};
    } else {
        if (!Optical) throw std::invalid_argument("Missing optical producer");
        inputs = Optical->Inputs;
    }
    return inputs;
}

bool MetalTextureVersion::DeclareImage(GPU::Graph& graph, GPU::Pass& generate, GPU::Pass& consumer,
                                       GPU::Stage stage) const
{
    using namespace GPU;
    const auto& image = Image;
    if (!image || !Texture || Texture.get()!=image->Backing || Texture.get()!=image->Native.Texture.get())
        throw std::invalid_argument("Image lease and native binding differ");
    const auto id = Index(graph.Resources.size());
    const auto format = Index(Texture->pixelFormat());
    const auto levels = Texture->mipmapLevelCount();
    const auto& producer = image->LastWriter;
    if (Texture->textureType()==MTL::TextureTypeCube) {
        if (!CubeGeneration || CubeGeneration!=image->Native.HostGeneration || producer ||
            !levels || levels>10 || image->Native.HostRanges!=(uint64_t(1)<<(6*levels))-1)
            throw std::invalid_argument("Missing or stale lighting face/mip receipt");
        graph.Resources.push_back({image,Origin::Host,levels,format,1,6,Aspect::Color});
        consumer.Uses.push_back({id,{0,levels,0,6,Aspect::Color},Access::Read,stage,Usage::Sample,format});
        return false;
    }
    if (!producer && (image->Native.DispatchProduced || image->Native.ExternalProduced))
        throw std::invalid_argument("Missing path image producer");
    const bool needsMips = !image->Native.Complete && !producer;
    graph.Resources.push_back({image,producer ? Origin::Queue : Origin::Host,levels,format,1,1,
                               Aspect::Color,producer,needsMips ? 1u : 0u,{}});
    if (needsMips) {
        generate.Uses.push_back({id,{0,1,0,1,Aspect::Color},Access::Read,Stage::Transfer,Usage::Copy,format});
        generate.Uses.push_back({id,{1,levels-1,0,1,Aspect::Color},Access::Write,Stage::Transfer,Usage::Copy,format});
    }
    consumer.Uses.push_back({id,{0,levels,0,1,Aspect::Color},Access::Read,stage,Usage::Sample,format});
    return needsMips;
}

void MetalTextureVersion::DeclareSampler(GPU::Graph& graph, GPU::Pass& consumer, GPU::Stage stage,
                                         MTL::SamplerState* state, MetalDevice& owner)
{
    using namespace GPU;
    if (!state || state->device()!=owner.NativeDevice()) throw std::invalid_argument("Invalid sampler");
    auto lease = std::make_shared<Allocation>();
    lease->Device = owner.Registry().Device();
    lease->Backing = state;
    lease->ID = {Kind::Sampler,0,0,0,0,0};
    lease->Physical = state->gpuResourceID()._impl;
    const auto id = Index(graph.Resources.size());
    graph.Resources.push_back({lease,Origin::Host,1,0,1,1,Aspect::Sampler});
    consumer.Uses.push_back({id,{0,1,0,1,Aspect::Sampler},Access::Read,stage,Usage::Sample});
}

MetalRenderer2DFrame::Scale::Scale(const MetalRenderer2DFrame& frame)
    : Source(frame.SpatialSource.get()), Center(frame.MotionSource.get()),
      Vectors(Source->MotionSource.get()), Input(Source->Attachments.get()), Target(frame.Attachments.get()),
      Temporal(Source->FXTemporal.get()), Spatial(Source->SpatialScaler.get()),
      Depth(Input->Targets[2].get()), Motion(Temporal ? Vectors->Attachments->Targets[0].get() : nullptr),
      Jitter(Source->FXSampleOffset), Submitted(Source->FXSubmitted), Prior(Source->FXPredecessor), Reset(Source->FXReset)
{
    const auto& pick = Temporal ? *Center->Attachments : *Input;
    auto* color=Input->Targets[0].get();
    Slots={Temporal ? Temporal->Output() : Spatial ? Spatial->Output() : color,
           pick.Targets[1].get(),pick.Targets[2].get(),color};
}

bool MetalSpatialScaler::Matches(const MetalRenderer2DFrame& frame, unsigned width, unsigned height) const
{
    return Producer.lock().get()==&frame && Source && Source==frame.Attachments.get() &&
        Source->Width==frame.Width && Source->Height==frame.Height &&
        Color && Color==Source->Targets[0].get() && Color->width()==frame.Width && Color->height()==frame.Height &&
        width>=frame.Width && height>=frame.Height && Attachment && Attachment->Targets[0].get()==Output() &&
        Attachment->Width==width && Attachment->Height==height && Output()->width()==width && Output()->height()==height &&
        Compatible(Color);
}

bool MetalRenderer2DFrame::Scale::Matches(const MetalRenderer2DFrame& frame) const
{
    if (frame.SpatialSource.get()!=Source || frame.MotionSource.get()!=Center ||
        frame.Attachments.get()!=Target || !frame.SpatialShader || Source->Attachments.get()!=Input ||
        Source->MotionSource.get()!=Vectors || Source->FXTemporal.get()!=Temporal ||
        Source->SpatialScaler.get()!=Spatial || (Spatial && Temporal) ||
        !Slots[0] || !Slots[1] || !Slots[2] || !Slots[3] ||
        Input->Width!=Source->Width || Input->Height!=Source->Height ||
        Target->Width!=frame.Width || Target->Height!=frame.Height ||
        Slots[3]!=Input->Targets[0].get() || Slots[1]->pixelFormat()!=MTL::PixelFormatR32Sint ||
        Slots[2]->pixelFormat()!=MTL::PixelFormatDepth32Float) return false;
    const auto& pick=Temporal ? *Center->Attachments : *Input;
    if (Slots[1]!=pick.Targets[1].get() || Slots[2]!=pick.Targets[2].get() ||
        pick.Width!=Input->Width || pick.Height!=Input->Height) return false;
    if (!Spatial && !Temporal) return Slots[0]==Slots[3];
    if (Slots[0]!=(Temporal ? Temporal->Output() : Spatial->Output()) ||
        Slots[0]->pixelFormat()!=MTL::PixelFormatRGBA16Float ||
        Slots[0]->width()!=frame.Width || Slots[0]->height()!=frame.Height) return false;
    if (Spatial) return Spatial->Matches(*Source,frame.Width,frame.Height);
    return !Temporal || (Temporal->InputWidth==Input->Width && Temporal->InputHeight==Input->Height &&
        Source->TemporalInput(MetalTemporalRole::Radiance,Submitted) &&
        Center->TemporalInput(MetalTemporalRole::Center,Submitted) &&
        Vectors->TemporalInput(MetalTemporalRole::Jittered,Submitted) &&
        Motion && Motion==Vectors->Attachments->Targets[0].get() &&
        Motion->pixelFormat()==MTL::PixelFormatRGBA32Float &&
        Motion->width()==Input->Width && Motion->height()==Input->Height &&
        Depth==Input->Targets[2].get() && Depth && Depth->pixelFormat()==MTL::PixelFormatDepth32Float &&
        Depth->width()==Input->Width && Depth->height()==Input->Height &&
        Slots[3]->pixelFormat()==MTL::PixelFormatRGBA32Float &&
        Slots[3]->width()==Input->Width && Slots[3]->height()==Input->Height &&
        Source->FXSubmitted==Submitted && Source->FXPredecessor==Prior &&
        Source->FXSampleOffset==Jitter && Source->FXReset==Reset &&
        (Reset || (Prior && Prior->load())));
}

MTL::ResourceID MetalRenderer2DFrame::Scale::Binding(unsigned slot, MTL::Texture* actual) const
{
    if (!actual || actual!=Slots.at(slot)) throw std::invalid_argument("Spatial binding");
    return actual->gpuResourceID();
}

MetalCameraProgram::Planes MetalCameraProgram::Capture(const Frame& frame)
{
    const auto& e = frame.ExposureMeter;
    const auto& s = frame.Shutter;
    const auto& d = frame.Defocus;
    return {frame.World->Attachments, (frame.OpticalGuide ? frame.OpticalGuide : frame.World)->Attachments,
            s ? frame.World->MotionSource->Attachments : nullptr,
            e ? e->Histogram : nullptr, e ? e->Previous : nullptr, e ? e->Current : nullptr,
            s ? s->TileMax : nullptr, s ? s->NeighborMax : nullptr, s ? s->Filtered : nullptr,
            d ? d->Tiles : nullptr, d ? d->DilatedTiles : nullptr,
            d ? d->Prefiltered : nullptr, d ? d->Layers : nullptr};
}

MetalCameraProgram::MetalCameraProgram(const Frame& frame)
    : Target(&frame), World(frame.World.get()), Guide(frame.OpticalGuide.get()),
      Vectors(frame.Shutter ? World->MotionSource.get() : nullptr), Owners(Capture(frame))
{
    const auto& source = frame.OpticalInputs();
    auto* color = source.Targets[0].get();
    auto* depth = source.Targets[2].get();
    auto* hdr = World->Attachments->Targets[0].get();
    auto* filtered = frame.Shutter ? frame.Shutter->Filtered->Targets[0].get() : color;
    auto scratch = [&](const Generation& g, unsigned divisor, bool layers=false) {
        const unsigned width = divisor ? (source.Width+divisor-1)/divisor : 128;
        const unsigned height = divisor ? (source.Height+divisor-1)/divisor : 72;
        if (g.Width!=width || g.Height!=height || bool(g.Targets[1])!=layers)
            throw std::invalid_argument("Camera scratch extent");
    };
    Steps.reserve((frame.ExposureMeter ? 2 : 0) + (frame.Shutter ? 3 : 0) + (frame.Defocus ? 4 : 0));
    if (const auto& meter = frame.ExposureMeter) {
        scratch(*meter->Histogram,0);
        for (const auto& gain : {meter->Current,meter->Previous})
            if (gain->Width!=1 || gain->Height!=1 || gain==meter->Histogram || gain->Targets[1])
                throw std::invalid_argument("Camera gain extent");
        if (meter->Current==meter->Previous) throw std::invalid_argument("Camera gain alias");
        Prior = meter->Predecessor;
        Next = meter->Submitted;
        Steps.push_back({"meter histogram",Effect::Meter,0,72,meter->Histogram.get(),nullptr,
                         {hdr,World->Attachments->Targets[2].get()},3});
        Steps.push_back({"adapt exposure",Effect::Meter,1,1,meter->Current.get(),nullptr,
                         {meter->Histogram->Targets[0].get(),meter->Previous->Targets[0].get()},Prior ? 3u : 1u});
        Exports[3] = meter->Current->Targets[0].get();
    }
    ShutterStart = Steps.size();
    if (const auto& s = frame.Shutter) {
        scratch(*s->TileMax,16);
        scratch(*s->NeighborMax,16);
        scratch(*s->Filtered,2);
        const auto& motion = Vectors->Attachments->Targets;
        auto shutter = [&](const char* name, unsigned stage, const Generation* output,
                           MTL::Texture* tiles, unsigned reads) {
            Steps.push_back({name,Effect::Shutter,stage,0,output,s->Shader,
                             {color,depth,source.Targets[1].get(),motion[0].get(),motion[1].get(),tiles},reads});
        };
        shutter("motion tiles",0,s->TileMax.get(),color,0b011011);
        shutter("motion neighbors",1,s->NeighborMax.get(),s->TileMax->Targets[0].get(),0b100001);
        shutter("shutter filter",2,s->Filtered.get(),s->NeighborMax->Targets[0].get(),0b111111);
        Exports[8] = filtered;
    }
    FocusStart = Steps.size();
    if (const auto& d = frame.Defocus) {
        scratch(*d->Tiles,16);
        scratch(*d->DilatedTiles,16);
        scratch(*d->Prefiltered,2);
        scratch(*d->Layers,2,true);
        auto* bounds = d->DilatedTiles->Targets[0].get();
        Steps.push_back({"focus tiles",Effect::Focus,0,0,d->Tiles.get(),d->TileShader,{depth},1});
        Steps.push_back({"focus dilation",Effect::Focus,1,0,d->DilatedTiles.get(),d->TileShader,
                         {d->Tiles->Targets[0].get()},1});
        Steps.push_back({"focus prefilter",Effect::Focus,2,0,d->Prefiltered.get(),d->PrefilterShader,
                         {color,depth,bounds,nullptr,nullptr,nullptr,nullptr,nullptr,filtered},frame.Shutter ? 263u : 7u});
        Steps.push_back({"focus gather",Effect::Focus,3,0,d->Layers.get(),d->GatherShader,
                         {d->Prefiltered->Targets[0].get(),nullptr,bounds},5});
        Exports[5] = d->Layers->Targets[0].get();
        Exports[6] = d->Layers->Targets[1].get();
        Exports[7] = bounds;
    }
}

bool MetalCameraProgram::Matches(const Frame& frame) const
{
    if (&frame!=Target || !World || frame.World.get()!=World || frame.OpticalGuide.get()!=Guide ||
        (frame.Shutter && (!Vectors || World->MotionSource.get()!=Vectors)) ||
        Capture(frame)!=Owners) return false;
    const auto& meter = frame.ExposureMeter;
    if (!meter) return true;
    return Next && meter->Submitted==Next && !Next->load() && Prior==meter->Predecessor &&
           bool(Prior)==(meter->Parameters.Step.z>.5f) &&
           (!Prior || (Prior->load() && meter->Previous->GainWriter.lock()==Prior &&
                       Prior->Writer() && Prior->Writer()==meter->Previous->GainReceipt));
}

MTL::ResourceID MetalCameraProgram::Step::Binding(unsigned slot, MTL::Texture* actual) const
{
    const auto* expected = Groups && slot==2 ? Output->Targets[0].get() : Inputs.at(slot);
    if (!actual || expected!=actual) throw std::invalid_argument("Camera texture binding");
    return actual->gpuResourceID();
}

MTL::ResourceID MetalCameraProgram::Export(unsigned slot, MTL::Texture* actual, bool layers) const
{
    auto* expected = slot==4 ? Owners[1]->Targets[2].get() : Exports.at(slot);
    if (!expected || (!layers && slot>=5 && slot<=7)) expected = Owners[slot==3 ? 0 : 1]->Targets[0].get();
    if (!actual || actual!=expected) throw std::invalid_argument("Camera export binding");
    return actual->gpuResourceID();
}

MTL::ResourceID MetalBloomProgram::Binding(MTL::Texture* actual, MTL::Texture* expected)
{
    if (!actual || actual!=expected) throw std::invalid_argument("Glare texture binding");
    return actual->gpuResourceID();
}

bool MetalRenderer2DFrame::WorldInputs::Matches(const MetalRenderer2DFrame& frame) const
{
    return !frame.Reflections && frame.World.get()==Sharp && Sharp->Attachments.get()==Source &&
        frame.OpticalGuide.get()==Guide && (!Guide || Guide->SpatialSource.get()==Sharp) &&
        frame.Attachments.get()==Target && Source->Width==frame.Width && Source->Height==frame.Height &&
        Target->Width==frame.Width && Target->Height==frame.Height && Source!=Target &&
        Source->Targets[0] && Source->Targets[1] && Source->Targets[2] &&
        Source->Targets[1]->pixelFormat()==MTL::PixelFormatR32Sint &&
        Source->Targets[2]->pixelFormat()==MTL::PixelFormatDepth32Float &&
        Warp==bool(frame.Lens && frame.Lens->Presentation.Sensor.z!=0.f) &&
        Dirt==(frame.Lens ? frame.Lens->Dirt.get() : nullptr) && Grade==frame.ColorLUT.get();
}

MTL::ResourceID MetalRenderer2DFrame::WorldInputs::Binding(unsigned slot, MTL::Texture* actual) const
{
    auto* expected=Source->Targets[0].get();
    if (slot==1 || slot==4) expected=Source->Targets[slot==1 ? 1 : 2].get();
    else if (slot==10 && Dirt) expected=Dirt->Texture.get();
    else if (slot==11 && Grade) expected=Grade->Texture.get();
    if (!actual || actual!=expected) throw std::invalid_argument("World composition binding");
    return actual->gpuResourceID();
}

bool MetalRenderer2DFrame::PlayerInputs::Matches(const MetalRenderer2DFrame& frame) const
{
    return frame.OutputShader && !frame.DisplaySource && Source==frame.Attachments.get() &&
        Source->Width==frame.Width && Source->Height==frame.Height && Source->Targets[0] &&
        Fit.Fits() && Fit==frame.Presentation &&
        Fit==ViewResolution::Fit({frame.Width,frame.Height},Fit.Allocation).Output &&
        Scaler==frame.SpatialScaler.get() && Color &&
        (Scaler ? Color==Scaler->Output() && Scaler->Matches(frame,Fit.Extent.x,Fit.Extent.y) : Color==Source->Targets[0].get());
}

MTL::ResourceID MetalRenderer2DFrame::PlayerInputs::Binding(unsigned slot, MTL::Texture* actual) const
{
    if (!actual || actual!=(slot ? Source->Targets[0].get() : Color))
        throw std::invalid_argument("Player output binding");
    return actual->gpuResourceID();
}

bool MetalRenderer2DFrame::EditorProgram::Matches(const MetalRenderer2DFrame& output) const
{
    if (Output!=&output || !Source || Source!=output.DisplaySource.get() || Source->Editor.get()!=this ||
        !Target || Target!=output.Attachments.get() || !output.Export || output.Export->Target.get()!=Target ||
        output.Export->Abandoned || output.Export->Submission || !Shader || Shader!=output.OutputShader.get() ||
        !Display.Source || Display.Source!=Source->Attachments.get() || Display.Scaler!=Source->SpatialScaler.get() ||
        (Display.Scaler && !Display.Scaler->Matches(*Source,Display.Fit.Extent.x,Display.Fit.Extent.y)) ||
        Display.Color!=(Display.Scaler ? Display.Scaler->Output() : Display.Source->Targets[0].get()) ||
        !(Display.Fit==output.Presentation) || !Display.Fit.Fits() ||
        Display.Fit.Allocation!=glm::uvec2(Target->Width,Target->Height) ||
        !(Display.Fit==ViewResolution::Fit({Source->Width,Source->Height},Display.Fit.Allocation).Output) ||
        Pick!=Source->Result.get() || bool(Pick)!=Source->EditorPicking || bool(Pick)!=Source->Readback ||
        output.Readback || (Outline && (!Outline->Shader || Outline->Entity==-1 ||
            Outline->Radius<1 || Outline->Radius>8))) return false;
    const size_t pixels = size_t(Source->Width)*Source->Height;
    if (Source->CompletedDepth.size()!=(Focus ? pixels : 0) || (Focus && !Pick) ||
        Source->CompletedEntity.size()!=(Pick ? pixels : 0) ||
        (Pick && (Pick->Width!=Source->Width || Pick->Height!=Source->Height || Pick->Completed))) return false;
    const auto plane = [](const auto& a, unsigned i, MTL::PixelFormat format) {
        auto* t=a.Targets[i].get();
        return t && t->textureType()==MTL::TextureType2D && t->mipmapLevelCount()==1 && t->sampleCount()==1 &&
            t->width()==a.Width && t->height()==a.Height && t->pixelFormat()==format;
    };
    return plane(*Target,0,MTL::PixelFormatBGRA8Unorm) && Display.Color &&
        plane(*Display.Source,1,MTL::PixelFormatR32Sint) && plane(*Display.Source,2,MTL::PixelFormatDepth32Float);
}

void MetalRenderer2DFrame::OpaqueProgram::Validate(const GPU::Plan& plan, GPU::Index first,
                                                    GPU::Index limit) const
{
    using namespace GPU;
    if (first>=limit || limit>plan.Passes.size() || limit-first!=Count ||
        Steps[0].First || Steps[0].End!=View->OpaqueDrawCount ||
        Steps[1].First || Steps[1].End!=Steps[0].End ||
        (Count==3 && Steps[2].First!=Steps[1].End) ||
        Steps[Count-1].End!=View->Draws.size())
        throw std::invalid_argument("Opaque raster pass span");
    for (unsigned i=0; i<Count; ++i) {
        const auto phase=Steps[i].Operation;
        const bool resolve=phase==Phase::Resolve;
        const bool resume=phase==Phase::Resume;
        const auto& pass=plan.Passes[first+i];
        if (pass.Op!=Operation::Graphics ||
            pass.Name!=(resolve ? "opaque MSAA" : resume ? "ordered transparency" : "scene raster"))
            throw std::invalid_argument("Opaque raster pass order");

        // The 1x passes store all planes. Only the memoryless HDR attachment
        // resolves. The signed ID, D32 and any surface guides stay at 1x.
        auto next=std::find_if(pass.Uses.begin(),pass.Uses.end(),[](const Use& u) {
            return u.Intent==Usage::Attachment;
        });
        const auto check=[&](MTL::Texture* texture, Store store, MTL::Texture* destination=nullptr) {
            if (next==pass.Uses.end() || next->Intent!=Usage::Attachment ||
                plan.Resources[next->ResourceIndex].Storage->Backing!=texture ||
                next->Samples!=(resolve ? Samples : 1u) || next->Begin!=(resume ? Load::Load : Load::Clear) ||
                next->End!=store || (destination && plan.Resources.at(next->Resolve).Storage->Backing!=destination))
                throw std::invalid_argument("Opaque raster attachment");
            ++next;
        };
        if (resolve) {
            check(Tiles[0],Store::Resolve,Target->Targets[0].get());
            check(Tiles[1],Store::Discard);
        } else {
            for (const auto& texture : Target->Targets)
                if (texture) check(texture.get(),Store::Store);
        }
        if (next!=pass.Uses.end()) throw std::invalid_argument("Unexpected opaque raster use");
    }
}

MetalRenderer2DFrame::Packet::Packet(const MetalRenderer2DFrame* writer) : Writer(writer)
{
    if (!writer) return;
    Generation=writer->Attachments.get();
    Count=writer->Draws.size();
    for (size_t i=0;i<Planes.size();++i) Planes[i]=Generation->Targets[i].get();
}

bool MetalRenderer2DFrame::Packet::Matches(const MetalRenderer2DFrame* frame, uint64_t stored) const
{
    if (frame!=Writer) return false;
    if (!frame) return true;
    if (frame->Attachments.get()!=Generation || (stored && frame->StoredReceiver!=stored) ||
        frame->Width!=Generation->Width || frame->Height!=Generation->Height) return false;
    for (size_t i=0;i<Planes.size();++i)
        if (Planes[i]!=Generation->Targets[i].get()) return false;
    return true;
}

MetalRenderer2DFrame::ReflectionProgram::ReflectionProgram(const MetalRenderer2DFrame& frame,
    const ScreenReflectionResolve& parameters)
    : Parameters(parameters), Surface(frame.World.get()), Planar(frame.PlanarSource.get()),
      Destination(&frame), Shader(frame.PresentationShader.get())
{
    if (Mirror() || bool(Planar.Writer)!=(parameters.Floor.y!=0))
        throw std::invalid_argument("Invalid reflection request");
}

bool MetalRenderer2DFrame::ReflectionProgram::Matches(const MetalRenderer2DFrame& frame, uint64_t stored) const
{
    const auto child=[&](const Packet& p,const MetalRenderer2DFrame* actual) {
        return p.Matches(actual,stored) && (!actual || (actual->Draws.size()==p.Count &&
            (!actual->Readback || !stored)));
    };
    if (!Destination.Matches(&frame) || frame.PresentationShader.get()!=Shader ||
        !child(Surface,frame.World.get()) || !child(Planar,frame.PlanarSource.get()) ||
        !child(Center,frame.SpatialReflectionSubmitted ? frame.MotionSource.get() : nullptr) ||
        bool(Center.Writer)!=bool(Parameters.Options.w) || !Surface.Writer->ReflectionInput ||
        (Planar.Writer && !Planar.Writer->ReflectionInput)) return false;
    if (!Recording) return true;
    const auto& trial=Surface.Writer->Trial;
    return (!stored || stored==Recording) && Mirror()==bool(trial && trial->Mirror) &&
        (!Mirror() || (trial->Output.get()==Inputs[6] && trial->Resolve.lock().get()==&frame)) &&
        Tiles[0]==frame.ReflectionSamples[0].get() && Tiles[1]==frame.ReflectionSamples[1].get();
}

namespace
{
void RequireCube(const std::shared_ptr<const MetalTextureVersion>& version, uint64_t generation,
                 LightingImageKind role, bool probe=false)
{
    if (!generation || !version || !version->Image || !version->LevelsReady ||
        (version->CubeSource==MetalCubeSource::Probe)!=probe || version->CubeKind!=role ||
        version->CubeGeneration!=generation || version->Image->Native.HostGeneration!=generation)
        throw std::invalid_argument(probe ? "Missing reflection probe generation" : "Mixed environment generation or role");
}

void CheckLighting(const MetalRenderer2DFrame& frame, const MetalRenderer2DDraw& draw)
{
    const auto& expected=frame.Lighting;
    if (!draw.LocalLights) {
        RequireCube(draw.Textures[MaterialTextureCount],expected.Transmission,LightingImageKind::Specular);
        return;
    }
    if (std::find(frame.LocalLights.begin(),frame.LocalLights.end(),draw.LocalLights)==frame.LocalLights.end())
        throw std::invalid_argument("Foreign local light block");
    const auto* env=draw.Textures.data()+MaterialTextureCount;
    RequireCube(env[0],expected.Environment,LightingImageKind::Irradiance);
    RequireCube(env[1],expected.Environment,LightingImageKind::Specular);
    for (unsigned i=0;i<MaxReflectionProbes;++i) {
        const auto probe=expected.Probes[i];
        const auto generation=probe ? probe : expected.Neutral;
        RequireCube(env[3+i],generation,LightingImageKind::Specular,bool(probe));
        RequireCube(env[5+i],generation,LightingImageKind::Irradiance,bool(probe));
    }
    using namespace Renderer3DUniforms;
    if (!draw.Scene.Material || draw.Scene.Material->Bytes!=sizeof(SceneMaterial))
        throw std::invalid_argument("Missing energy atlas selection");
    const auto& material=static_cast<const SceneMaterial*>(draw.Scene.Material->Data())->Forward;
    const unsigned atlas=unsigned(material.Anisotropy.x>0)+2*unsigned(glm::vec3(material.Sheen)!=glm::vec3(0));
    if (!env[2] || env[2]!=expected.Energy[atlas])
        throw std::invalid_argument("Wrong material energy atlas");
}
} // namespace

void MetalDevice::CompileImages(MetalRenderer2DFrame& frame)
{
    using namespace GPU;
    using Clock = std::chrono::steady_clock;
    const auto start = m_GraphTrace ? Clock::now() : Clock::time_point{};
    frame.Generate.clear();
    if (frame.PathMean || frame.PathWriter) {
        const auto& mean=frame.PathMean;
        if (!mean || !mean->Image || !frame.PathWriter || mean->Image->LastWriter!=frame.PathWriter ||
            frame.Draws.size()!=1)
            throw std::invalid_argument("Path display writer");
        // One textured quad. White occupies slot zero. Verify the actual
        // uploaded stream before publishing its read into the raster pass.
        const auto& draw=frame.Draws.front();
        if (draw.IndexedMesh || !draw.Shader || draw.Shader->Artifact().Name!="Renderer2D_Quad" ||
            draw.Count!=6 || draw.Vertices.size()!=4*sizeof(QuadVertex) || draw.Textures[1]!=mean ||
            !draw.Stream || draw.Stream->length()<draw.DescriptorOffset()+512)
            throw std::invalid_argument("Path display quad");
        const auto* stream=static_cast<const uint8_t*>(draw.Stream->contents());
        MTL::ResourceID texture;
        std::memcpy(&texture,stream+draw.DescriptorOffset()+sizeof(texture),sizeof(texture));
        if (texture._impl!=mean->Texture->gpuResourceID()._impl)
            throw std::invalid_argument("Path display descriptor");
        for (size_t i=0;i<4;++i) {
            float slot;
            std::memcpy(&slot,stream+256+i*sizeof(QuadVertex)+offsetof(QuadVertex,TexIndex),sizeof(slot));
            if (slot!=1) throw std::invalid_argument("Path display texture index");
        }
    }
    if (frame.OverlayFirst && (!frame.Editor || frame.Editor->Source!=&frame ||
        frame.Editor->Display.Source!=frame.Attachments.get() || *frame.OverlayFirst>frame.Draws.size()))
        throw std::invalid_argument("Editor overlay outside its viewport");
    if (auto sky=frame.Lighting.Sky; sky &&
        (*sky>=frame.Draws.size() || !frame.Draws[*sky].Shader ||
            frame.Draws[*sky].Shader->Artifact().Name!="EnvironmentSky"))
        throw std::invalid_argument("Missing environment sky");
    frame.AdmittedRaster=nullptr;
    frame.AdmittedRays=nullptr;
    if (!frame.ShadowsReady(0)) throw std::invalid_argument("Shadow packet changed after capture");
    if (!frame.Draws.empty() || frame.ShadowAtlas)
        frame.Raster=std::make_unique<const MetalRenderer2DFrame::RasterProgram>(frame,m_Recording+1);
    frame.OpaqueAdmitted=nullptr;
    const auto* raster=frame.Opaque.get();
    const auto* optical = frame.Optical.get();
    frame.WaitForDispatch = frame.WaitForMips = frame.WaitForSurfaceInputs = false;
    if (bool(frame.AO)!=bool(frame.AOSource)) throw std::invalid_argument("Incomplete AO packet");
    const MetalAOPass::Program* program=nullptr;
    if (frame.AO) {
        auto& ao=*frame.AO;
        ao.Admitted=nullptr;
        ao.Validate(frame);
        if (!ao.Frozen) ao.Frozen.emplace(ao,m_Recording+1);
        program=&*ao.Frozen;
        if (!program->Matches(frame,m_Recording+1)) throw std::invalid_argument("AO plan identity");
    }
    const bool needsAttachments = frame.Raster || frame.Read || frame.ComputeSource || frame.Reflections ||
        frame.ReflectionInput || frame.TemporalOwner || frame.Temporal || frame.Scaling ||
        frame.Composition || frame.Player || frame.Editor;
    // A plain offscreen clear writes attachments even without a draw.
    // No implicit inputs, attachment continuation or editor-only picking here.
    const bool plainClear = !needsAttachments && frame.Draws.empty() && !frame.EditorPicking && !frame.ShadowAtlas && !frame.World && !frame.Temporal &&
        !frame.ReflectionSamples[0] && !frame.OpaqueBeforeTransmission && !frame.OpaqueDrawCount &&
        !frame.ComputeSource && !frame.Trial && !frame.OutputShader && !frame.ShadowSource &&
        frame.Attachments->Targets[0] && frame.Attachments->Targets[1] && frame.Attachments->Targets[2] &&
        !frame.Attachments->Targets[3] && !frame.Attachments->Targets[4] && !frame.Attachments->Targets[5];
    if (!needsAttachments && frame.Draws.empty() && !frame.ShadowAtlas && !plainClear && !frame.AO && !optical && !frame.TransmissionProducer) {
        if (C1::active) C1::active->Plan(frame,nullptr,m_Registry.Device().get());
        return;
    }
    if (frame.ShadowAtlas) {
        auto* depth = frame.Attachments->Targets[2].get();
        if (!depth || depth->pixelFormat()!=MTL::PixelFormatDepth32Float || depth->sampleCount()!=1 ||
            depth->width()!=frame.Width || depth->height()!=frame.Height || depth->mipmapLevelCount()!=1 ||
            depth->textureType()!=MTL::TextureType2D || frame.World || frame.Temporal || frame.OpaqueBeforeTransmission)
            throw std::invalid_argument("Invalid shadow depth producer");
    }
    Graph graph;
    Pass generate{"material mips",Operation::Transfer,{},{}};
    Pass producer{"ordered framebuffer inputs",Operation::External,{},{}};
    Pass shadows{"stored shadow depth",Operation::Graphics,{},{}};
    Pass cull{"local light tiles",Operation::Compute,{},{}};
    Pass sample{"scene raster",Operation::Graphics,{},{},true};
    std::unordered_map<const void*, Index> imports;
    for (const auto& draw : frame.Draws) for (const auto& binding : draw.Textures) {
        if (!binding || !binding->Image) continue;
        const auto& image = binding->Image;
        if (image->Device != m_Registry.Device() || binding->Texture.get() != image->Native.Texture.get() ||
            !binding->Sampler || frame.ComputeSource)
            throw std::logic_error("Invalid material image binding");
        if (!imports.emplace(image->Backing,Index(graph.Resources.size())).second) continue;
        binding->DeclareImage(graph,generate,sample,Stage::Fragment);
    }
    if (const auto& inputs=frame.Composition) {
        for (auto* asset : {inputs->Dirt,inputs->Grade}) if (asset && asset->Image) {
            const auto& image=asset->Image;
            if (image->Device!=m_Registry.Device() || asset->Texture.get()!=image->Native.Texture.get() || !asset->Sampler)
                throw std::invalid_argument("Invalid lens texture version");
            if (imports.emplace(image->Backing,Index(graph.Resources.size())).second)
                asset->DeclareImage(graph,generate,sample,Stage::Fragment);
        }
    }
    // Borrow existing attachment and default-texture owners for the plan.
    // Native frame generation already holds them and accounts for their bytes.
    auto external = [&](MTL::Texture* texture, Aspect plane, Origin ready) {
        if (!texture || texture->device() != m_Device.get()) throw std::invalid_argument("Invalid surface input");
        auto lease = std::make_shared<Allocation>();
        lease->Device = m_Registry.Device();
        lease->Backing = texture;
        lease->ID = {Kind::Image,0,0,0,0,0};
        lease->Physical = texture->gpuResourceID()._impl;
        const Index id = Index(graph.Resources.size());
        imports.emplace(texture,id);
        graph.Resources.push_back({lease,ready,texture->mipmapLevelCount(),Index(texture->pixelFormat()),
                                   Index(texture->sampleCount()),texture->textureType() == MTL::TextureTypeCube ? 6u : 1u,plane});
        return id;
    };
    std::unordered_set<const MetalSceneSlice*> vertexReads, fragmentReads;
    auto read = [&](const SceneSlice& slice, Stage stage, Usage usage) -> Index {
        if (!slice) return Invalid;
        const auto& page = slice->Storage;
        auto [it, inserted] = imports.emplace(page->Backing,Index(graph.Resources.size()));
        if (inserted) {
            graph.Resources.push_back({page,Origin::Host,page->Native->length()});
            frame.Residency->addAllocation(page->Native.get());
            frame.Skin.Declare(graph,it->second,slice);
            if (slice->Skin && !slice->Skin->Ready)
                for (const auto& input:{slice->Skin->Bind,slice->Skin->Palette})
                    frame.Residency->addAllocation(input->Storage->Native.get());
        }
        auto& used = stage == Stage::Vertex ? vertexReads : fragmentReads;
        if (used.insert(slice.get()).second)
            sample.Uses.push_back({it->second,{slice->Offset,slice->Bytes},Access::Read,stage,usage});
        return it->second;
    };
    // Samplers are immutable state. Descriptor tables reference them just
    // like images, but require no byte allocation or visibility barrier.
    auto sampler = [&](MTL::SamplerState* state) {
        auto [it, inserted] = imports.emplace(state,Index(graph.Resources.size()));
        if (inserted) MetalTextureVersion::DeclareSampler(graph,sample,Stage::Fragment,state,*this);
        return it->second;
    };
    auto sampled = [&](MTL::Texture* texture, bool ordered) {
        if (imports.count(texture)) return imports.at(texture);
        const auto plane = texture && texture->pixelFormat() == MTL::PixelFormatDepth32Float ? Aspect::Depth : Aspect::Color;
        const auto id = external(texture,plane,ordered ? Origin::Produced : Origin::Host);
        const auto& r = graph.Resources[id];
        const Range range{0,r.Extent,0,r.Layers,plane};
        if (ordered) {
            const bool atlas = std::any_of(frame.ShadowInputs.begin(),frame.ShadowInputs.end(),[&](const auto& input) {
                return input.Generation && input.Generation->Targets[2].get() == texture;
            });
            if (atlas)
                shadows.Uses.push_back({id,range,Access::Write,Stage::Attachment,Usage::Attachment,
                                       r.Format,1,Load::Clear,Store::Store});
            else producer.Uses.push_back({id,range,Access::Write,Stage::External,Usage::External,r.Format});
        }
        sample.Uses.push_back({id,range,Access::Read,Stage::Fragment,Usage::Sample,r.Format});
        frame.Residency->addAllocation(texture);
        return id;
    };
    auto packetBuffer = [&](MTL::Buffer* buffer, size_t bytes, bool fragment, bool compute) {
        if (!buffer || !bytes || bytes > buffer->length()) throw std::invalid_argument("Incomplete packet buffer");
        const auto id = Index(graph.Resources.size());
        auto lease = std::make_shared<Allocation>();
        lease->Device = m_Registry.Device();
        lease->Backing = buffer;
        lease->ID = {Kind::Buffer,0,0,0,0,0};
        lease->Physical = buffer->gpuAddress();
        // Charge the borrowed span to the registry only for the plan lifetime.
        lease->Bytes = buffer->length();
        lease->Device->LiveBytes += lease->Bytes;
        graph.Resources.push_back({lease,Origin::Host,buffer->length()});
        if (fragment) sample.Uses.push_back({id,{0,bytes},Access::Read,Stage::Fragment,Usage::Storage});
        if (compute) cull.Uses.push_back({id,{0,bytes},Access::Read,Stage::Compute,Usage::Storage});
        return id;
    };
    for (const auto& local : frame.LocalLights) {
        using Block=Renderer3DUniforms::LocalLightData;
        constexpr size_t first=offsetof(Block,RectMeta);
        if (!local || !local->Lights || local->Lights->size()!=sizeof(Block) ||
            !frame.Lighting.Local || frame.Lighting.Local->size()!=sizeof(Block))
            throw std::invalid_argument("Missing local lighting");
        packetBuffer(local->Buffer.get(),sizeof(Block),true,local->Tiled);
        float rectangles;
        std::memcpy(&rectangles,local->Lights->data()+first,sizeof(rectangles));
        if (rectangles!=float(frame.Lighting.Rectangles) ||
            std::memcmp(static_cast<const uint8_t*>(local->Buffer->contents())+first,
                        frame.Lighting.Local->data()+first,sizeof(Block)-first))
            throw std::invalid_argument("Wrong rectangle upload");
        if (!local->Tiled) continue;
        packetBuffer(local->CullCamera.get(),local->Camera.size(),false,true);
        packetBuffer(local->CullExtent.get(),32,false,true);
        const auto tiles = external(local->Tiles.get(),Aspect::Color,Origin::Produced);
        const Range range{0,1,0,1,Aspect::Color};
        const auto format = graph.Resources[tiles].Format;
        cull.Uses.push_back({tiles,range,Access::Write,Stage::Compute,Usage::Storage,format});
        sample.Uses.push_back({tiles,range,Access::Read,Stage::Fragment,Usage::Sample,format});
    }
    // S05 is the actual nested render encoder, not an imported queue writer.
    // S06-S08 share the single depth backing, including its one-level views.
    Index aoBegin=Invalid, aoEnd=Invalid, aoOutput=Invalid;
    Index aoFirst=Invalid, aoLimit=Invalid;
    bool aoRead=false;
    if (frame.AO) {
        const auto& ao=*frame.AO;
        const auto& r=*ao.Resources;
        aoBegin=Index(graph.Resources.size());
        Pass prepass{"AO prepass",Operation::Graphics,{},{}};
        for (unsigned slot : {0u,2u}) {
            const auto plane=slot ? Aspect::Depth : Aspect::Color;
            auto* t=ao.Planes->Targets[slot].get();
            const auto id=external(t,plane,Origin::Produced);
            prepass.Uses.push_back({id,{0,1,0,1,plane},Access::Write,Stage::Attachment,Usage::Attachment,
                                    Index(t->pixelFormat()),1,Load::Clear,Store::Store});
        }
        graph.Passes.push_back(std::move(prepass));
        for (auto* t : r.Textures()) if (t) external(t,Aspect::Color,Origin::Produced);
        aoEnd=Index(graph.Resources.size());
        aoOutput=imports.at(program->Output);
        aoFirst=Index(graph.Passes.size());
        for (const auto& step : *program) {
            Pass pass{step.Name,Operation::Compute,{},{}};
            pass.Uses.reserve(4);
            for (unsigned slot=0;slot<step.Slots.size();++slot) {
                const auto& binding=step.Slots[slot];
                if (!binding.View) continue;
                const auto id=imports.at(binding.Backing);
                const auto& resource=graph.Resources[id];
                const Range range{binding.First,binding.Levels,0,1,resource.Plane};
                const bool write=step.Writes(slot);
                pass.Uses.push_back({id,range,write ? Access::Write : Access::Read,Stage::Compute,
                                     write ? Usage::Storage : Usage::Sample,resource.Format});
            }
            graph.Passes.push_back(std::move(pass));
        }
        aoLimit=Index(graph.Passes.size());
    }
    // Import stores of the two captured children. The native boundary requires
    // their ended stores in this recording before it may copy either plane.
    Index snapshotPass = Invalid;
    if (optical) {
        Pass stored{"transmission child stores",Operation::External,{},{}};
        Pass copy{"transmission snapshot",Operation::Transfer,{},{}};
        auto plane = [&](MTL::Texture* texture, bool written) {
            if (!texture || texture->width()!=frame.Width || texture->height()!=frame.Height ||
                texture->sampleCount()!=1 || texture->mipmapLevelCount()!=1 ||
                texture->storageMode()==MTL::StorageModeMemoryless)
                throw std::invalid_argument("Transmission plane extent or storage");
            const auto aspect = texture->pixelFormat()==MTL::PixelFormatDepth32Float ? Aspect::Depth : Aspect::Color;
            const auto id = external(texture,aspect,Origin::Produced);
            if (written) stored.Uses.push_back({id,{0,1,0,1,aspect},Access::Write,Stage::External,
                                               Usage::External,Index(texture->pixelFormat())});
            return id;
        };
        for (const auto& t : optical->Target->Targets) if (t) plane(t.get(),true);
        for (auto i : optical->Copies) {
            auto* source = optical->Target->Targets[i].get();
            auto* destination = optical->Snapshot->Targets[i].get();
            const auto src = imports.at(source);
            const auto dst = plane(destination,false);
            const auto& r = graph.Resources[src];
            const Range range{0,1,0,1,r.Plane};
            copy.Uses.push_back({src,range,Access::Read,Stage::Transfer,Usage::Copy,r.Format});
            copy.Uses.push_back({dst,range,Access::Write,Stage::Transfer,Usage::Copy,r.Format});
        }
        for (const auto& [slot,texture] : optical->Inputs) {
            const auto id = slot<=2 ? imports.at(texture) : plane(texture,true);
            const auto& r = graph.Resources[id];
            sample.Uses.push_back({id,{0,1,0,1,r.Plane},Access::Read,Stage::Fragment,Usage::Sample,r.Format});
            frame.Residency->addAllocation(texture);
        }
        graph.Passes.push_back(std::move(stored));
        snapshotPass = Index(graph.Passes.size());
        graph.Passes.push_back(std::move(copy));
    }
    Index sharedIndices=Invalid;
    for (size_t i=0;i<frame.Draws.size();++i) {
        const auto& draw=frame.Draws[i];
        const auto& batch=frame.Raster->Batches[i];
        if (!draw.IndexedMesh) {
            if (sharedIndices==Invalid) {
                sharedIndices=packetBuffer(batch.Indices,batch.Indices->length(),false,false);
                sample.Uses.push_back({sharedIndices,{0,batch.Indices->length()},Access::Read,Stage::Vertex,Usage::Index});
            }
            const auto stream=packetBuffer(draw.Stream,draw.DescriptorOffset()+512,false,false);
            sample.Uses.push_back({stream,{0,sizeof(draw.Camera)},Access::Read,Stage::Vertex,Usage::Storage});
            sample.Uses.push_back({stream,{256,draw.Vertices.size()},Access::Read,Stage::Vertex,Usage::Vertex});
            if (draw.Shader->Artifact().Name=="Renderer2D_Quad")
                sample.Uses.push_back({stream,{draw.DescriptorOffset(),512},Access::Read,Stage::Fragment,Usage::Storage});
            if (draw.Shader->Artifact().Name=="Renderer2D_Quad" || draw.Shader->Artifact().Name=="Renderer2D_Text") {
                for (const auto& t:draw.Textures) {
                    if (!t->Image) sampled(t->Texture.get(),false);
                    sampler(t->Sampler.get());
                    if (draw.Shader->Artifact().Name=="Renderer2D_Text") break;
                }
            }
        }
        if (draw.IndexedMesh && !draw.Scene.Vertices) {
            const bool motion=draw.Shader->Artifact().Name=="SkyMotion";
            const auto& bytes=draw.Uniforms[motion ? 5 : 6];
            packetBuffer(draw.Stream,bytes.size(),true,false);
            const size_t size=batch.Count*sizeof(uint32_t);
            const auto indices=packetBuffer(batch.Indices,size,false,false);
            sample.Uses.push_back({indices,{0,size},Access::Read,Stage::Vertex,Usage::Index});
            if (!motion) {
                if (frame.Lighting.Sky!=i) throw std::invalid_argument("Unexpected environment sky");
                const auto& background=draw.Textures[5];
                RequireCube(background,frame.Lighting.Environment,LightingImageKind::Background);
                sampler(background->Sampler.get());
            }
        }
        const auto& scene = draw.Scene;
        if (!scene.Vertices) continue;
        read(scene.Vertices,Stage::Vertex,Usage::Vertex);
        read(scene.Previous,Stage::Vertex,Usage::Vertex);
        read(scene.Indices,Stage::Vertex,Usage::Index);
        read(scene.View,Stage::Vertex,Usage::Storage);
        read(scene.Object,Stage::Vertex,Usage::Storage);
        if (scene.History || scene.Remap) read(scene.Object,Stage::Fragment,Usage::Storage);
        read(scene.History,Stage::Fragment,Usage::Storage);
        read(scene.History,Stage::Vertex,Usage::Storage);
        const Index material = read(scene.Material,Stage::Fragment,Usage::Storage);
        if (!draw.Shader->Artifact().Direct()) continue;
        if (scene.Remap) {
            CheckLighting(frame,draw);
            const auto count = draw.LocalLights ? Renderer3DUniforms::ForwardMetalBindings::EnvironmentUnits.size() : 1;
            for (size_t i=0; i<count; ++i) {
                const auto& binding = draw.Textures.at(MaterialTextureCount+i);
                if (!binding) throw std::invalid_argument("Missing environment binding");
                sampled(binding->Texture.get(),false);
                sampler(binding->Sampler.get());
            }
            for (const auto& [slot,input] : frame.Raster->Surfaces[i]) {
                if (!slot) continue;
                if (!input) throw std::invalid_argument("Missing framebuffer input");
                if (draw.LocalLights && frame.AO && slot==Renderer3DUniforms::ForwardMetalBindings::ScreenAO) {
                    if (input!=program->Output) throw std::invalid_argument("AO graph binding");
                    if (!aoRead) sample.Uses.push_back({aoOutput,{0,1,0,1,Aspect::Color},Access::Read,
                        Stage::Fragment,Usage::Sample,graph.Resources[aoOutput].Format});
                    aoRead=true;
                } else if (input != draw.Textures[0]->Texture.get()) sampled(input,true);
            }
            read(scene.View,Stage::Fragment,Usage::Storage);
            for (size_t slot=0;slot<scene.Lighting.size();++slot) {
                const auto& slice=slot==5 && draw.LocalLights && frame.Trial && frame.Trial->Shadow ?
                    frame.Trial->RayLighting : scene.Lighting[slot];
                read(slice,Stage::Fragment,Usage::Storage);
            }
        }
        const auto remap = read(scene.Remap,Stage::Fragment,Usage::Storage);
        const auto selection = read(scene.Selection,Stage::Fragment,Usage::Storage);
        const auto table = read(scene.Descriptors,Stage::Fragment,Usage::Storage);
        if (material == Invalid || selection == Invalid || table == Invalid)
            throw std::invalid_argument("Missing indexed scene dependency");
        auto& refs = graph.Resources[selection].References;
        refs.push_back(material);
        refs.push_back(table);
        if (remap != Invalid) graph.Resources[remap].References.push_back(table);
        for (unsigned i = 0; i < MaterialTextureCount; ++i) {
            if (!(scene.Roles & (1u << i))) continue;
            const auto& version = draw.Textures[i];
            auto* texture = version->Texture.get();
            if (version->Image && !imports.count(texture)) throw std::invalid_argument("Unregistered material image");
            const auto image = sampled(texture,false);
            const auto state = sampler(version->Sampler.get());
            auto& reach = graph.Resources[table].References;
            reach.push_back(image);
            reach.push_back(state);
        }
    }
    if (!raster && !needsAttachments && sample.Uses.empty() && !frame.ShadowAtlas && !plainClear && !frame.AO && !optical && !frame.TransmissionProducer) {
        if (C1::active) C1::active->Plan(frame,nullptr,m_Registry.Device().get());
        return;
    }
    Pass resolve{"one bounce resolve",Operation::Graphics,{},{},true};
    const bool mirror=frame.Trial && frame.Trial->Mirror;
    Index query=Invalid;
    if (frame.Trial) {
        const Range whole{0,1,0,1,Aspect::Color};
        if (!frame.Trial->Work || !frame.Trial->Work->MatchesDirectional(*frame.Trial,m_Recording+1))
            throw std::invalid_argument("Hybrid ray plan identity");
        Pass cast{mirror ? (frame.Trial->Shadow ? "mirror and shadow query" : "mirror query") :
                  "directional query",Operation::Compute,{},{}};
        for(const auto& capture:frame.Trial->Receivers) {
            Pass store{"directional receiver",Operation::Graphics,{},{}};
            const Index id=external(capture->Attachments->Targets[0].get(),Aspect::Color,Origin::Produced);
            const auto fmt=graph.Resources[id].Format;
            store.Uses.push_back({id,whole,Access::Write,Stage::Attachment,Usage::Attachment,fmt,1,Load::Clear,Store::Store});
            graph.Passes.push_back(std::move(store));
            cast.Uses.push_back({id,whole,Access::Read,Stage::Compute,Usage::Sample,fmt});
        }
        const Index result=external(frame.Trial->Output.get(),Aspect::Color,Origin::Produced);
        const auto fmt=graph.Resources[result].Format;
        cast.Uses.push_back({result,whole,Access::Write,Stage::Compute,Usage::Storage,fmt});
        if(frame.Trial->Shadow)
            sample.Uses.push_back({result,whole,Access::Read,Stage::Fragment,Usage::Sample,fmt});
        if(mirror)
            resolve.Uses.push_back({result,whole,Access::Read,Stage::Fragment,Usage::Sample,fmt});
        query=Index(graph.Passes.size());
        graph.Passes.push_back(std::move(cast));
    }
    if (!shadows.Uses.empty()) graph.Passes.push_back(std::move(shadows));
    if (!producer.Uses.empty()) graph.Passes.push_back(std::move(producer));
    if (!cull.Uses.empty()) graph.Passes.push_back(std::move(cull));
    if (!generate.Uses.empty()) graph.Passes.push_back(std::move(generate));
    // Child packets and ordered post passes borrow generations already
    // retained by the native slot. Never import a second writer for an
    // intermediate that is produced inside this plan.
    const Index postBegin=Index(graph.Resources.size());
    auto planeID = [&](MTL::Texture* t) -> Index {
        auto found=imports.find(t);
        if (found!=imports.end()) return found->second;
        if (!t || t->textureType()!=MTL::TextureType2D || t->sampleCount()!=1)
            throw std::invalid_argument("Invalid composition plane");
        return external(t,t->pixelFormat()==MTL::PixelFormatDepth32Float ? Aspect::Depth : Aspect::Color,Origin::Produced);
    };
    auto planeUse = [&](Index id, Access mode, Stage stage, Usage usage) {
        const auto& r=graph.Resources.at(id);
        Use u{id,{0,1,0,1,r.Plane},mode,stage,usage,r.Format};
        if (usage==Usage::Attachment) { u.Begin=Load::Clear; u.End=Store::Store; }
        return u;
    };
    auto packetInput = [&](MTL::Texture* t) -> Index {
        const auto first=graph.Resources.size();
        const auto id=planeID(t);
        if (id==first) {
            Pass stored{"child store",Operation::External,{},{}};
            stored.Uses.push_back(planeUse(id,Access::Write,Stage::External,Usage::External));
            graph.Passes.push_back(std::move(stored));
        }
        return id;
    };
    Index temporalFirst=Invalid;
    if (frame.Temporal) {
        auto& pass=*frame.Temporal;
        pass.Admitted=nullptr;
        if (!pass.Frozen) throw std::invalid_argument("Missing temporal program");
        const auto& sequence=*pass.Frozen;
        sequence.Validate(frame);
        using Source=MetalTemporalPass::Source;
        // Keep the exact prior writer independent of this storage's last
        // submitted writer. Compile checks the queue, epoch, serial and equality.
        for (const auto& step:sequence) for (const auto& slot:step.Slots) {
            if (!slot.Texture) continue;
            if (slot.From==Source::Previous) {
                const auto id=planeID(slot.Texture);
                auto& prior=graph.Resources[id];
                prior.Ready=Origin::Queue;
                prior.Producer=sequence.Previous->Writer;
                prior.Storage->LastWriter=sequence.Previous->Color->TemporalWriter;
            } else if (slot.From==Source::Current) {
                const auto id=planeID(slot.Texture);
                graph.Outputs.push_back({id,{0,1,0,1,Aspect::Color}});
            } else if (slot.From!=Source::Resolved) packetInput(slot.Texture);
        }
        temporalFirst=Index(graph.Passes.size());
        for (const auto& step:sequence) {
            const bool copy=step.Kind==MetalTemporalPass::Op::Copy;
            Pass operation{step.Name,copy ? Operation::Transfer : Operation::Compute,{},{}};
            operation.Uses.reserve(step.Count);
            for (const auto& slot:step.Slots) if (slot.Texture) {
                const auto usage=slot.Mode==Access::Read ? Usage::Sample : Usage::Storage;
                operation.Uses.push_back(planeUse(planeID(slot.Texture),slot.Mode,
                    copy ? Stage::Transfer : Stage::Compute,copy ? Usage::Copy : usage));
            }
            graph.Passes.push_back(std::move(operation));
        }
    }
    Index scalerPass=Invalid;
    if (frame.Scaling) {
        const auto& s=*frame.Scaling;
        const auto source=packetInput(s.Slots[3]);
        if (s.Spatial || s.Temporal) {
            Pass fx{s.Temporal ? "temporal FX" : "spatial FX",Operation::External,{},{}};
            fx.Uses.push_back(planeUse(source,Access::Read,Stage::External,Usage::External));
            if (s.Temporal) for (auto* t : {s.Depth,s.Motion})
                fx.Uses.push_back(planeUse(packetInput(t),Access::Read,Stage::External,Usage::External));
            fx.Uses.push_back(planeUse(planeID(s.Slots[0]),Access::Write,Stage::External,Usage::External));
            scalerPass=Index(graph.Passes.size());
            graph.Passes.push_back(std::move(fx));
            sample.Uses.push_back(planeUse(source,Access::Read,Stage::Fragment,Usage::Sample));
        }
        for (unsigned i=0;i<3;++i)
            sample.Uses.push_back(planeUse(packetInput(s.Slots[i]),Access::Read,Stage::Fragment,Usage::Sample));
    }
    Index cameraBegin = Invalid;
    if (frame.CameraProgram) {
        const auto& camera = *frame.CameraProgram;
        frame.CameraAdmitted = nullptr;
        if (!camera.Matches(frame)) throw std::invalid_argument("Camera packet identity");
        if (const auto& e = frame.ExposureMeter) {
            packetInput(frame.World->Attachments->Targets[0].get());
            packetInput(frame.World->Attachments->Targets[2].get());
            if (e->Predecessor) {
                auto& gain = graph.Resources[planeID(e->Previous->Targets[0].get())];
                gain.Ready = Origin::Queue;
                gain.Producer = e->Predecessor->Writer();
                gain.Storage->LastWriter = e->Previous->GainReceipt;
            }
        }
        if (frame.Shutter || frame.Defocus) {
            const auto& planes = frame.OpticalInputs().Targets;
            packetInput(planes[0].get());
            packetInput(planes[2].get());
            if (frame.Shutter) {
                packetInput(planes[1].get());
                for (unsigned slot : {0u,1u})
                    packetInput(frame.World->MotionSource->Attachments->Targets[slot].get());
            }
        }
        cameraBegin = Index(graph.Passes.size());
        for (const auto& step : camera.Steps) {
            Pass pass{step.Name,step.Groups ? Operation::Compute : Operation::Graphics,{},{}};
            for (unsigned slot=0; slot<step.Inputs.size(); ++slot)
                if (step.Reads & (1u<<slot))
                    pass.Uses.push_back(planeUse(imports.at(step.Inputs[slot]),Access::Read,
                                                step.Groups ? Stage::Compute : Stage::Fragment,Usage::Sample));
            for (const auto& target : step.Output->Targets) if (target) {
                auto* t = target.get();
                if (imports.count(t) || t->pixelFormat()!=MTL::PixelFormatRGBA32Float ||
                    t->width()!=step.Output->Width || t->height()!=step.Output->Height)
                    throw std::invalid_argument("Camera output storage");
                // Native full-viewport overwrite with DontCare load. The general
                // graph attachment contract does not assume such coverage.
                pass.Uses.push_back(planeUse(planeID(t),Access::Write,step.Groups ? Stage::Compute : Stage::Attachment,
                                            step.Groups ? Usage::Storage : Usage::External));
            }
            graph.Passes.push_back(std::move(pass));
        }
        for (auto* t : camera.Exports) if (t)
            sample.Uses.push_back(planeUse(imports.at(t),Access::Read,Stage::Fragment,Usage::Sample));
    } else if (frame.ExposureMeter || frame.Shutter || frame.Defocus)
        throw std::invalid_argument("Missing camera program");
    Index bloomStart = Invalid;
    const auto* glare = frame.Glare.get();
    const bool flare = frame.Lens && frame.Lens->Flare;
    if ((!glare && (flare || frame.BloomIntensity>0)) ||
        flare!=bool(frame.Lens && frame.Lens->Presentation.Gate.w>.5f))
        throw std::invalid_argument("Missing glare program");
    if (glare) {
        frame.GlareRecording = 0;
        const auto& guide = frame.OpticalGuide ? frame.OpticalGuide : frame.World;
        const auto& steps = glare->Steps;
        if (glare->View!=&frame || !guide || guide.get()!=glare->Guide ||
            glare->Intensity!=frame.BloomIntensity || flare!=bool(glare->Flare) ||
            (flare && bool(glare->Instances)!=(frame.Lens->Parameters.Shape.w<0.f)))
            throw std::invalid_argument("Glare packet identity");
        if (steps.empty() || steps.size()!=glare->Required || steps.back().Target!=glare->Terminal ||
            steps.front().Source!=guide->Attachments || glare->Highlight>=steps.size())
            throw std::invalid_argument("Bloom terminal producer");
        const auto source = packetInput(steps.front().Input);
        const auto depth = frame.Defocus ? packetInput(guide->Attachments->Targets[2].get()) : Invalid;
        const auto scratch = [&](MTL::Texture* t) {
            if (!t || t->sampleCount()!=1 || t->mipmapLevelCount()!=1 ||
                t->textureType()!=MTL::TextureType2D || t->pixelFormat()!=MTL::PixelFormatRGBA16Float ||
                t->storageMode()==MTL::StorageModeMemoryless || imports.count(t))
                throw std::invalid_argument("Invalid or aliased bloom scratch");
            return planeID(t);
        };
        bloomStart = Index(graph.Passes.size());
        for (const auto& step : steps) {
            const bool up = step.Parameters.x==2.f;
            if (step.Output->Width!=(up ? step.Fine->Width : (step.Source->Width+1)/2) ||
                step.Output->Height!=(up ? step.Fine->Height : (step.Source->Height+1)/2))
                throw std::invalid_argument("Bloom filter extent");
            Pass filter{"HDR filter",Operation::Graphics,{},{}};
            const auto input = [&](Index id) {
                filter.Uses.push_back(planeUse(id,Access::Read,Stage::Fragment,Usage::Sample));
            };
            if (&step==&steps.front()) {
                input(source);
                if (frame.Defocus) {
                    input(depth);
                    input(planeID(frame.Defocus->Layers->Targets[0].get()));
                    input(planeID(frame.Defocus->Layers->Targets[1].get()));
                    input(planeID(frame.Defocus->DilatedTiles->Targets[0].get()));
                }
                if (frame.Shutter) input(planeID(frame.Shutter->Filtered->Targets[0].get()));
            } else input(planeID(step.Input));
            if (up) input(planeID(step.Detail));
            // The native full-screen triangle covers the exact output. DontCare
            // + store requires the checked native boundary, never a fictitious clear.
            filter.Uses.push_back(planeUse(scratch(step.Target),Access::Write,Stage::Attachment,Usage::External));
            graph.Passes.push_back(std::move(filter));
        }
        if (frame.BloomIntensity>0)
            sample.Uses.push_back(planeUse(planeID(glare->Terminal),Access::Read,Stage::Fragment,Usage::Sample));
        if (flare) {
            Pass lens{"lens flare",Operation::Graphics,{},{}};
            lens.Uses.push_back(planeUse(planeID(steps[glare->Highlight].Target),Access::Read,
                                         glare->Instances ? Stage::Vertex : Stage::Fragment,Usage::Sample));
            const auto output = scratch(glare->Flare);
            lens.Uses.push_back(planeUse(output,Access::Write,Stage::Attachment,Usage::Attachment));
            graph.Passes.push_back(std::move(lens));
            sample.Uses.push_back(planeUse(output,Access::Read,Stage::Fragment,Usage::Sample));
        }
    }
    Index reflectionPass=Invalid;
    std::unique_ptr<MetalRenderer2DFrame::ReflectionProgram> reflection;
    if (frame.Reflections) {
        if (!frame.Reflections->Matches(frame)) throw std::invalid_argument("Reflection packet identity");
        reflection=std::make_unique<MetalRenderer2DFrame::ReflectionProgram>(*frame.Reflections);
        auto& r=*reflection;
        r.Recording=m_Recording+1;
        std::copy(r.Surface.Planes.begin(),r.Surface.Planes.end(),r.Inputs.begin());
        const auto& trial=frame.World->Trial;
        const bool ray=trial && trial->Mirror;
        r.Parameters.Camera.w=ray ? 1.f : 0.f;
        r.Inputs[6]=ray ? trial->Output.get() : r.Planar.Writer ? r.Planar.Planes[0] : r.Inputs[0];
        r.Inputs[7]=r.Center.Writer ? r.Center.Planes[1] : r.Inputs[1];
        Pass tile{"spatial reflection resolve",Operation::Graphics,{},{}};
        auto& pass=r.Tiled() ? tile : sample;
        const auto factor=r.Center.Writer ? 2u : 1u;
        for (unsigned i=0;i<8;++i) {
            auto* t=r.Inputs[i];
            if ((i==6 && t==r.Inputs[0]) || (i==7 && t==r.Inputs[1])) continue;
            if (!t || t->mipmapLevelCount()!=1 || t->storageMode()==MTL::StorageModeMemoryless ||
                (i<6 && (t->width()!=frame.Width*factor || t->height()!=frame.Height*factor)))
                throw std::invalid_argument("Missing reflection guide");
            pass.Uses.push_back(planeUse(packetInput(t),Access::Read,Stage::Fragment,Usage::Sample));
        }
        if (r.Tiled()) {
            for (unsigned i=0;i<2;++i) {
                auto* t=r.Tiles[i]=frame.ReflectionSamples[i].get();
                if (!t || t->sampleCount()!=4 || t->storageMode()!=MTL::StorageModeMemoryless ||
                    t->width()!=frame.Width || t->height()!=frame.Height)
                    throw std::invalid_argument("Reflection tile");
                const auto id=external(t,Aspect::Color,Origin::Produced);
                tile.Uses.push_back({id,{0,1,0,1,Aspect::Color},Access::Write,Stage::Attachment,Usage::Attachment,
                    Index(t->pixelFormat()),4,Load::Clear,i ? Store::Discard : Store::Resolve,
                    i ? Invalid : planeID(r.Destination.Planes[0])});
            }
            reflectionPass=Index(graph.Passes.size());
            graph.Passes.push_back(std::move(tile));
        }
        if (!r.Matches(frame)) throw std::invalid_argument("Reflection route");
        Pass copy{"reflection metadata",Operation::Transfer,{},{}};
        for (unsigned i=r.Tiled() ? 1 : 2;i<3;++i) {
            auto* t=i==1 ? r.Inputs[7] : r.Depth();
            if (!t || t->width()!=frame.Width || t->height()!=frame.Height ||
                t->pixelFormat()!=r.Destination.Planes[i]->pixelFormat())
                throw std::invalid_argument("Reflection metadata");
            copy.Uses.push_back(planeUse(packetInput(t),Access::Read,Stage::Transfer,Usage::Copy));
            copy.Uses.push_back(planeUse(planeID(r.Destination.Planes[i]),Access::Write,Stage::Transfer,Usage::Copy));
        }
        graph.Passes.push_back(std::move(copy));
    }
    Index depthTransfer=Invalid;
    if (const auto& inputs=frame.Composition) {
        for (auto* asset : {inputs->Dirt,inputs->Grade}) if (asset) {
            if (!asset->Image) sampled(asset->Texture.get(),false);
            sampler(asset->Sampler.get());
        }
        const auto& planes=inputs->Source->Targets;
        for (unsigned i=0;i<2;++i)
            sample.Uses.push_back(planeUse(packetInput(planes[i].get()),Access::Read,Stage::Fragment,Usage::Sample));
        const auto depth=packetInput(planes[2].get());
        if (inputs->Warp || frame.Defocus)
            sample.Uses.push_back(planeUse(depth,Access::Read,Stage::Fragment,Usage::Sample));
        if (!inputs->Warp) {
            const auto dest=planeID(inputs->Target->Targets[2].get());
            Pass copy{"world depth",Operation::Transfer,{},{}};
            copy.Uses={planeUse(depth,Access::Read,Stage::Transfer,Usage::Copy),
                       planeUse(dest,Access::Write,Stage::Transfer,Usage::Copy)};
            depthTransfer=Index(graph.Passes.size());
            graph.Passes.push_back(std::move(copy));
        }
    }
    if (const auto& source=frame.ComputeSource) {
        Pass shade{"color dispatch",Operation::Compute,{},{}};
        Pass blit{"color dispatch metadata",Operation::Transfer,{},{}};
        for (unsigned i=0;i<3;++i) {
            auto& pass=i ? blit : shade;
            const auto stage=i ? Stage::Transfer : Stage::Compute;
            auto* input=source->Attachments->Targets[i].get();
            auto* output=frame.Attachments->Targets[i].get();
            if (!input || !output || input->width()!=output->width() || input->height()!=output->height() ||
                input->pixelFormat()!=output->pixelFormat()) throw std::invalid_argument("Compute plane mismatch");
            pass.Uses.push_back(planeUse(packetInput(input),Access::Read,stage,i ? Usage::Copy : Usage::Sample));
            pass.Uses.push_back(planeUse(planeID(output),Access::Write,stage,i ? Usage::Copy : Usage::Storage));
        }
        graph.Passes.push_back(std::move(shade));
        graph.Passes.push_back(std::move(blit));
    }
    const Index postEnd=Index(graph.Resources.size());
    Index rasterFirst=Invalid;
    if (frame.ComputeSource) {
        if (!sample.Uses.empty()) throw std::invalid_argument("Unexpected raster inputs for compute");
    } else if (raster || needsAttachments || frame.ShadowAtlas || plainClear || optical || frame.TransmissionProducer) {
        // Existing encoders replay opaque draws at sample frequency before
        // the optional load/store continuation. Declare the same read closure.
        Pass ms{"opaque MSAA",Operation::Graphics,{},{}};
        Pass continuation{"ordered transparency",Operation::Graphics,{},{}};
        const bool resume = raster && raster->Count==3;
        if (raster) ms.Uses = sample.Uses;
        if (resume) continuation.Uses = sample.Uses;
        Index hdr = Invalid;
        for (const auto& target : frame.Attachments->Targets) if (target) {
            const auto plane = target->pixelFormat() == MTL::PixelFormatDepth32Float ? Aspect::Depth : Aspect::Color;
            const bool load = frame.Temporal || frame.OpaqueBeforeTransmission ||
                              (plane==Aspect::Depth && frame.World && !(frame.Composition && frame.Composition->Warp)) ||
                              (plane == Aspect::Color && frame.ReflectionSamples[0]);
            const auto id = optical ? imports.at(target.get()) :
                (reflection || frame.Temporal || frame.Composition) ? planeID(target.get()) : external(target.get(),plane,Origin::Produced);
            if (target.get() == frame.Attachments->Targets[0].get()) hdr = id;
            const Range region{0,1,0,1,plane};
            const auto format = Index(target->pixelFormat());
            if (load && !optical && !frame.Temporal && !frame.Composition && !reflection) {
                Pass prior{"retained framebuffer",Operation::External,{},{}};
                prior.Uses.push_back({id,region,Access::Write,Stage::External,Usage::External,format});
                graph.Passes.push_back(std::move(prior));
            }
            const bool tileOnly = target->storageMode() == MTL::StorageModeMemoryless;
            sample.Uses.push_back({id,region,load ? Access::ReadWrite : Access::Write,Stage::Attachment,Usage::Attachment,
                                   format,1,load ? Load::Load : Load::Clear,tileOnly ? Store::Discard : Store::Store});
            if (resume) continuation.Uses.push_back({id,region,Access::ReadWrite,Stage::Attachment,Usage::Attachment,
                                                     format,1,Load::Load,Store::Store});
            if (mirror) {
                if(tileOnly || load || target->width()!=frame.Width || target->height()!=frame.Height ||
                    target->sampleCount()!=1 || target->mipmapLevelCount()!=1)
                    throw std::logic_error("invalid mirror surface");
                resolve.Uses.push_back({id,region,Access::Read,Stage::Fragment,Usage::Sample,format});
            }
            if (!tileOnly) graph.Outputs.push_back({id,region});
        }
        rasterFirst=Index(graph.Passes.size());
        graph.Passes.push_back(std::move(sample));
        if (raster) {
            for (auto* target : raster->Tiles) {
                const bool depth = target->pixelFormat() == MTL::PixelFormatDepth32Float;
                const auto plane = depth ? Aspect::Depth : Aspect::Color;
                const auto id = external(target,plane,Origin::Produced);
                ms.Uses.push_back({id,{0,1,0,1,plane},Access::Write,Stage::Attachment,Usage::Attachment,
                                   Index(target->pixelFormat()),raster->Samples,Load::Clear,
                                   depth ? Store::Discard : Store::Resolve,depth ? Invalid : hdr});
            }
            graph.Passes.push_back(std::move(ms));
            if (resume) graph.Passes.push_back(std::move(continuation));
        }
    } else graph.Passes.push_back(std::move(sample));
    const Index rasterLimit=Index(graph.Passes.size());
    if (mirror) {
        if(resolve.Uses.size()!=7) throw std::logic_error("missing reflection inputs");
        graph.Passes.push_back(std::move(resolve));
    }
    // The player hands off to the OS drawable. The editor writes a retained
    // export instead. Both sample the original alpha when using spatial FX.
    const auto* editor=frame.Editor.get();
    const auto* player=editor ? &editor->Display : frame.Player.get();
    Index picking=Invalid, display=Invalid, exportID=Invalid;
    if (const auto& request=frame.Read) {
        auto* staging=frame.Buffers.at(0).get();
        if (!request->Input.Matches(&frame) || !staging || staging->storageMode()!=MTL::StorageModeShared)
            throw std::invalid_argument("Framebuffer staging identity");
        const auto dest=packetBuffer(staging,request->Bytes,false,false);
        graph.Resources[dest].Ready=Origin::Produced;
        picking=Index(graph.Passes.size());
        Pass read{"framebuffer readback",Operation::Readback,{},{},true};
        for (size_t i=0;i<request->Count;++i) {
            const auto& step=request->Steps[i];
            const Range span{step.Offset,step.Pitch*frame.Height};
            read.Uses.push_back(planeUse(imports.at(step.Source),Access::Read,Stage::Transfer,Usage::Copy));
            read.Uses.push_back({dest,span,Access::Write,Stage::Transfer,Usage::Copy});
            graph.Outputs.push_back({dest,span});
        }
        graph.Passes.push_back(std::move(read));
    }
    if (player) {
        const auto original=imports.at(player->Source->Targets[0].get());
        Pass fit{"player display",Operation::External,{},{},true};
        if (player->Scaler) {
            const auto color=planeID(player->Color);
            Pass fx{"display spatial FX",Operation::External,{},{}};
            fx.Uses={planeUse(original,Access::Read,Stage::External,Usage::External),
                     planeUse(color,Access::Write,Stage::External,Usage::External)};
            graph.Passes.push_back(std::move(fx));
            fit.Uses.push_back(planeUse(color,Access::Read,Stage::Fragment,Usage::Sample));
        }
        fit.Uses.push_back(planeUse(original,Access::Read,Stage::Fragment,Usage::Sample));
        if (editor) {
            fit.Op=Operation::Graphics;
            fit.Name=editor->Outline ? "editor display + outline" : "editor display";
            if (editor->Outline) {
                const auto id=imports.at(editor->Display.Source->Targets[1].get());
                fit.Uses.push_back(planeUse(id,Access::Read,Stage::Fragment,Usage::Sample));
            }
            exportID=planeID(editor->Target->Targets[0].get());
            fit.Uses.push_back(planeUse(exportID,Access::Write,Stage::Attachment,Usage::Attachment));
            graph.Outputs.push_back({exportID,{0,1,0,1,Aspect::Color}});
        }
        display=Index(graph.Passes.size());
        graph.Passes.push_back(std::move(fit));
    }
    for (auto& resource : graph.Resources) if (!resource.References.empty()) {
        auto& refs = resource.References;
        std::sort(refs.begin(),refs.end());
        refs.erase(std::unique(refs.begin(),refs.end()),refs.end());
    }
    const auto registered = m_GraphTrace ? Clock::now() : Clock::time_point{};
    const auto plan = std::move(graph).Compile(m_Registry.Device(), m_Serial);
    if (C1::active) C1::active->Plan(frame,&plan,m_Registry.Device().get());
    if (const auto& execution=frame.Raster) {
        const auto& pass=plan.Passes.at(rasterFirst);
        if (pass.Op!=Operation::Graphics || !execution->Target.Matches(&frame))
            throw std::invalid_argument("Missing raster execution");
        for (auto* target:execution->Target.Planes) if (target) {
            const auto id=imports.at(target);
            if (std::none_of(pass.Uses.rbegin(),pass.Uses.rend(),[&](const auto& u) {
                return u.ResourceIndex==id && u.Intent==Usage::Attachment && u.Mode!=Access::Read;
            })) throw std::invalid_argument("Missing raster attachment");
        }
    }
    if (frame.Temporal) {
        auto& pass=*frame.Temporal;
        const auto& sequence=*pass.Frozen;
        Index position=temporalFirst;
        for (const auto& step:sequence) {
            const auto& compiledStep=plan.Passes.at(position++);
            const bool copy=step.Kind==MetalTemporalPass::Op::Copy;
            if (compiledStep.Name!=step.Name || compiledStep.Op!=(copy ? Operation::Transfer : Operation::Compute))
                throw std::invalid_argument("Temporal operation order");
            size_t index=0;
            for (const auto& slot:step.Slots) if (slot.Texture) {
                const auto& use=compiledStep.Uses.at(index++);
                const auto& image=plan.Resources[use.ResourceIndex];
                if (image.Storage->Backing!=slot.Texture || use.Mode!=slot.Mode ||
                    use.Pipeline!=(copy ? Stage::Transfer : Stage::Compute) ||
                    use.Intent!=(copy ? Usage::Copy : slot.Mode==Access::Read ? Usage::Sample : Usage::Storage) ||
                    use.Region.First || use.Region.Count!=1 || use.Region.Layer || use.Region.Layers!=1)
                    throw std::invalid_argument("Temporal operation binding");
            }
            if (index!=compiledStep.Uses.size()) throw std::invalid_argument("Temporal operation extent");
        }
        // Require the final resolve/composite and the exact paired blit to
        // feed all three loads on the following transparent raster.
        unsigned loaded=0;
        for (const auto& edge:plan.Edges) if (edge.Type==Hazard::RAW && edge.Destination==Stage::Attachment) {
            const auto* backing=plan.Resources[edge.ResourceIndex].Storage->Backing;
            for (unsigned i=0;i<3;++i) if (backing==frame.Attachments->Targets[i].get() &&
                edge.From==position-(i ? 1u : 2u)) loaded|=1u<<i;
        }
        if (loaded!=7) throw std::invalid_argument("Temporal continuation inputs");
        pass.Recording=m_Recording+1;
        pass.Admitted=&sequence;
    }
    if (scalerPass!=Invalid) {
        const auto& s=*frame.Scaling;
        unsigned inputs=0, outputs=0;
        for (const auto& e:plan.Edges) if (e.Type==Hazard::RAW) {
            if (e.To==scalerPass && e.Source==Stage::External) ++inputs;
            if (e.From==scalerPass && e.Destination==Stage::Fragment &&
                plan.Resources[e.ResourceIndex].Storage->Backing==s.Slots[0]) ++outputs;
        }
        if (inputs!=(s.Temporal ? 3u : 1u) || outputs!=1) throw std::invalid_argument("MetalFX handoff");
    }
    if (frame.CameraProgram) {
        const auto& camera = *frame.CameraProgram;
        Index cursor = cameraBegin;
        for (const auto& step : camera.Steps) {
            const auto& pass = plan.Passes.at(cursor++);
            if (pass.Name!=step.Name || pass.Op!=(step.Groups ? Operation::Compute : Operation::Graphics))
                throw std::invalid_argument("Camera operation sequence");
            size_t next = 0;
            auto verify = [&](MTL::Texture* texture, Access mode) {
                const auto& use = pass.Uses.at(next++);
                if (use.Mode!=mode || plan.Resources[use.ResourceIndex].Storage->Backing!=texture ||
                    use.Region.First || use.Region.Count!=1 || use.Region.Layer || use.Region.Layers!=1)
                    throw std::invalid_argument("Camera compiled plane");
            };
            for (unsigned slot=0; slot<step.Inputs.size(); ++slot)
                if (step.Reads & (1u<<slot)) verify(step.Inputs[slot],Access::Read);
            for (const auto& output : step.Output->Targets) if (output) verify(output.get(),Access::Write);
            if (next!=pass.Uses.size()) throw std::invalid_argument("Camera operation arity");
        }
        for (auto* t : camera.Exports) if (t) {
            const auto id = imports.at(t);
            const auto& span = plan.Lifetimes[id];
            if (span.First<cameraBegin || span.First>=cursor || plan.Passes.at(span.Last).Name!="scene raster" ||
                std::none_of(plan.Edges.begin(),plan.Edges.end(),[&](const auto& edge) {
                    return edge.ResourceIndex==id && edge.Type==Hazard::RAW &&
                           edge.From==span.First && edge.To==span.Last && edge.Destination==Stage::Fragment;
                }))
                throw std::invalid_argument("Camera export version");
        }
        frame.CameraAdmitted = &camera;
    }
    if (glare) {
        const Index lensStep = bloomStart + Index(glare->Required);
        const Index end = lensStep + Index(flare);
        if (end>=plan.Passes.size()) throw std::invalid_argument("Incomplete glare sequence");
        for (Index p=bloomStart; p<end; ++p) {
            const auto& filter = plan.Passes[p];
            const auto* target = p==lensStep ? glare->Flare : glare->Steps[p-bloomStart].Target;
            const auto* input = p==lensStep ? glare->Steps[glare->Highlight].Target : glare->Steps[p-bloomStart].Input;
            if (filter.Op!=Operation::Graphics || filter.Uses.size()<2 ||
                filter.Uses.front().Mode!=Access::Read ||
                plan.Resources[filter.Uses.front().ResourceIndex].Storage->Backing!=input ||
                filter.Uses.back().Mode!=Access::Write ||
                plan.Resources[filter.Uses.back().ResourceIndex].Storage->Backing!=target)
                throw std::invalid_argument("Glare write order");
        }
        bool highlightRead=!flare, flareRead=!flare, glowRead=frame.BloomIntensity<=0;
        for (const auto& edge : plan.Edges) {
            if (edge.From<bloomStart || edge.From>=end || edge.Type!=Hazard::RAW ||
                edge.Source!=Stage::Attachment || edge.Region.First || edge.Region.Count!=1 ||
                edge.Region.Layer || edge.Region.Layers!=1) continue;
            if (edge.To==lensStep && edge.From==bloomStart+glare->Highlight &&
                edge.Destination==(glare->Instances ? Stage::Vertex : Stage::Fragment)) highlightRead=true;
            if (edge.To>=end && edge.Destination==Stage::Fragment && plan.Passes[edge.To].Name=="scene raster") {
                if (edge.From==lensStep) flareRead=true;
                if (edge.From==lensStep-1) glowRead=true;
            }
        }
        if (!highlightRead || !flareRead || !glowRead) throw std::invalid_argument("Glare export version");
        frame.GlareRecording = m_Recording+1;
    }
    if (reflection) {
        const auto& r=*reflection;
        const Index draw=r.Tiled() ? reflectionPass : rasterFirst;
        const auto requiresWriter=[&](MTL::Texture* t,Index to,Stage source,Stage dest) {
            if (std::none_of(plan.Edges.begin(),plan.Edges.end(),[&](const auto& e) {
                return e.To==to && e.Type==Hazard::RAW && e.Source==source && e.Destination==dest &&
                    plan.Resources[e.ResourceIndex].Storage->Backing==t;
            })) throw std::invalid_argument("Reflection input version");
        };
        for (auto* t:r.Inputs) requiresWriter(t,draw,Stage::External,Stage::Fragment);
        for (unsigned i=r.Tiled() ? 1 : 2;i<3;++i) {
            requiresWriter(i==1 ? r.Inputs[7] : r.Depth(),rasterFirst-1,Stage::External,Stage::Transfer);
            requiresWriter(r.Destination.Planes[i],rasterFirst,Stage::Transfer,Stage::Attachment);
        }
        if (r.Tiled()) requiresWriter(r.Destination.Planes[0],rasterFirst,Stage::Attachment,Stage::Attachment);
        frame.Reflection=std::move(reflection);
        frame.WaitForSurfaceInputs=true;
    }
    if (depthTransfer!=Invalid && std::none_of(plan.Edges.begin(),plan.Edges.end(),[&](const auto& edge) {
            return edge.From==depthTransfer && edge.To==depthTransfer+1 && edge.Type==Hazard::RAW &&
                   edge.Destination==Stage::Attachment;
        })) throw std::invalid_argument("Missing world depth load");
    if (display!=Invalid) {
        unsigned reads=0;
        for (const auto& e:plan.Edges) if (e.To==display && e.Type==Hazard::RAW &&
            e.Destination==Stage::Fragment && (e.Source==Stage::Attachment || e.Source==Stage::External)) ++reads;
        if (reads+unsigned(bool(editor))!=plan.Passes[display].Uses.size())
            throw std::invalid_argument("Missing display input");
        if (editor) {
            const auto& draw=plan.Passes[display];
            const auto& store=draw.Uses.back();
            if (draw.Op!=Operation::Graphics || reads!=1u+bool(player->Scaler)+bool(editor->Outline) ||
                store.ResourceIndex!=exportID || store.Begin!=Load::Clear || store.End!=Store::Store ||
                plan.Resources[exportID].Storage->Backing!=editor->Target->Targets[0].get())
                throw std::invalid_argument("Editor display export");
            const auto input=[&](size_t slot, MTL::Texture* texture) {
                const auto& use=draw.Uses.at(slot);
                if (use.Pipeline!=Stage::Fragment || use.Intent!=Usage::Sample ||
                    plan.Resources.at(use.ResourceIndex).Storage->Backing!=texture)
                    throw std::invalid_argument("Editor display binding");
            };
            input(0,player->Color);
            if (player->Scaler) input(1,player->Source->Targets[0].get());
            if (editor->Outline) input(reads-1,player->Source->Targets[1].get());
            if (editor->Copies()!=(frame.Read ? frame.Read->Count : 0))
                throw std::invalid_argument("Editor pick plan");
        }
    }
    if (const auto& request=frame.Read) {
        const auto& read=plan.Passes.at(picking);
        if (read.Op!=Operation::Readback || read.Uses.size()!=2*request->Count)
            throw std::invalid_argument("Readback sequence");
        for (size_t i=0;i<request->Count;++i) {
            const auto& step=request->Steps[i];
            const auto& src=read.Uses[2*i];
            const auto& dst=read.Uses[2*i+1];
            if (plan.Resources[src.ResourceIndex].Storage->Backing!=step.Source ||
                plan.Resources[dst.ResourceIndex].Storage->Backing!=frame.Buffers[0].get() ||
                src.Mode!=Access::Read || dst.Mode!=Access::Write ||
                dst.Region.First!=step.Offset || dst.Region.Count!=step.Pitch*frame.Height ||
                std::none_of(plan.Edges.begin(),plan.Edges.end(),[&](const auto& edge) {
                    return edge.To==picking && edge.Type==Hazard::RAW && edge.ResourceIndex==src.ResourceIndex &&
                        edge.Source==(frame.ComputeSource ? (step.Plane ? Stage::Transfer : Stage::Compute) :
                            Stage::Attachment) && edge.Destination==Stage::Transfer;
                })) throw std::invalid_argument("Readback producing version");
        }
        frame.ReadStaging=frame.Buffers[0].get();
    }
    const auto compiled = m_GraphTrace ? Clock::now() : Clock::time_point{};
    // Lower only this slice. Imported host writes precede commit on shared
    // storage. Earlier queue producers require the same visibility as local RAW.
    for (const auto& resource : plan.Resources) {
        if (resource.Plane == Aspect::Buffer) continue;
        if (!resource.Storage->Bytes) {
            // Dynamic mip leases have native residency through the draw.
            if (resource.Ready==Origin::Queue && resource.Extent>1) frame.WaitForMips=true;
            continue;
        }
        const auto image = std::static_pointer_cast<const Realization<Kind::Image,MetalImage>>(resource.Storage);
        frame.Residency->addAllocation(image->Native.Texture.get());
        if (resource.Ready == Origin::Queue) {
            if (image->Native.ExternalProduced) frame.WaitForSurfaceInputs=true;
            else if (image->Native.DispatchProduced) frame.WaitForDispatch = true;
            else frame.WaitForMips = true;
        }
    }
    std::unordered_set<Index> generated;
    unsigned receiverEdges=0, surfaceEdges=0;
    bool aoEdge=false;
    unsigned snapshotReads=0, snapshotSamples=0, resumedWrites=0;
    for (const auto& edge : plan.Edges) {
        if (edge.To==picking && edge.Type==Hazard::RAW && edge.Destination==Stage::Transfer) continue;
        if (display!=Invalid && edge.Type==Hazard::RAW && (edge.To==display ||
            (player->Scaler && edge.To==display-1 &&
             edge.Destination==Stage::External)))
            continue; // DisplayOutput waits for all stages. FX follows the fragment barrier.
        if (edge.ResourceIndex>=postBegin && edge.ResourceIndex<postEnd) {
            // Native temporal dispatch, post encoders and blits retain
            // their device barriers. Reject unrelated hazards in this slice.
            const bool raw=edge.Type==Hazard::RAW;
            if (raw && edge.Source==Stage::External &&
                (edge.Destination==Stage::Compute || edge.Destination==Stage::Transfer ||
                 edge.Destination==Stage::Fragment || edge.Destination==Stage::External)) continue;
            if (edge.Source==Stage::Compute && (raw || edge.Type==Hazard::WAW) &&
                (edge.Destination==Stage::Compute || edge.Destination==Stage::Attachment ||
                 edge.Destination==Stage::Fragment)) continue;
            if (edge.Source==Stage::Transfer && edge.Destination==Stage::Attachment &&
                (raw || edge.Type==Hazard::WAW)) continue;
            if (raw && edge.Source==Stage::Attachment &&
                (edge.Destination==Stage::Vertex || edge.Destination==Stage::Fragment)) continue;
            if (frame.Reflection && frame.Reflection->Tiled() && edge.From==reflectionPass &&
                edge.To==rasterFirst && edge.Source==Stage::Attachment && edge.Destination==Stage::Attachment) continue;
            throw std::invalid_argument("Unsupported composition dependency");
        }
        if (optical && (edge.From==snapshotPass || edge.To==snapshotPass)) {
            if (edge.To==snapshotPass && edge.Source==Stage::External && edge.Type==Hazard::RAW)
                ++snapshotReads;
            else if (edge.From==snapshotPass && edge.Destination==Stage::Fragment && edge.Type==Hazard::RAW)
                ++snapshotSamples;
            else if (edge.From==snapshotPass && edge.Destination==Stage::Attachment && edge.Type==Hazard::WAR)
                ++resumedWrites;
            else throw std::invalid_argument("Transmission copy ordering");
            frame.WaitForSurfaceInputs=true;
            continue;
        }
        if (edge.ResourceIndex>=aoBegin && edge.ResourceIndex<aoEnd) {
            if (edge.Destination==Stage::Compute &&
                (edge.Source==Stage::Attachment || edge.Source==Stage::Compute))
                continue; // Existing all-to-dispatch and per-dispatch device barriers.
            if (edge.ResourceIndex!=aoOutput || edge.Type!=Hazard::RAW ||
                edge.Source!=Stage::Compute || edge.Destination!=Stage::Fragment)
                throw std::logic_error("Unexpected AO dependency");
            // Pass position versions the write. The first High filter also
            // writes Visibility, but cannot satisfy the terminal export.
            if (edge.From!=aoFirst+program->Producer || edge.Region.First || edge.Region.Count!=1)
                throw std::invalid_argument("AO output version");
            aoEdge=true;
            frame.WaitForSurfaceInputs=true;
            continue;
        }
        if (frame.Trial && edge.To==query && edge.Type==Hazard::RAW &&
            edge.Source==Stage::Attachment && edge.Destination==Stage::Compute) {
            // Point and oriented plane are equal-format exports. Require
            // their own stored versions, in the order consumed by traversal.
            const Index slot=edge.From-(query-2);
            if (slot>=2 || plan.Resources[edge.ResourceIndex].Storage->Backing!=
                frame.Trial->Receivers[slot]->Attachments->Targets[0].get())
                throw std::logic_error("Unexpected directional receiver");
            receiverEdges|=1u<<slot;
            continue; // MetalRayWork orders the ended render encoders before dispatch.
        }
        if (frame.Trial && edge.From==query && edge.Source==Stage::Compute &&
            edge.Destination==Stage::Fragment && edge.Type==Hazard::RAW &&
            plan.Resources[edge.ResourceIndex].Storage->Backing==frame.Trial->Output.get()) {
            if (edge.To==rasterFirst) receiverEdges|=4;
            else if (mirror && edge.To==rasterLimit) receiverEdges|=8;
            else throw std::logic_error("Unexpected hybrid consumer");
        }
        if (edge.Source==Stage::Compute && edge.Destination==Stage::Vertex && frame.Skin.Reads)
            continue;
        if (edge.Source == Stage::Attachment && edge.Destination == Stage::Attachment && raster)
            continue; // restartEncoder emits the device barrier for each continuation.
        if (edge.Source == Stage::Attachment && edge.Destination == Stage::Fragment && edge.Type == Hazard::RAW) {
            if (mirror && edge.From==rasterFirst && edge.To==rasterLimit) for(unsigned k=0;k<6;++k)
                if(plan.Resources[edge.ResourceIndex].Storage->Backing==frame.Attachments->Targets[k].get())
                    surfaceEdges|=1u<<k;
            frame.WaitForSurfaceInputs = true;
            continue;
        }
        if ((edge.Source == Stage::External || edge.Source == Stage::Compute) &&
            (edge.Destination == Stage::Fragment || edge.Destination == Stage::Attachment)) {
            frame.WaitForSurfaceInputs = true;
            continue;
        }
        if (edge.Type != Hazard::RAW || edge.Source != Stage::Transfer || edge.Destination != Stage::Fragment)
            throw std::logic_error("Unsupported Metal material dependency");
        frame.WaitForMips = true;
        if (!generated.insert(edge.ResourceIndex).second) continue; // repeated MSAA reads share the first mip write
        frame.Generate.push_back(std::static_pointer_cast<const Realization<Kind::Image,MetalImage>>(
            plan.Resources[edge.ResourceIndex].Storage));
    }
    if (optical && (snapshotReads!=2 || snapshotSamples!=2 || resumedWrites!=2))
        throw std::invalid_argument("Incomplete transmission transfer");
    if (aoRead && !aoEdge) throw std::logic_error("Missing AO fragment dependency");
    if(mirror && surfaceEdges!=63) throw std::logic_error("missing scene, depth or reflection guide");
    if (const auto& trial=frame.Trial) {
        const unsigned required=3u | (trial->Shadow ? 4u : 0u) | (mirror ? 8u : 0u);
        if (receiverEdges!=required || plan.Passes.at(query).Op!=Operation::Compute)
            throw std::logic_error("Incomplete hybrid plan");
    }
    if (program) {
        // Graph::Compile preserves positions. Check the actual compiled slice
        // before granting access, including plans with no forward reader.
        if (aoLimit-aoFirst!=program->Count || aoLimit>plan.Passes.size())
            throw std::invalid_argument("AO pass span");
        Index at=aoFirst;
        for (const auto& step : *program) {
            const auto& compiledPass=plan.Passes[at];
            if (step.Index!=at-aoFirst || compiledPass.Op!=Operation::Compute || compiledPass.Name!=step.Name)
                throw std::invalid_argument("AO pass order");
            ++at;
            size_t next=0;
            for (unsigned slot=0;slot<step.Slots.size();++slot) {
                const auto& binding=step.Slots[slot];
                if (!binding.View) continue;
                if (next==compiledPass.Uses.size()) throw std::invalid_argument("Missing AO use");
                const auto& use=compiledPass.Uses[next++];
                const auto& resource=plan.Resources[use.ResourceIndex];
                const bool write=step.Writes(slot);
                if (resource.Storage->Backing!=binding.Backing || use.Region.First!=binding.First ||
                    use.Region.Count!=binding.Levels || use.Region.Layer || use.Region.Layers!=1 ||
                    use.Region.Plane!=resource.Plane || use.Pipeline!=Stage::Compute ||
                    use.Mode!=(write ? Access::Write : Access::Read) ||
                    use.Intent!=(write ? Usage::Storage : Usage::Sample))
                    throw std::invalid_argument("AO compiled binding");
            }
            if (next!=compiledPass.Uses.size()) throw std::invalid_argument("Extra AO use");
        }
        frame.AO->Admitted=program;
    }
    if (raster) {
        raster->Validate(plan,rasterFirst,rasterLimit);
        frame.OpaqueAdmitted=raster;
    }
    if (editor) {
        auto* staging=editor->Pick ? frame.Buffers.at(0).get() : nullptr;
        if (editor->Pick && !staging) throw std::invalid_argument("Editor staging allocation");
        frame.EditorAdmission={editor,staging,m_Recording+1,0};
    }
    frame.AdmittedRaster=frame.Raster.get();
    if (m_Inspection) {
        const unsigned waits=frame.WaitForMips | (unsigned(frame.WaitForDispatch)<<1) |
                             (unsigned(frame.WaitForSurfaceInputs)<<2);
        frame.InspectionPacket=m_Inspection->Capture(plan,editor ? "viewport" : frame.Player ? "display" : "scene",
            m_Serial+1,m_Recording+1,frame.Width,frame.Height,waits);
    }
    if (frame.Trial) frame.AdmittedRays=frame.Trial->Work.get();
    m_GraphStats.Resources += plan.Resources.size();
    m_GraphStats.Passes += plan.Passes.size();
    m_GraphStats.Edges += plan.Edges.size();
    if (m_GraphTrace) {
        m_GraphStats.RegisterUS += std::chrono::duration<double,std::micro>(registered-start).count();
        m_GraphStats.CompileUS += std::chrono::duration<double,std::micro>(compiled-registered).count();
        m_GraphStats.LowerUS += std::chrono::duration<double,std::micro>(Clock::now()-compiled).count();
    }
}
}
