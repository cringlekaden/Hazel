#include "MetalAmbientOcclusion.h"
#include "MetalDevice.h"
#include "MetalRenderer2DFrame.h"
#include "MetalFramebuffer.h"
#include "Hazel/Renderer/Scene/SceneRenderer.h"
#include <cstring>
#include <cstdio>
#include "Hazel/Core/Resources.h"
#include "Hazel/Core/FileSystem.h"
#include <dispatch/dispatch.h>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <algorithm>
#include <stdexcept>
#include <utility>
namespace Hazel {
namespace {
void Check(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
}
MetalAOPipelines::MetalAOPipelines(MetalDevice& device, bool upsample)
{
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    ScopedBuffer file(FileSystem::ReadFileBinary(Resources::Resolve("shaders/metal/XeGTAO.metallib")));
    Check(bool(file) && file.Size()<16*1024*1024,"Missing/oversized XeGTAO metallib; rebuild packaged shaders");
    auto data=dispatch_data_create(file.Data(),file.Size(),nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    NS::Error* error=nullptr;
    Library=NS::TransferPtr(device.NativeDevice()->newLibrary(data,&error));dispatch_release(data);
    Check(bool(Library),"Cannot load XeGTAO metallib");
    auto descriptor=NS::TransferPtr(MTL4::CompilerDescriptor::alloc()->init());
    auto compiler=NS::TransferPtr(device.NativeDevice()->newCompiler(descriptor.get(),&error));
    Check(bool(compiler),"Cannot create XeGTAO Metal 4 compiler");
    const char* names[]={"aoDepth","aoMip","aoMainLow","aoMainMedium","aoMainHigh","aoMainUltra","aoDenoise","aoDepthHalf","aoUpsample"};
    const size_t count = States.size() - (upsample ? 0 : 2);
    for(size_t i=0;i<count;++i) {
        auto function=NS::TransferPtr(MTL4::LibraryFunctionDescriptor::alloc()->init());
        function->setLibrary(Library.get());function->setName(NS::String::string(names[i],NS::UTF8StringEncoding));
        auto pipeline=NS::TransferPtr(MTL4::ComputePipelineDescriptor::alloc()->init());
        pipeline->setComputeFunctionDescriptor(function.get());
        auto options=NS::TransferPtr(MTL4::PipelineOptions::alloc()->init());
        options->setShaderReflection(MTL4::ShaderReflectionBindingInfo|MTL4::ShaderReflectionBufferTypeInfo);
        pipeline->setOptions(options.get());
        States[i]=NS::TransferPtr(compiler->newComputePipelineState(pipeline.get(),nullptr,&error));
        if(!States[i]) throw std::runtime_error(error?error->localizedDescription()->utf8String():"XeGTAO pipeline creation failed");
        const auto* reflection=States[i]->reflection();
        Check(reflection && reflection->bindings(),"XeGTAO reflection missing");
        unsigned buffers=0,textures=0;
        const bool horizon = i >= 2 && i <= 5;
        const unsigned textureCount = (horizon || i == 8) ? 4 : ((i < 2 || i == 7) ? 2 : 3);
        for(size_t j=0;j<reflection->bindings()->count();++j) {
            const auto* binding=reflection->bindings()->object<MTL::Binding>(j);
            if(!binding->isUsed())continue;
            if(binding->type()==MTL::BindingTypeBuffer) {
                const auto* buffer=static_cast<const MTL::BufferBinding*>(binding);
                Check(binding->index()==0 && binding->access()==MTL::BindingAccessReadOnly && buffer->bufferDataSize()==sizeof(MetalAOConstants),"XeGTAO constant ABI differs");
                ++buffers;
            } else if(binding->type()==MTL::BindingTypeTexture) {
                const auto* texture=static_cast<const MTL::TextureBinding*>(binding);
                const auto index=texture->index();
                Check(index<textureCount && texture->textureType()==MTL::TextureType2D && texture->textureDataType()==MTL::DataTypeFloat && texture->arrayLength()==1 &&
                    texture->access()==(((i == 8 ? index == 3 : index == 1) || (horizon && index==2))?MTL::BindingAccessWriteOnly:MTL::BindingAccessReadOnly),"XeGTAO texture ABI differs");
                ++textures;
            } else throw std::runtime_error("Unexpected XeGTAO binding");
        }
        Check(buffers==1 && textures==textureCount,"XeGTAO binding count differs");
        Check(States[i]->maxTotalThreadsPerThreadgroup()>=64,"XeGTAO requires 8x8 threadgroups");
    }
}
MetalAOResources::MetalAOResources(MetalDevice& device,std::shared_ptr<MetalAOPipelines> pipelines,uint32_t width,uint32_t height,bool upsample)
    : Width(width),Height(height),Pipelines(std::move(pipelines))
{
    auto descriptor=NS::TransferPtr(MTL::TextureDescriptor::alloc()->init());
    descriptor->setTextureType(MTL::TextureType2D);descriptor->setWidth(width);descriptor->setHeight(height);
    descriptor->setStorageMode(MTL::StorageModePrivate);
    descriptor->setUsage(MTL::TextureUsageShaderRead|MTL::TextureUsageShaderWrite|MTL::TextureUsagePixelFormatView);
    descriptor->setPixelFormat(MTL::PixelFormatR32Float);
    unsigned levels=1;for(unsigned extent=std::max(width,height);extent>1 && levels<5;extent/=2)++levels;
    descriptor->setMipmapLevelCount(levels);
    Depth=NS::TransferPtr(device.NativeDevice()->newTexture(descriptor.get()));Check(bool(Depth),"Cannot allocate XeGTAO depths");
    for(unsigned i=0;i<levels;++i) {
        auto view=NS::TransferPtr(Depth->newTextureView(MTL::PixelFormatR32Float,MTL::TextureType2D,NS::Range::Make(i,1),NS::Range::Make(0,1)));
        Check(bool(view),"Cannot allocate XeGTAO mip view");DepthMips.push_back(std::move(view));
    }
    descriptor->setMipmapLevelCount(1);descriptor->setPixelFormat(MTL::PixelFormatR16Float);
    for(auto* texture:{&Raw,&Scratch,&Visibility}) {
        *texture=NS::TransferPtr(device.NativeDevice()->newTexture(descriptor.get()));Check(bool(*texture),"Cannot allocate XeGTAO visibility");
    }
    descriptor->setPixelFormat(MTL::PixelFormatRGBA8Unorm);
    Edges=NS::TransferPtr(device.NativeDevice()->newTexture(descriptor.get()));Check(bool(Edges),"Cannot allocate XeGTAO edges");
    if (upsample) {
        descriptor->setWidth(width * 2);
        descriptor->setHeight(height * 2);
        descriptor->setPixelFormat(MTL::PixelFormatR16Float);
        Upsampled = NS::TransferPtr(device.NativeDevice()->newTexture(descriptor.get()));
        Check(bool(Upsampled), "Cannot allocate dense XeGTAO visibility");
    }
}
MetalAOCounters::MetalAOCounters(MetalDevice& device)
{
    TimestampFrequency=device.NativeDevice()->queryTimestampFrequency();
    auto counters=NS::TransferPtr(MTL4::CounterHeapDescriptor::alloc()->init());
    counters->setType(MTL4::CounterHeapTypeTimestamp);counters->setCount(6);
    NS::Error* error=nullptr;Counters=NS::TransferPtr(device.NativeDevice()->newCounterHeap(counters.get(),&error));
    if(!Counters || !TimestampFrequency)Counters.reset();
}
MetalAOConstants AmbientOcclusionConstants(const SceneCameraView& camera,const AmbientOcclusionSettings& settings,uint32_t width,uint32_t height,unsigned temporalPhase)
{
    settings.Validate();
    // Near-plane rays can be only centimetres apart at an editor pose tens of
    // metres from the origin. FP32 world-point subtraction made valid jittered
    // cameras fail the orthogonality check. Keep CPU reconstruction in FP64;
    // the GPU ABI and shader arithmetic remain FP32.
    const auto inverseVP=glm::inverse(glm::dmat4(camera.ViewProjection));
    MetalAOConstants c;c.InverseVP=glm::mat4(inverseVP);
    auto point=[&](glm::dvec3 p) {auto v=inverseVP*glm::dvec4(p,1);return glm::dvec3(v)/v.w;};
    const auto origin=point({0,0,-1});
    const auto right=glm::normalize(point({1,0,-1})-origin);
    const auto up=glm::normalize(point({0,1,-1})-origin);
    const auto forward=temporalPhase?-glm::normalize(glm::dvec3(camera.ToCamera)):glm::normalize(point({0,0,0})-origin);
    Check(std::isfinite(glm::dot(forward,forward)) && std::abs(glm::dot(right,up))<1e-4f &&
        std::abs(glm::dot(right,forward))<1e-4f && std::abs(glm::dot(up,forward))<1e-4f,
        "XeGTAO requires a finite symmetric perspective or orthographic camera");
    // Positive view Z, right/up matching Hazel's lower-left attachment rows.
    glm::dmat4 worldToView(1);
    for(int i=0;i<3;++i) {worldToView[i][0]=right[i];worldToView[i][1]=up[i];worldToView[i][2]=forward[i];}
    const auto eye=camera.Orthographic?origin-forward*.001:glm::dvec3(camera.Position);
    worldToView[3]=glm::dvec4(-glm::dot(right,eye),-glm::dot(up,eye),-glm::dot(forward,eye),1);
    c.WorldToView=glm::mat4(worldToView);
    const auto bottomLeft=glm::dvec3(worldToView*glm::dvec4(point({-1,-1,-1}),1));
    const auto topRight=glm::dvec3(worldToView*glm::dvec4(point({1,1,-1}),1));
    const double projectionScale=camera.Orthographic?1.:bottomLeft.z;
    Check(std::isfinite(projectionScale) && projectionScale>0,"XeGTAO requires positive finite near depth");
    c.PositionScaleBias=glm::vec4(glm::dvec4((glm::dvec2(topRight)-glm::dvec2(bottomLeft))/projectionScale,glm::dvec2(bottomLeft)/projectionScale));
    c.ExtentRadius={float(width),float(height),settings.Radius,settings.Falloff};
    constexpr unsigned slices[]={1,2,3,9},steps[]={2,2,3,3};
    c.Quality={slices[settings.Quality],steps[settings.Quality],camera.Orthographic?1u:0u,0};
    return c;
}
MTL::Texture* MetalAOPass::Selected() const
{
    const auto& r=*Resources;
    return (DebugView==2 ? r.Raw : DebugView==3 ? r.Edges : DebugView==4 ? r.Depth :
            r.Upsampled ? r.Upsampled : r.Visibility).get();
}

void MetalAOPass::Validate(const MetalRenderer2DFrame& frame) const
{
    if (View.lock().get()!=&frame || !Source || Source!=frame.AOSource || !Planes ||
        Source->Attachments!=Planes || Source->Draws.size()!=SourceDraws ||
        !Source->QueueOrderedProducer || Source->Readback || Source->OpaqueDrawCount ||
        Source->Width!=frame.Width || Source->Height!=frame.Height ||
        !Resources || !Output || Output!=Selected() || DebugView>4 || Serial)
        throw std::invalid_argument("AO packet identity");
    const auto& r=*Resources;
    const unsigned scale=r.Upsampled ? 2 : 1;
    if (!r.Width || !r.Height || r.Width*scale!=frame.Width || r.Height*scale!=frame.Height ||
        Constants.ExtentRadius.x!=r.Width || Constants.ExtentRadius.y!=r.Height || (r.Upsampled && DebugView>1))
        throw std::invalid_argument("AO extent");
    const auto plane=[](MTL::Texture* t, MTL::PixelFormat format, unsigned w, unsigned h, size_t levels=1) {
        if (!t || t->parentTexture() || t->buffer() || t->heap() || t->textureType()!=MTL::TextureType2D ||
            t->storageMode()!=MTL::StorageModePrivate || t->pixelFormat()!=format || t->sampleCount()!=1 ||
            t->width()!=w || t->height()!=h || t->mipmapLevelCount()!=levels)
            throw std::invalid_argument("AO backing");
    };
    plane(Planes->Targets[0].get(),MTL::PixelFormatRGB10A2Unorm,frame.Width,frame.Height);
    plane(Planes->Targets[2].get(),MTL::PixelFormatDepth32Float,frame.Width,frame.Height);
    for (auto* t : {r.Raw.get(),r.Visibility.get(),r.Scratch.get()})
        plane(t,MTL::PixelFormatR16Float,r.Width,r.Height);
    plane(r.Edges.get(),MTL::PixelFormatRGBA8Unorm,r.Width,r.Height);
    if (r.Upsampled) plane(r.Upsampled.get(),MTL::PixelFormatR16Float,frame.Width,frame.Height);
    size_t levels=1;
    for (unsigned extent=std::max(r.Width,r.Height);extent>1 && levels<5;extent/=2) ++levels;
    plane(r.Depth.get(),MTL::PixelFormatR32Float,r.Width,r.Height,levels);
    if (r.DepthMips.size()!=levels) throw std::invalid_argument("AO mip count");
    for (size_t i=0;i<levels;++i) {
        auto* t=r.DepthMips[i].get();
        if (!t || t->parentTexture()!=r.Depth.get() || t->parentRelativeLevel()!=i ||
            t->parentRelativeSlice() || t->mipmapLevelCount()!=1 || t->sampleCount()!=1 ||
            t->textureType()!=MTL::TextureType2D || t->pixelFormat()!=MTL::PixelFormatR32Float ||
            t->width()!=std::max(1u,r.Width>>i) || t->height()!=std::max(1u,r.Height>>i))
            throw std::invalid_argument("AO mip view");
    }
}

MetalAOPass::Program::Program(const MetalAOPass& pass, uint64_t recording)
    : Owner(&pass), Source(pass.Source.get()), Planes(pass.Planes.get()), Scratch(pass.Resources.get()),
      Pipelines(Scratch->Pipelines.get()), Output(pass.Output),
      Depth(Planes->Targets[2].get()), Normal(Planes->Targets[0].get()), DebugView(pass.DebugView),
      Recording(recording), Constants(pass.Constants), Textures(Scratch->Textures()),
      Levels(Scratch->DepthMips.size())
{
    const auto& r=*Scratch;
    for (size_t i=0;i<Levels;++i) Mips.at(i)=r.DepthMips[i].get();
    const auto append=[&](const char* name, unsigned pipeline, std::array<MTL::Texture*,4> slots,
                          unsigned phase, unsigned timestamp=0, unsigned readLevels=1) {
        auto& op=Steps.at(Count);
        op.Index=unsigned(Count);
        op.Name=name;
        op.Pipeline=pipeline;
        op.Phase=phase;
        op.Timestamp=timestamp;
        for (unsigned i=0;i<slots.size();++i) {
            auto* view=slots[i];
            if (!view) continue;
            auto* parent=view->parentTexture();
            op.Slots[i]={view,parent ? parent : view,parent ? uint32_t(view->parentRelativeLevel()) : 0,
                         i==0 ? readLevels : 1};
            if (op.Writes(i)) {
                op.Width=uint32_t(view->width());
                op.Height=uint32_t(view->height());
            }
        }
        return Count++;
    };

    const auto phase=Constants.Quality.w;
    const auto first=append("AO depth",r.Upsampled ? 7 : 0,{Depth,Mips[0]},phase);
    for (size_t i=1;i<Levels;++i)
        append("AO mip",1,{Mips[i-1],Mips[i]},phase);
    const auto slices=Constants.Quality.x;
    const unsigned kernel=slices==1 ? 2 : slices==2 ? 3 : slices==3 ? 4 : 5;
    const auto main=append("AO horizon",kernel,{r.Depth.get(),r.Raw.get(),r.Edges.get(),Normal},
                           phase,2,unsigned(Levels));
    const auto filters=Count;
    auto* input=r.Raw.get();
    if (slices>=3) {
        append("AO filter",6,{input,r.Visibility.get(),r.Edges.get()},0);
        input=r.Visibility.get();
    }
    append("AO filter",6,{input,r.Scratch.get(),r.Edges.get()},0);
    Steps[filters].Timestamp=3;
    // A required final write, even when an intermediate used the same backing.
    const auto final=append("AO filter",6,{r.Scratch.get(),r.Visibility.get(),r.Edges.get()},1);
    Producer=DebugView==4 ? first : DebugView>=2 ? main : final;
    if (r.Upsampled)
        Producer=append("AO upsample",8,{Depth,r.Depth.get(),r.Visibility.get(),r.Upsampled.get()},phase);
    const auto& writer=Steps.at(Producer);
    for (unsigned slot=0;slot<writer.Slots.size();++slot)
        if (writer.Writes(slot) && writer.Slots[slot].Backing==Output && !writer.Slots[slot].First) return;
    throw std::invalid_argument("AO export writer");
}

bool MetalAOPass::Program::Matches(const MetalRenderer2DFrame& frame, uint64_t recording) const
{
    if (Recording!=recording || frame.AO.get()!=Owner || Owner->Recording || Owner->Serial ||
        Owner->View.lock().get()!=&frame || frame.AOSource.get()!=Source || Owner->Source.get()!=Source ||
        Source->Attachments.get()!=Planes || Owner->Planes.get()!=Planes || Source->Draws.size()!=Owner->SourceDraws ||
        Owner->Resources.get()!=Scratch || Owner->Output!=Output || Owner->DebugView!=DebugView ||
        Scratch->Pipelines.get()!=Pipelines || Scratch->Width!=Constants.ExtentRadius.x ||
        Scratch->Height!=Constants.ExtentRadius.y ||
        Scratch->Textures()!=Textures || Scratch->DepthMips.size()!=Levels ||
        Planes->Targets[2].get()!=Depth || Planes->Targets[0].get()!=Normal ||
        frame.Width!=Output->width() || frame.Height!=Output->height() ||
        std::memcmp(&Constants,&Owner->Constants,sizeof(Constants))!=0)
        return false;
    for (size_t i=0;i<Levels;++i)
        if (Scratch->DepthMips[i].get()!=Mips[i]) return false;
    return true;
}

void MetalDevice::PrepareAmbientOcclusion(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    auto& pass=*frame->AO;auto& r=*pass.Resources;
    const auto* program=pass.Admitted;
    if (!program || program!=&*pass.Frozen || !program->Matches(*frame,m_Recording+1))
        throw std::invalid_argument("AO table program");
    pass.TimestampFrequency=pass.CounterOwner->TimestampFrequency;pass.Counters=pass.CounterOwner->Counters;
    pass.Trace=m_Trace;
    if(pass.Counters)pass.Counters->invalidateCounterRange(NS::Range::Make(0,6));
    for (auto* texture : r.Textures()) if (texture) frame->Residency->addAllocation(texture);
    auto table=NS::TransferPtr(MTL4::ArgumentTableDescriptor::alloc()->init());
    table->setInitializeBindings(true);table->setMaxBufferBindCount(1);table->setMaxTextureBindCount(4);
    pass.NormalBytes=pass.Planes->Targets[0]->allocatedSize();
    pass.Bound=nullptr;
    for (const auto& step : *program) {
        auto constants=program->Constants;
        constants.Quality.w=step.Phase;
        auto buffer=AcquireRenderer2DBuffer(sizeof(constants),&constants);
        NS::Error* error=nullptr;auto args=NS::TransferPtr(m_Device->newArgumentTable(table.get(),&error));
        Check(bool(args),"Cannot allocate XeGTAO arguments");args->setAddress(buffer->gpuAddress(),0);
        for (unsigned slot=0;slot<step.Slots.size();++slot)
            if (auto* texture=step.Slots[slot].View) args->setTexture(texture->gpuResourceID(),slot);
        frame->Residency->addAllocation(buffer.get());
        frame->Buffers.push_back(std::move(buffer));
        pass.Arguments[step.Index]=std::move(args);
    }
    pass.Bound=program;
}
void MetalDevice::EncodeAmbientOcclusion(const std::shared_ptr<MetalRenderer2DFrame>& frame)
{
    auto& pass=*frame->AO;auto& r=*pass.Resources;
    const auto* program=std::exchange(pass.Admitted,nullptr);
    const auto* bound=std::exchange(pass.Bound,nullptr);
    if (!program || program!=bound || program!=&*pass.Frozen || !program->Matches(*frame,m_Recording)) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("AO recording program");
    }
    if(pass.Counters)m_Commands->writeTimestampIntoHeap(pass.Counters.get(),0);
    m_Commands->useResidencySet(frame->AOSource->Residency.get());EncodeRenderer2DFrame(frame->AOSource);
    if (pass.Planes->DepthRecording!=m_Recording || pass.Planes->DepthWriter.lock()!=pass.Source) {
        m_Commands->endCommandBuffer();
        throw std::invalid_argument("AO prepass not stored");
    }
    auto* compute=m_Commands->computeCommandEncoder();
    if(!compute) {m_Commands->endCommandBuffer();throw std::runtime_error("Cannot encode XeGTAO");}
    compute->barrierAfterQueueStages(MTL::StageAll,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
    if(pass.Counters)compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass.Counters.get(),1);
    for (const auto& step : *program) {
        if (pass.Counters && step.Timestamp)
            compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass.Counters.get(),step.Timestamp);
        compute->setComputePipelineState(r.Pipelines->States[step.Pipeline].get());
        compute->setArgumentTable(pass.Arguments[step.Index].get());
        compute->dispatchThreads({step.Width,step.Height,1},{8,8,1});
        compute->barrierAfterEncoderStages(MTL::StageDispatch,MTL::StageDispatch,MTL4::VisibilityOptionDevice);
    }
    if(pass.Counters)compute->writeTimestamp(MTL4::TimestampGranularityPrecise,pass.Counters.get(),4);
    compute->endEncoding();
    pass.Recording=m_Recording;
    r.EncodedBy=frame->AO;
}
void MetalAOPass::ResolveTimings()
{
    if(TimingsResolved || !Counters || !Timing)return;
    TimingsResolved=true;
    auto pool=NS::TransferPtr(NS::AutoreleasePool::alloc()->init());
    auto values=NS::RetainPtr(Counters->resolveCounterRange(NS::Range::Make(0,6)));
    if(!values || values->length()!=6*sizeof(MTL4::TimestampHeapEntry))return;
    MTL4::TimestampHeapEntry entries[6];std::memcpy(entries,values->bytes(),sizeof(entries));
    for(unsigned i=0;i<5;++i)if(!entries[i].timestamp || entries[i+1].timestamp<entries[i].timestamp)return;
    for(unsigned i=0;i<5;++i)Timing->Milliseconds[i]=double(entries[i+1].timestamp-entries[i].timestamp)*1000/double(TimestampFrequency);
    Timing->WorkingBytes=NormalBytes;const auto& r=*Resources;
    for (auto* texture : r.Textures()) if (texture) Timing->WorkingBytes += texture->allocatedSize();
    Timing->Valid=true;
    if(Trace)std::printf("XEGTAO_GPU frame=%llu pixels=%ux%u depth_ms=%.6f prefilter_ms=%.6f main_ms=%.6f denoise_ms=%.6f forward_world_ms=%.6f working_bytes=%llu\n",
        (unsigned long long)Serial,r.Width,r.Height,Timing->Milliseconds[0],Timing->Milliseconds[1],Timing->Milliseconds[2],
        Timing->Milliseconds[3],Timing->Milliseconds[4],(unsigned long long)Timing->WorkingBytes);
}
}
